// For license of this file, see <project-root-folder>/LICENSE.md.

#include "miscellaneous/feedreader.h"

#include "core/feedsmodel.h"
#include "core/feedsproxymodel.h"
#include "core/messagesmodel.h"
#include "core/messagesproxymodel.h"
#include "database/databasefactory.h"
#include "database/databasequeries.h"
#include "exceptions/applicationexception.h"
#include "filtering/messagefilter.h"
#include "gui/dialogs/formmain.h"
#include "gui/dialogs/formmessagefiltersmanager.h"
#include "miscellaneous/application.h"
#include "miscellaneous/iofactory.h"
#include "miscellaneous/mutex.h"
#include "miscellaneous/pluginfactory.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "miscellaneous/systemfactory.h"
#include "network-web/networkfactory.h"
#include "qtlinq/qtlinq.h"
#include "services/abstract/cacheforserviceroot.h"
#include "services/abstract/serviceentrypoint.h"
#include "services/abstract/serviceroot.h"

#include <mutex>
#include <utility>

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOperatingSystemVersion>
#include <QThread>
#include <QTimer>

#if defined(Q_OS_WIN)
#define ARTICLE_EXTRACTOR_NAME "rssguard-article-extractor.exe"
#else
#define ARTICLE_EXTRACTOR_NAME "rssguard-article-extractor"
#endif

FeedReader::FeedReader(Application* application)
  : QObject(application), m_application(application), m_autoUpdateTimer(new QTimer(this)), m_feedDownloader(nullptr),
    m_feedFetchingPaused(false) {
  m_feedsModel = new FeedsModel(this);
  m_feedsProxyModel = new FeedsProxyModel(m_feedsModel, this);
  m_messagesModel = new MessagesModel(this);
  m_messagesProxyModel = new MessagesProxyModel(m_messagesModel, this);

  updateAutoUpdateStatus();
  initializeFeedDownloader();

  if (m_application->settings()->value(GROUP(Feeds), SETTING(Feeds::FeedsUpdateOnStartup)).toBool()) {
    qDebugNN << LOGSEC_CORE << "Requesting update for all feeds on application startup.";
    QTimer::singleShot(m_application->settings()
                           ->value(GROUP(Feeds), SETTING(Feeds::FeedsUpdateStartupDelay))
                           .toDouble() *
                         1000,
                       this,
                       &FeedReader::updateAllFeedsOnStartup);
  }
  else {
    connect(m_autoUpdateTimer, &QTimer::timeout, this, &FeedReader::executeNextAutoUpdate);
  }
}

void FeedReader::updateAllFeedsOnStartup() {
  bool disable_because_gamemode = m_globalAutoUpdateOnlyIfNotGameMode && SystemFactory::isGameModeActive();

  if (disable_because_gamemode) {
    qWarningNN << LOGSEC_CORE << "Feed auto-fetch on app startup is skipped because Game Mode is active.";
  }
  else if (!m_feedFetchingPaused) {
    updateFeeds(m_feedsModel->rootItem()->getSubAutoFetchingEnabledFeeds());
  }
  else {
    qWarningNN << LOGSEC_CORE << "Feed fetch on startup is skipped, because fetching is paused.";
    m_application
      ->showGuiMessage(Notification::Event::GeneralEvent,
                       GuiMessage(tr("Not fetched on startup"),
                                  tr("Fetching of feeds on app startup was skipped because auto-fetching is paused."),
                                  QSystemTrayIcon::MessageIcon::Warning));
  }

  connect(m_autoUpdateTimer, &QTimer::timeout, this, &FeedReader::executeNextAutoUpdate);
}

FeedReader::~FeedReader() {
  qDebugNN << LOGSEC_CORE << "Destroying FeedReader instance.";

  for (ServiceEntryPoint* service : std::as_const(m_feedServices)) {
    if (!service->isDynamicallyLoaded()) {
      qDebugNN << LOGSEC_CORE << "Deleting service" << QUOTE_W_SPACE_DOT(service->code());
      delete service;
    }
    else {
      qDebugNN << LOGSEC_CORE << "Service" << QUOTE_W_SPACE(service->code()) << "will be deleted by runtime.";
    }
  }
  // qDeleteAll(m_feedServices);

  qDeleteAll(m_messageFilters);
}

QList<ServiceEntryPoint*> FeedReader::feedServices() {
  if (m_feedServices.isEmpty()) {
    PluginFactory plugin_loader;

    // Add dynamically loaded plugins.
    m_feedServices.append(plugin_loader.loadPlugins());
  }

  return m_feedServices;
}

void FeedReader::onFeedFetchRequested(const QList<Feed*>& feeds) {
  for (Feed* feed : feeds) {
    if (m_feedsRequestedToFetchByAccounts.contains(feed)) {
      continue;
    }

    m_feedsRequestedToFetchByAccounts.append(feed);
  }
}

void FeedReader::updateFeeds(const QList<Feed*>& feeds, bool update_switched_off_too) {
  if (m_quitting) {
    return;
  }

  if (!m_application->feedUpdateLock()->tryLock()) {
    m_application
      ->showGuiMessage(Notification::Event::GeneralEvent,
                       {tr("Cannot fetch articles at this point"),
                        tr("You cannot fetch new articles now because another critical operation is ongoing."),
                        QSystemTrayIcon::MessageIcon::Warning});
    return;
  }

  auto my_feeds = update_switched_off_too ? feeds
                                          : qlinq::from(feeds)
                                              .where([](const Feed* feed) {
                                                return !feed->isSwitchedOff();
                                              })
                                              .toList();

  if (my_feeds.isEmpty()) {
    m_application->feedUpdateLock()->unlock();
    return;
  }

  QMetaObject::invokeMethod(m_feedDownloader,
                            "updateFeeds",
                            Qt::ConnectionType::QueuedConnection,
                            Q_ARG(QList<Feed*>, my_feeds));
}

void FeedReader::synchronizeMessageData(const QList<CacheForServiceRoot*>& caches) {
  if (m_quitting) {
    return;
  }

  QMetaObject::invokeMethod(m_feedDownloader,
                            "synchronizeAccountCaches",
                            Qt::ConnectionType::QueuedConnection,
                            Q_ARG(QList<CacheForServiceRoot*>, caches),
                            Q_ARG(bool, true));
}

void FeedReader::initializeFeedDownloader() {
  if (m_feedDownloader == nullptr) {
    qDebugNN << LOGSEC_CORE << "Creating FeedDownloader singleton.";

    m_feedDownloader = new FeedDownloader();
    m_feedDownloaderThread = new QThread();

    // Downloader setup.
    qRegisterMetaType<QList<Feed*>>("QList<Feed*>");
    qRegisterMetaType<QList<CacheForServiceRoot*>>("QList<CacheForServiceRoot*>");

    m_feedDownloader->moveToThread(m_feedDownloaderThread);

    connect(m_feedDownloaderThread, &QThread::finished, m_feedDownloaderThread, &QThread::deleteLater);
    connect(m_feedDownloaderThread, &QThread::finished, m_feedDownloader, &FeedDownloader::deleteLater);
    connect(m_feedDownloader, &FeedDownloader::updateFinished, this, &FeedReader::onFeedUpdatesFinished);
    connect(m_feedDownloader, &FeedDownloader::updateProgress, this, &FeedReader::feedUpdatesProgress);
    connect(m_feedDownloader, &FeedDownloader::updateStarted, this, &FeedReader::feedUpdatesStarted);
    connect(m_feedDownloader, &FeedDownloader::updateFinished, m_application->feedUpdateLock(), &Mutex::unlock);

    m_feedDownloaderThread->start(QThread::Priority::LowPriority);
  }
}

QDateTime FeedReader::lastAutoUpdate() const {
  return m_lastAutoUpdate;
}

QByteArray FeedReader::exportMessageFilters() const {
  QJsonArray arr;
  auto flt = messageFilters();
  auto flt_ordered = qlinq::from(flt).orderBy([](MessageFilter* f) {
    return f->sortOrder();
  });

  for (auto* fltr : std::as_const(flt_ordered)) {
    QJsonObject obj;

    obj.insert(QSL("name"), fltr->name());
    obj.insert(QSL("script"), fltr->script());

    arr.append(obj);
  }

  return QJsonDocument(arr).toJson(QJsonDocument::JsonFormat::Indented);
}

void FeedReader::importMessageFilters(const QByteArray& data) {
  QJsonParseError err;
  const QJsonDocument document = QJsonDocument::fromJson(data, &err);

  if (err.error != QJsonParseError::ParseError::NoError) {
    throw ApplicationException(tr("file contains invalid JSON: %1").arg(err.errorString()));
  }

  if (!document.isArray()) {
    throw ApplicationException(tr("file does not contain a filter list"));
  }

  const QJsonArray arr = document.array();

  for (const QJsonValue& json_fltr_val : arr) {
    const QJsonObject& json_fltr = json_fltr_val.toObject();
    const QString name = json_fltr.value(QSL("name")).toString();
    const QString script = json_fltr.value(QSL("script")).toString();

    addMessageFilter(name, script);
  }
}

void FeedReader::showMessageFiltersManager() {
  FormMessageFiltersManager manager(this, m_feedsModel->serviceRoots(), m_application->mainFormWidget());

  manager.exec();

  m_feedsModel->reloadCountsOfWholeModel();
  m_messagesModel->reloadWholeLayout();
}

QString FeedReader::fullArticleExtractionUnavailableReason() {
#if defined(Q_OS_WIN)
  if (QOperatingSystemVersion::current() < QOperatingSystemVersion::Windows10) {
    const auto reason = tr("Full-article fetching requires Windows 10 or later.");
    static std::once_flag warning;
    std::call_once(warning, [&reason]() {
      qWarningNN << LOGSEC_CORE << reason;
    });
    return reason;
  }
#endif
  return {};
}

QString FeedReader::getFullArticle(Feed* feed, const QUrl& url, ArticleFetchFormat format) {
  if (const auto reason = fullArticleExtractionUnavailableReason(); !reason.isEmpty()) {
    throw ApplicationException(reason);
  }

  static QString article_extractor =
    QCoreApplication::applicationDirPath() + QDir::separator() + QSL(ARTICLE_EXTRACTOR_NAME);

  QString format_option;

  switch (format) {
    case ArticleFetchFormat::ReadableHtml:
      format_option = QSL("--format=html");
      break;
    case ArticleFetchFormat::PlainText:
      format_option = QSL("--format=text");
      break;
    case ArticleFetchFormat::FullPageHtml:
      format_option = QSL("--format=raw");
      break;
  }

  const QStringList params{format_option, url.toString()};

  const QString config =
    feed == nullptr ? QString() : QString::fromUtf8(QJsonDocument(feed->articleExtractorSettings()).toJson());
  const QString output = IOFactory::startProcessGetOutput(article_extractor, params, config);
  const QString trimmed = output.trimmed();

  if (trimmed.isEmpty()) {
    throw ApplicationException(tr("full article content is empty, likely due to required cookies or other problem"));
  }

  return format == ArticleFetchFormat::FullPageHtml ? output : trimmed;
}

void FeedReader::updateAutoUpdateStatus() {
  // Restore global intervals.
  // NOTE: Specific per-feed interval are left intact.
  m_globalAutoUpdateInterval =
    m_application->settings()->value(GROUP(Feeds), SETTING(Feeds::AutoUpdateInterval)).toInt();
  m_globalAutoUpdateFast = m_application->settings()->value(GROUP(Feeds), SETTING(Feeds::FastAutoUpdate)).toBool();

  if (m_lastAutoUpdate.isNull()) {
    m_lastAutoUpdate = QDateTime::currentDateTimeUtc();
  }

  m_globalAutoUpdateEnabled =
    m_application->settings()->value(GROUP(Feeds), SETTING(Feeds::AutoUpdateEnabled)).toBool();
  m_globalAutoUpdateOnlyUnfocused =
    m_application->settings()->value(GROUP(Feeds), SETTING(Feeds::AutoUpdateOnlyUnfocused)).toBool();
  m_globalAutoUpdateOnlyIfNetworkConnected =
    m_application->settings()->value(GROUP(Feeds), SETTING(Feeds::FetchOnlyWhenNetworkConnected)).toBool();
  m_globalAutoUpdateOnlyIfNotGameMode =
    m_application->settings()->value(GROUP(Feeds), SETTING(Feeds::FetchOnlyWhenNotGameMode)).toBool();

  if (m_globalAutoUpdateFast) {
    // NOTE: In "fast" mode, we set interval to 1 second.
    // This might have some performance consequences.
    m_autoUpdateTimer->setInterval(1000);
    qDebugNN << LOGSEC_CORE
             << "Enabling support for very small auto-fetching intervals. This might have performance consequences.";
  }
  else {
    m_autoUpdateTimer->setInterval(AUTO_UPDATE_INTERVAL * 1000);
  }

  // Start global auto-update timer if it is not running yet.
  // NOTE: The timer must run even if global auto-update
  // is not enabled because user can still enable auto-update
  // for individual feeds.
  if (!m_autoUpdateTimer->isActive()) {
    m_autoUpdateTimer->start();
    qDebugNN << LOGSEC_CORE << "Auto-download timer started with interval " << m_autoUpdateTimer->interval() << " ms.";
  }
  else {
    qDebugNN << LOGSEC_CORE << "Auto-download timer is already running.";
  }
}

bool FeedReader::autoUpdateEnabled() const {
  return m_globalAutoUpdateEnabled;
}

int FeedReader::autoUpdateInterval() const {
  return m_globalAutoUpdateInterval;
}

void FeedReader::loadSavedMessageFilters() {
  // Load all message filters from database.
  // All plugin services will hook active filters to
  // all feeds.
  m_messageFilters = m_application->database()->worker()->read<QList<MessageFilter*>>([&](const QSqlDatabase& db) {
    return DatabaseQueries::getMessageFilters(db);
  });

  for (auto* filter : std::as_const(m_messageFilters)) {
    filter->setParent(this);
  }
}

MessageFilter* FeedReader::addMessageFilter(const QString& title, const QString& script) {
  auto fltr_names = qlinq::from(m_messageFilters)
                      .select([](const MessageFilter* fl) {
                        return fl->name();
                      })
                      .toList();

  auto unique_title = TextFactory::ensureUniqueName(title, fltr_names);

  auto* fltr = m_application->database()->worker()->write<MessageFilter*>([&](const QSqlDatabase& db) {
    return DatabaseQueries::addMessageFilter(db, unique_title, script);
  });

  m_messageFilters.append(fltr);
  return fltr;
}

void FeedReader::removeMessageFilter(MessageFilter* filter) {
  QHash<MessageFilter*, int> old_sort_orders;

  for (MessageFilter* message_filter : std::as_const(m_messageFilters)) {
    old_sort_orders.insert(message_filter, message_filter->sortOrder());
  }

  try {
    m_application->database()->worker()->write([&](const QSqlDatabase& db) {
      QSqlDatabase transaction_db = db;

      if (!transaction_db.transaction()) {
        throw ApplicationException(tr("Cannot start database transaction when removing article filter."));
      }

      try {
        DatabaseQueries::moveMessageFilter(m_messageFilters, filter, false, true, {}, transaction_db);
        DatabaseQueries::removeMessageFilter(transaction_db, filter->id());

        if (!transaction_db.commit()) {
          throw ApplicationException(tr("Cannot commit database transaction when removing article filter."));
        }
      }
      catch (...) {
        transaction_db.rollback();
        throw;
      }
    });
  }
  catch (...) {
    for (auto it = old_sort_orders.cbegin(); it != old_sort_orders.cend(); ++it) {
      it.key()->setSortOrder(it.value());
    }

    throw;
  }

  // Remove all live references only after database removal succeeded.
  for (Feed* feed : m_feedsModel->feedsForIndex()) {
    feed->removeMessageFilter(filter);
  }

  m_messageFilters.removeAll(filter);
  filter->deleteLater();
}

void FeedReader::updateMessageFilter(MessageFilter* filter) {
  m_application->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::updateMessageFilter(db, filter);
  });
}

void FeedReader::assignMessageFilterToFeed(Feed* feed, MessageFilter* filter) {
  m_application->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::assignMessageFilterToFeed(db, feed->id(), filter->id());
  });

  feed->appendMessageFilter(filter);
}

void FeedReader::removeMessageFilterToFeedAssignment(Feed* feed, MessageFilter* filter) {
  m_application->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::removeMessageFilterFromFeed(db, feed->id(), filter->id());
  });

  feed->removeMessageFilter(filter);
}

void FeedReader::updateAllFeeds() {
  updateFeeds(m_feedsModel->rootItem()->getSubTreeFeeds());
}

void FeedReader::updateManuallyIntervaledFeeds() {
  updateFeeds(m_feedsModel->rootItem()->getSubTreeAutoFetchingWithManualIntervalsFeeds());
}

void FeedReader::stopRunningFeedUpdate() {
  if (m_feedDownloader != nullptr && m_feedDownloader->isUpdateRunning()) {
    QMetaObject::invokeMethod(m_feedDownloader, "stopRunningUpdate", Qt::ConnectionType::QueuedConnection);
    emit feedUpdatesStopRequested();
  }
}

void FeedReader::pauseUnpaseFeedFetching(bool pause) {
  m_feedFetchingPaused = pause;
  m_application->settings()->setValue(GROUP(Feeds), Feeds::PauseFeedFetching, pause);
  m_feedsModel->notifyWithCounts();
}

bool FeedReader::isFeedUpdateRunning() const {
  return m_feedDownloader != nullptr && m_feedDownloader->isUpdateRunning();
}

bool FeedReader::isQuitting() const {
  return m_quitting;
}

FeedDownloader* FeedReader::feedDownloader() const {
  return m_feedDownloader;
}

FeedsModel* FeedReader::feedsModel() const {
  return m_feedsModel;
}

MessagesModel* FeedReader::messagesModel() const {
  return m_messagesModel;
}

void FeedReader::executeNextAutoUpdate() {
  bool disable_because_disconnected =
    m_globalAutoUpdateOnlyIfNetworkConnected && !NetworkFactory::isNetworkConnectionActive();

  if (disable_because_disconnected) {
    qWarningNN << LOGSEC_NETWORK << "Feed auto-fetch is delayed because network is (probably) disconnected.";
    return;
  }

  bool disable_because_gamemode = m_globalAutoUpdateOnlyIfNotGameMode && SystemFactory::isGameModeActive();

  if (disable_because_gamemode) {
    qWarningNN << LOGSEC_CORE << "Feed auto-fetch is delayed because Game Mode is active.";
    return;
  }

  bool disable_update_with_window =
    (m_application->mainFormWidget()->isActiveWindow() || QApplication::activeModalWidget() != nullptr) &&
    m_globalAutoUpdateOnlyUnfocused;
  auto roots = m_feedsModel->serviceRoots();
  const auto full_caches = qlinq::from(roots)
                             .select([](ServiceRoot* root) -> CacheForServiceRoot* {
                               auto* cache = root->toCache();

                               if (cache != nullptr) {
                                 return cache;
                               }
                               else {
                                 return nullptr;
                               }
                             })
                             .where([](CacheForServiceRoot* cache) {
                               return cache != nullptr && cache->hasCachedData();
                             })
                             .toList();

  // Skip this round of auto-updating, but only if user disabled it when main window is active
  // and there are no caches to synchronize and no feeds forced to fetch by accounts.
  if ((m_feedFetchingPaused || disable_update_with_window) && full_caches.isEmpty() &&
      m_feedsRequestedToFetchByAccounts.isEmpty()) {
    qDebugNN << LOGSEC_CORE << "Delaying scheduled feed auto-download for some time since window "
             << "is focused and updates while focused are disabled by the "
             << "user (or paused) and all account caches are empty.";
    return;
  }

  if (!m_application->feedUpdateLock()->tryLock()) {
    qDebugNN << LOGSEC_CORE << "Delaying scheduled feed auto-downloads and message state synchronization for "
             << "some time due to another running update.";
    // Cannot update, quit.
    return;
  }

  m_application->feedUpdateLock()->unlock();

  // Resynchronize caches.
  if (!full_caches.isEmpty()) {
    synchronizeMessageData(full_caches);
  }

  if (m_feedFetchingPaused || disable_update_with_window) {
    qDebugNN << LOGSEC_CORE << "Delaying scheduled feed auto-download for some time since window "
             << "is focused or feed fetching is paused. Article cache was synchronised nonetheless.";
    return;
  }

  // Pass needed interval data and lets the model decide which feeds
  // should be updated in this pass.
  QDateTime current_time = QDateTime::currentDateTimeUtc();
  bool auto_update_now =
    m_globalAutoUpdateEnabled && m_lastAutoUpdate.addSecs(m_globalAutoUpdateInterval) < current_time;

  if (auto_update_now) {
    qDebugNN << LOGSEC_CORE << "Now it's time to auto-fetch articles because last auto-fetch was on"
             << QUOTE_W_SPACE(m_lastAutoUpdate) << "and next should be in"
             << NONQUOTE_W_SPACE(m_globalAutoUpdateInterval) << "seconds.";

    m_lastAutoUpdate = current_time;
  }

  QList<Feed*> feeds_for_update = m_feedsModel->feedsForScheduledUpdate(auto_update_now);

  for (const QPointer<Feed>& async_feed_fetch : std::as_const(m_feedsRequestedToFetchByAccounts)) {
    if (async_feed_fetch.isNull() || feeds_for_update.contains(async_feed_fetch.data())) {
      continue;
    }

    feeds_for_update.append(async_feed_fetch.data());
  }

  m_feedsRequestedToFetchByAccounts.clear();

  if (!feeds_for_update.isEmpty()) {
    // Request update for given feeds.
    updateFeeds(feeds_for_update);

    if (qlinq::from(feeds_for_update).any([](const Feed* fd) {
          return !fd->isQuiet();
        })) {
      // NOTE: OSD/bubble informing about performing of scheduled update can be shown now.
      m_application->showGuiMessage(Notification::Event::ArticlesFetchingStarted,
                                    {tr("Starting auto-download of some feeds' articles"),
                                     tr("I will auto-download new articles for %n feed(s).",
                                        nullptr,
                                        feeds_for_update.size()),
                                     QSystemTrayIcon::MessageIcon::Information});
    }
  }
}

void FeedReader::onFeedUpdatesFinished(FeedDownloadResults updated_feeds) {
  if (!updated_feeds.updatesFeedListDuringFetching()) {
    // NOTE: Counts were not updated during feed fetching, update them now.
    for (auto* acc : updated_feeds.updatedAccounts()) {
      acc->updateCounts();
    }
  }

  m_feedsModel->reloadWholeLayout();
  m_feedsModel->notifyWithCounts();

  if (!updated_feeds.erroredFeeds().isEmpty()) {
    QList<GuiAction> actions;
    if (auto* form = m_application->mainForm(); form != nullptr) {
      actions.append(GuiAction(tr("Show feeds with errors"), form, [form]() {
        form->showFeedsWithErrors();
      }));
    }

    m_application->showGuiMessage(Notification::Event::ArticlesFetchingError,
                                  {tr("Some feeds have errors"),
                                   tr("Some feeds threw an error when fetching articles."),
                                   QSystemTrayIcon::MessageIcon::Warning},
                                  GuiMessageDestination::configuredNotification(),
                                  actions);
  }

  emit feedUpdatesFinished(updated_feeds);
}

QList<MessageFilter*> FeedReader::messageFilters() const {
  return m_messageFilters;
}

void FeedReader::quit() {
  if (m_quitting) {
    return;
  }

  m_quitting = true;

  if (m_autoUpdateTimer->isActive()) {
    m_autoUpdateTimer->stop();
  }

  // Stop running updates.
  if (m_feedDownloader != nullptr) {
    QEventLoop loop(this);

    connect(m_feedDownloader, &FeedDownloader::stopRequestProcessed, &loop, &QEventLoop::quit);

    qDebugNN << LOGSEC_CORE << "Hooked feed fetch stopping signals.";
    QMetaObject::invokeMethod(m_feedDownloader, "stopRunningUpdate", Qt::ConnectionType::QueuedConnection);
    qDebugNN << LOGSEC_CORE << "Requested feed fetch stop.";
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    qDebugNN << LOGSEC_CORE << "Feed fetch stop was processed.";
    m_feedDownloaderThread->quit();
    m_feedDownloaderThread->wait();
    m_feedDownloader = nullptr;
    m_feedDownloaderThread = nullptr;
    qDebugNN << LOGSEC_CORE << "Feed downloader thread quits.";
  }

  if (m_application->settings()->value(GROUP(Messages), SETTING(Messages::ClearReadOnExit)).toBool()) {
    try {
      m_feedsModel->markItemCleared(m_feedsModel->rootItem(), true);
    }
    catch (const ApplicationException& ex) {
      qCriticalNN << LOGSEC_CORE << "Cannot clear items:" << NONQUOTE_W_SPACE_DOT(ex.message());
    }
  }

  m_feedsModel->stopServiceAccounts();
}

MessagesProxyModel* FeedReader::messagesProxyModel() const {
  return m_messagesProxyModel;
}

FeedsProxyModel* FeedReader::feedsProxyModel() const {
  return m_feedsProxyModel;
}
