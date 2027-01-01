// For license of this file, see <project-root-folder>/LICENSE.md.

#include "src/standardserviceroot.h"

#include "src/definitions.h"
#include "src/gui/formdiscoverfeeds.h"
#include "src/gui/formeditstandardaccount.h"
#include "src/gui/formstandardfeeddetails.h"
#include "src/gui/formstandardimportexport.h"
#include "src/parsers/atomparser.h"
#include "src/parsers/feedparser.h"
#include "src/parsers/gemlogparser.h"
#include "src/parsers/icalparser.h"
#include "src/parsers/jsonparser.h"
#include "src/parsers/mediawikiparser.h"
#include "src/parsers/rdfparser.h"
#include "src/parsers/rssparser.h"
#include "src/parsers/sitemapparser.h"
#include "src/parsers/wordpressjsonparser.h"
#include "src/quiterssimport.h"
#include "src/rssguard4import.h"
#include "src/standardcategory.h"
#include "src/standardfeed.h"
#include "src/standardfeedsimportexportmodel.h"
#include "src/standardserviceentrypoint.h"

#include <librssguard/database/databasequeries.h>
#include <librssguard/definitions/definitions.h>
#include <librssguard/exceptions/applicationexception.h>
#include <librssguard/exceptions/feedfetchexception.h>
#include <librssguard/exceptions/scriptexception.h>
#include <librssguard/exceptions/sqlexception.h>
#include <librssguard/filtering/messagefilter.h>
#include <librssguard/gui/actionmetadata.h>
#include <librssguard/gui/dialogs/formprogressworker.h>
#include <librssguard/gui/messagebox.h>
#include <librssguard/miscellaneous/application.h>
#include <librssguard/miscellaneous/feedreader.h>
#include <librssguard/miscellaneous/iconfactory.h>
#include <librssguard/miscellaneous/iofactory.h>
#include <librssguard/miscellaneous/localization.h>
#include <librssguard/miscellaneous/mutex.h>
#include <librssguard/miscellaneous/settings.h>
#include <librssguard/miscellaneous/settingskeys.h>
#include <librssguard/miscellaneous/systemfactory.h>
#include <librssguard/miscellaneous/textfactory.h>
#include <librssguard/network-web/networkfactory.h>
#include <librssguard/services/abstract/gui/formcategorydetails.h>
#include <qtlinq/qtlinq.h>

#if defined(ENABLE_COMPRESSED_SITEMAP)
#include "src/3rd-party/qcompressor/qcompressor.h"
#endif

#include <memory>
#include <variant>
#include <vector>

#include <QAction>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QPointer>
#include <QScopeGuard>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlTableModel>
#include <QStack>
#include <QThread>

namespace {
  bool belongsToAccount(const RootItem* item, const ServiceRoot* account) {
    for (auto* current = item; current != nullptr && !current->deleting(); current = current->parent()) {
      if (current == account) {
        return true;
      }
    }

    return false;
  }

  // NOTE: This runs for every downloaded feed and only has to tell changed data from unchanged data,
  // it guards nothing. SHA-1 is several times faster here than SHA-256.
  QByteArray quickHash(const QByteArray& data) {
    return QCryptographicHash::hash(data, QCryptographicHash::Algorithm::Sha1);
  }

  // Fingerprint of everything outside of the feed which decides what gets stored from its data.
  // Once it changes, the same feed data could give different articles than the last time.
  //
  // NOTE: Properties of the feed itself are not here, changing them resets the validator of the feed.
  QByteArray processingSetupOfFeed(const StandardFeed* feed) {
    QByteArray setup;
    QDataStream stream(&setup, QIODevice::OpenModeFlag::WriteOnly);
    Settings* settings = qApp->settings();

    // Article filters see every article of the feed, so changed filters have to see the same articles again.
    for (const QPointer<MessageFilter>& filter : feed->messageFilters()) {
      if (!filter.isNull() && filter->enabled()) {
        stream << filter->id() << filter->sortOrder() << filter->script();
      }
    }

    // These keep old articles away from the database.
    const bool avoid_old_articles = settings->value(GROUP(Messages), SETTING(Messages::AvoidOldArticles)).toBool();

    stream << avoid_old_articles;

    if (avoid_old_articles) {
      stream << settings->value(GROUP(Messages), SETTING(Messages::DateTimeToAvoidArticle)).toDateTime()
             << settings->value(GROUP(Messages), SETTING(Messages::HoursToAvoidArticle)).toInt();
    }

    // These remove articles over the limit right after they are stored.
    const int articles_to_keep = settings->value(GROUP(Messages), SETTING(Messages::LimitCountOfArticles)).toInt();

    stream << articles_to_keep;

    if (articles_to_keep > 0) {
      stream << settings->value(GROUP(Messages), SETTING(Messages::LimitDoNotRemoveStarred)).toBool()
             << settings->value(GROUP(Messages), SETTING(Messages::LimitDoNotRemoveUnread)).toBool();
    }

    // These change how the articles are stored and whether their changes are stored too.
    stream << settings->value(GROUP(Messages), SETTING(Messages::FixupFutureArticleDateTimes)).toBool()
           << settings->value(GROUP(Messages), SETTING(Messages::IgnoreContentsChanges)).toBool();

    return quickHash(setup);
  }
} // namespace

StandardServiceRoot::StandardServiceRoot(RootItem* parent)
  : ServiceRoot(parent), m_spacingSameHostsRequests(0) {
  setIcon(StandardServiceEntryPoint().icon());
  setDescription(tr("This is the obligatory service account for standard RSS/RDF/ATOM feeds."));
}

StandardServiceRoot::~StandardServiceRoot() {
}

QNetworkProxy StandardServiceRoot::networkProxyForItem(RootItem* item) const {
  if (item != nullptr && item->kind() == RootItem::Kind::Feed) {
    auto* std_feed = qobject_cast<StandardFeed*>(item);

    if (!std_feed->useAccountProxy()) {
      return std_feed->networkProxy();
    }
  }

  return ServiceRoot::networkProxyForItem(item);
}

void StandardServiceRoot::onDatabaseCleanup() {
  for (Feed* fd : getSubTreeFeeds()) {
    qobject_cast<StandardFeed*>(fd)->resetHttpValidator();
  }
}

void StandardServiceRoot::onAfterFeedsPurged(const QList<Feed*>& feeds) {
  for (Feed* fd : feeds) {
    static_cast<StandardFeed*>(fd)->resetHttpValidator();
  }

  ServiceRoot::onAfterFeedsPurged(feeds);
}

void StandardServiceRoot::start(bool freshly_activated) {
  DatabaseQueries::loadRootFromDatabase<StandardCategory, StandardFeed>(this);

  if (getSubTreeFeeds().isEmpty()) {
    // In other words, if there are no feeds or categories added.
    MsgBox::
    show({},
         QMessageBox::Icon::Warning,
         tr("First steps"),
         tr("This new profile does not include any feeds. What do you want to do?"),

         tr("Import from RSS Guard 4.x: Only standard RSS/ATOM feeds, folders, articles, labels and queries are "
            "imported. Article filters are imported too but with old syntax. You have to double check and fix them "
            "after the migration. Article filters assignments are NOT migrated. Make sure to "
            "assign them again after the migration. Only latest database file "
            "version from newest RSS Guard 4.x is supported.\n\n"
            "Import from QuiteRSS: All feeds, folders, articles and labels are imported. Only latest database file "
            "version from newest available QuiteRSS is supported.\n\n"
            "Load from OPML file: Standard OPML 2.0 file import.\n\n"
            "Load default feeds: Will load small set of various interesting feeds."),
         {},
         QMessageBox::StandardButton::Ignore,
         QMessageBox::StandardButton::Ignore,
         {},
         {GuiAction(tr("Import from &RSS Guard 4.x"),
                    this,
                    [this]() {
        importFromRssGuard4();
      }),
          GuiAction(tr("Import from &QuiteRSS"),
                    this,
                    [this]() {
        importFromQuiteRss();
      }),
          GuiAction(tr("Load from &OPML file"),
                    this,
                    [this]() {
        importFeeds();
      }),
          GuiAction(tr("Load &default feeds"), this, [this]() {
        loadDefaultFeeds();
      })});

    requestItemExpand({this}, true);
  }
}

void StandardServiceRoot::stop() {
  qDebugNN << LOGSEC_STANDARD << "Stopping StandardServiceRoot instance.";
}

QString StandardServiceRoot::code() const {
  return StandardServiceEntryPoint().code();
}

bool StandardServiceRoot::canBeEdited() const {
  return true;
}

FormAccountDetails* StandardServiceRoot::accountSetupDialog() const {
  return new FormEditStandardAccount(qApp->mainFormWidget());
}

void StandardServiceRoot::updateItemTitle(RootItem* item, const QString& new_title) {
  if (item->kind() == RootItem::Kind::Category) {
    item->setTitle(new_title);

    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::createOverwriteCategory(db, item->toCategory(), accountId(), item->parent()->id());
    });
  }
  else if (item->kind() == RootItem::Kind::Feed) {
    item->setTitle(new_title);

    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::createOverwriteFeed(db, item->toFeed(), accountId(), item->parent()->id());
    });
  }
}

void StandardServiceRoot::editItems(const QList<RootItem*>& items) {
  auto feeds = qlinq::from(items).ofType<Feed*>();

  if (!feeds.isEmpty()) {
    QScopedPointer<FormStandardFeedDetails> form_pointer(new FormStandardFeedDetails(this,
                                                                                     nullptr,
                                                                                     {},
                                                                                     qApp->mainFormWidget()));

    form_pointer->addEditFeed<StandardFeed>(feeds.toList());
    return;
  }

  if (items.first()->kind() == RootItem::Kind::ServiceRoot) {
    QScopedPointer<FormEditStandardAccount> p(qobject_cast<FormEditStandardAccount*>(accountSetupDialog()));

    p->addEditAccount(this);
    return;
  }

  ServiceRoot::editItems(items);
}

bool StandardServiceRoot::supportsFeedAdding() const {
  return true;
}

bool StandardServiceRoot::supportsCategoryAdding() const {
  return true;
}

void StandardServiceRoot::addNewFeed(RootItem* selected_item, const QString& url) {
  if (!qApp->feedUpdateLock()->tryLock()) {
    // Lock was not obtained because
    // it is used probably by feed updater or application
    // is quitting.
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot add item"),
                          tr("Cannot add feed because another critical operation is ongoing."),
                          QSystemTrayIcon::MessageIcon::Warning});

    return;
  }

  QScopedPointer<FormDiscoverFeeds> form_discover(new FormDiscoverFeeds(this,
                                                                        selected_item,
                                                                        url,
                                                                        qApp->mainFormWidget()));

  if (form_discover->exec() == ADVANCED_FEED_ADD_DIALOG_CODE) {
    QScopedPointer<FormStandardFeedDetails> form_pointer(new FormStandardFeedDetails(this,
                                                                                     selected_item,
                                                                                     url,
                                                                                     qApp->mainFormWidget()));

    form_pointer->addEditFeed<StandardFeed>();
  }

  qApp->feedUpdateLock()->unlock();
}

Qt::ItemFlags StandardServiceRoot::additionalFlags(int column) const {
  return ServiceRoot::additionalFlags(column) | Qt::ItemFlag::ItemIsDragEnabled | Qt::ItemFlag::ItemIsDropEnabled;
}

void StandardServiceRoot::spaceHost(const QString& host, const QString& url) {
  if (m_spacingSameHostsRequests <= 0 || host.simplified().isEmpty()) {
    // Spacing not enabled or host information unavailable.
    return;
  }

  QMutexLocker lck(&m_spacingMutex);
  const QDateTime now = QDateTime::currentDateTimeUtc();
  const QDateTime last_slot = m_spacingHosts.value(host);
  const qint64 msecs_to_wait = last_slot.isValid() ? now.msecsTo(last_slot.addSecs(m_spacingSameHostsRequests)) : 0;

  if (msecs_to_wait <= 0) {
    // The host was not used within the spacing period.
    resetHostSpacing(host, now);
    return;
  }

  if (m_hostWaitInterrupts > 0) {
    // Nobody waits for the result anymore, so the host's slot is left to others.
    throw ApplicationException(tr("waiting for the host was cancelled"));
  }

  resetHostSpacing(host, now.addMSecs(msecs_to_wait));
  qDebugNN << LOGSEC_STANDARD << "Freezing feed with URL" << QUOTE_W_SPACE(url) << "for"
           << NONQUOTE_W_SPACE(msecs_to_wait)
           << "milliseconds, because its host was used for fetching another feed during the spacing period.";

  QDeadlineTimer deadline(msecs_to_wait);

  // The wait is woken up early only to be interrupted.
  while (m_hostWaitInterrupts <= 0 && !deadline.hasExpired()) {
    m_spacingWait.wait(&m_spacingMutex, deadline);
  }

  if (m_hostWaitInterrupts > 0 && !deadline.hasExpired()) {
    throw ApplicationException(tr("waiting for the host was cancelled"));
  }

  qDebugNN << LOGSEC_STANDARD << "Freezing feed with URL" << QUOTE_W_SPACE(url) << "is done.";
}

void StandardServiceRoot::interruptHostWaits() {
  QMutexLocker lck(&m_spacingMutex);
  const QDateTime now = QDateTime::currentDateTimeUtc();

  ++m_hostWaitInterrupts;

  // Interrupted waits make no requests, so the slots they took in the future are given back.
  for (auto slot = m_spacingHosts.begin(); slot != m_spacingHosts.end(); ++slot) {
    if (slot.value() > now) {
      slot.value() = now;
    }
  }

  m_spacingWait.wakeAll();
}

void StandardServiceRoot::resumeHostWaits() {
  QMutexLocker lck(&m_spacingMutex);

  m_hostWaitInterrupts = qMax(0, m_hostWaitInterrupts - 1);
}

bool StandardServiceRoot::hostWaitsInterrupted() {
  QMutexLocker lck(&m_spacingMutex);

  return m_hostWaitInterrupts > 0;
}

qint64 StandardServiceRoot::acquireHostSlot(const QString& host) {
  if (m_spacingSameHostsRequests <= 0 || host.simplified().isEmpty()) {
    return 0;
  }

  QMutexLocker lck(&m_spacingMutex);
  const QDateTime now = QDateTime::currentDateTimeUtc();
  const QDateTime last_slot = m_spacingHosts.value(host);

  if (last_slot.isValid()) {
    const qint64 msecs_to_wait = now.msecsTo(last_slot.addSecs(m_spacingSameHostsRequests));

    if (msecs_to_wait > 0) {
      return msecs_to_wait;
    }
  }

  resetHostSpacing(host, now);
  return 0;
}

qint64 StandardServiceRoot::acquireFeedFetchSlot(Feed* feed) {
  auto* standard_feed = static_cast<StandardFeed*>(feed);

  // Only feeds downloaded from URLs make requests to remote hosts here.
  return standard_feed->sourceType() == StandardFeed::SourceType::Url
           ? acquireHostSlot(QUrl(standard_feed->source()).host())
           : 0;
}

void StandardServiceRoot::resetHostSpacing(const QString& host, const QDateTime& next_dt) {
  m_spacingHosts.insert(host, next_dt);
  qDebugNN << LOGSEC_STANDARD << "Setting spacing for" << QUOTE_W_SPACE(host) << "to" << QUOTE_W_SPACE_DOT(next_dt);
}

QList<Message> StandardServiceRoot::obtainNewMessages(Feed* feed,
                                                      const QHash<ServiceRoot::BagOfMessages, QStringList>&
                                                      stated_messages,
                                                      const QHash<QString, QStringList>& tagged_messages) {
  Q_UNUSED(stated_messages)
  Q_UNUSED(tagged_messages)

  return obtainNewMessagesImpl(feed, nullptr);
}

FeedFetchResult StandardServiceRoot::obtainNewMessagesForUpdate(Feed* feed,
                                                                const QHash<ServiceRoot::BagOfMessages, QStringList>&
                                                                stated_messages,
                                                                const QHash<QString, QStringList>& tagged_messages) {
  Q_UNUSED(stated_messages)
  Q_UNUSED(tagged_messages)

  FeedFetchResult result;
  result.messages = obtainNewMessagesImpl(feed, &result.afterMessagesStored);
  return result;
}

QList<Message> StandardServiceRoot::obtainNewMessagesImpl(Feed* feed, std::function<void()>* after_messages_stored) {
  StandardFeed* f = static_cast<StandardFeed*>(feed);
  QString host = QUrl(f->source()).host();
  QUrl source_url(f->source());
  QByteArray feed_contents;
  int download_timeout = f->updateTimeout();

  if (download_timeout <= 0) {
    download_timeout = qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::UpdateTimeout)).toInt();
  }

  QList<QPair<QByteArray, QByteArray> > headers = {
    {HTTP_HEADERS_ACCEPT, StandardFeed::idealHttpAcceptForFeedType(f->type()).toLocal8Bit()}};

  const QString requested_source = f->source();
  const auto requested_source_type = f->sourceType();
  const auto requested_type = f->type();
  auto validator = f->httpValidator();
  const QByteArray processing_setup = processingSetupOfFeed(f);
  const bool processing_setup_changed = processing_setup != validator.processingSetup;
  QString etag;

  if (processing_setup_changed) {
    // All articles have to be processed again, so the server must not skip sending them
    // and the same feed data must not be recognized.
    validator.value.clear();
    validator.contentHash.clear();
    validator.processingSetup = processing_setup;
  }

  // The validator is saved only after the articles are stored.
  // A failed parse or write must retry the last successfully stored version.
  const auto stage_validator = [&](const QByteArray& content_hash) {
    if (after_messages_stored == nullptr || requested_type == StandardFeed::Type::MediaWiki ||
        (!processing_setup_changed && etag == validator.value && content_hash == validator.contentHash)) {
      return;
    }

    auto new_validator = validator;

    new_validator.value = etag;
    new_validator.contentHash = content_hash;

    *after_messages_stored = [feed = QPointer<StandardFeed>(f),
                              requested_source,
                              requested_source_type,
                              requested_type,
                              new_validator]() {
      if (feed && feed->source() == requested_source && feed->type() == requested_type &&
          feed->sourceType() == requested_source_type) {
        feed->setHttpValidator(new_validator);
      }
    };
  };

  if (f->sourceType() == StandardFeed::SourceType::Url) {
    // The feed downloader took the host's slot with acquireFeedFetchSlot() before calling this.
    qDebugNN << LOGSEC_STANDARD << "Downloading URL" << QUOTE_W_SPACE(feed->source()) << "to obtain feed data.";

    headers << StandardFeed::httpHeadersToList(f->httpHeaders());
    headers << NetworkFactory::generateBasicAuthHeader(f->protection(), f->username(), f->password());

    if (requested_type != StandardFeed::Type::MediaWiki && !validator.value.isEmpty()) {
      headers.append({QSL("If-None-Match").toLocal8Bit(), validator.value.toLocal8Bit()});

      qDebugNN << "Using ETag value:" << QUOTE_W_SPACE_DOT(validator.value);
    }

    auto network_result =
      NetworkFactory::performNetworkOperation(requested_source,
                                              download_timeout,
                                              {},
                                              feed_contents,
                                              QNetworkAccessManager::Operation::GetOperation,
                                              headers,
                                              false,
                                              {},
                                              {},
                                              f->useAccountProxy() ? networkProxy() : f->networkProxy(),
                                              f->http2Status(),
                                              f->ignoreCookies() ? NetworkFactory::CookiePolicy::IgnoreCookies
                                                                 : NetworkFactory::CookiePolicy::UseSharedCookieJar);

    // Update last datetime this host was used.
    // resetHostSpacing(host);

    qDebugNN << LOGSEC_STANDARD << "Received" << QUOTE_W_SPACE(network_result.m_cookies.size()) << "HTTP cookies.";

    if (network_result.m_networkError != QNetworkReply::NetworkError::NoError) {
      qWarningNN << LOGSEC_STANDARD << "Error" << QUOTE_W_SPACE(network_result.m_networkError)
                 << "during fetching of new messages for feed" << QUOTE_W_SPACE_DOT(feed->source());
      throw FeedFetchException(Feed::Status::NetworkError,
                               NetworkFactory::networkErrorText(network_result.m_networkError),
                               QVariant::fromValue(network_result));
    }
    else {
      if (network_result.m_url.isValid()) {
        source_url = network_result.m_url;
      }

      etag = network_result.m_headers.value(QSL("etag"));

      if (network_result.m_httpCode == HTTP_CODE_NOT_MODIFIED && etag.isEmpty()) {
        // HTTP/304 does not have to repeat the ETag, the one sent to the server stays.
        etag = validator.value;
      }

      if (network_result.m_httpCode == HTTP_CODE_NOT_MODIFIED && feed_contents.trimmed().isEmpty()) {
        if (f->type() == StandardFeed::Type::MediaWiki) {
          throw FeedFetchException(Feed::Status::ParsingError,
                                   tr("MediaWiki API returned HTTP 304 without the required JSON catalog."));
        }

        // We very likely used "eTag" before and server reports that
        // content was not modified since.
        qWarningNN << LOGSEC_STANDARD << QUOTE_W_SPACE(feed->source())
                   << "reported HTTP/304, meaning that the remote file did not change since last time we checked it.";

        // The stored articles still match the feed data, only the ETag could change.
        stage_validator(validator.contentHash);
        return {};
      }
    }
  }
  else if (f->sourceType() == StandardFeed::SourceType::LocalFile) {
    feed_contents = IOFactory::readFile(feed->source());
  }
  else {
    qDebugNN << LOGSEC_STANDARD << "Running custom script" << QUOTE_W_SPACE(feed->source()) << "to obtain feed data.";

    // Use script to generate feed file.
    try {
      feed_contents = StandardFeed::generateFeedFileWithScript(feed->source(), download_timeout);
    }
    catch (const ScriptException& ex) {
      qCriticalNN << LOGSEC_STANDARD
                  << "Custom script for generating feed file failed:" << QUOTE_W_SPACE_DOT(ex.message());

      throw FeedFetchException(Feed::Status::OtherError, ex.message());
    }
  }

  // Sitemap parser supports gzip-encoded data too.
  // We need to decode it here before encoding
  // stuff kicks in.
  if (SitemapParser::isGzip(feed_contents)) {
#if defined(ENABLE_COMPRESSED_SITEMAP)
    qWarningNN << LOGSEC_STANDARD << "Decompressing gzipped feed data.";

    QByteArray uncompressed_feed_contents;

    if (!QCompressor::gzipDecompress(feed_contents, uncompressed_feed_contents)) {
      throw ApplicationException("gzip decompression failed");
    }

    feed_contents = uncompressed_feed_contents;
#else
    qWarningNN << LOGSEC_STANDARD << "This feed is gzipped.";
#endif
  }

  if (!f->postProcessScript().simplified().isEmpty()) {
    qDebugNN << LOGSEC_STANDARD << "We will process feed data with post-process script.";

    try {
      feed_contents =
        StandardFeed::postProcessFeedFileWithScript(f->postProcessScript(), feed_contents, download_timeout);
    }
    catch (const ScriptException& ex) {
      qCriticalNN << LOGSEC_STANDARD
                  << "Post-processing script for feed file failed:" << QUOTE_W_SPACE_DOT(ex.message());

      throw FeedFetchException(Feed::Status::OtherError, ex.message());
    }
  }

  // Many servers send no ETag or ignore it and send the same feed data again and again.
  // Data which were already processed are recognized here, so that they are not parsed
  // and compared with the database for nothing, the same way as with HTTP/304.
  //
  // NOTE: This is only done when the articles come from the feed data alone. Comments and full articles
  // are downloaded from other places, which change on their own.
  const bool articles_come_from_feed_data_only =
    f->type() != StandardFeed::Type::MediaWiki && !f->fetchCommentsEnabled() &&
    !(f->articleFetchFormat() && f->articleDownloadTiming() == StandardFeed::ArticleDownloadTiming::DuringRefresh);
  const QByteArray content_hash = articles_come_from_feed_data_only ? quickHash(feed_contents) : QByteArray();

  if (!content_hash.isEmpty() && content_hash == validator.contentHash) {
    qDebugNN << LOGSEC_STANDARD << "Feed data of" << QUOTE_W_SPACE(feed->source())
             << "did not change since they were processed the last time, there is nothing new.";

    stage_validator(content_hash);
    return {};
  }

  QString formatted_feed_contents = TextFactory::fromEncoding(feed_contents, f->encoding());

  // Feed data are downloaded and encoded.
  // Parse data and obtain messages.
  QList<Message> messages;
  std::shared_ptr<FeedParser> parser;
  QElapsedTimer tmr;

  tmr.start();

  switch (f->type()) {
    case StandardFeed::Type::Rss0X:
    case StandardFeed::Type::Rss2X:
      parser = std::make_shared<RssParser>(formatted_feed_contents);
      break;

    case StandardFeed::Type::Rdf:
      parser = std::make_shared<RdfParser>(formatted_feed_contents);
      break;

    case StandardFeed::Type::Atom10:
      parser = std::make_shared<AtomParser>(formatted_feed_contents);
      break;

    case StandardFeed::Type::Json:
      parser = std::make_shared<JsonParser>(formatted_feed_contents);
      break;

    case StandardFeed::Type::iCalendar:
      parser = std::make_shared<IcalParser>(formatted_feed_contents);
      break;

    case StandardFeed::Type::Gemlog:
      parser = std::make_shared<GemlogParser>(formatted_feed_contents);
      break;

    case StandardFeed::Type::Sitemap:
      parser = std::make_shared<SitemapParser>(formatted_feed_contents);
      break;

    case StandardFeed::Type::WordpressJson:
      parser = std::make_shared<WordpressJsonParser>(formatted_feed_contents, source_url);
      break;

    case StandardFeed::Type::MediaWiki:
      parser = std::make_shared<MediaWikiParser>(formatted_feed_contents, source_url);
      break;

    default:
      throw FeedFetchException(Feed::Status::ParsingError, tr("Unsupported feed type."));
  }

  parser->setFeed(f);
  parser->setArticleDateMode(f->publishedInsteadOfUpdatedTime());
  parser->setFetchComments(f->fetchCommentsEnabled());
  parser->setResourceHandler([&](const QUrl& url) {
    QByteArray resource;
    NetworkResult resource_result =
      NetworkFactory::performNetworkOperation(url.toString(),
                                              download_timeout,
                                              {},
                                              resource,
                                              QNetworkAccessManager::Operation::GetOperation,
                                              headers,
                                              false,
                                              {},
                                              {},
                                              f->useAccountProxy() ? networkProxy() : f->networkProxy(),
                                              f->http2Status(),
                                              f->ignoreCookies() ? NetworkFactory::CookiePolicy::IgnoreCookies
                                                                 : NetworkFactory::CookiePolicy::UseSharedCookieJar);

    if (resource_result.m_networkError != QNetworkReply::NetworkError::NoError) {
      qWarningNN << LOGSEC_STANDARD << "Failed to fetch resource embedded into feed" << QUOTE_W_SPACE_DOT(url);
    }

    return resource;
  });

  if (!f->dateTimeFormat().isEmpty()) {
    parser->setDateTimeFormat(f->dateTimeFormat());
  }

  parser->setDontUseRawXmlSaving(f->dontUseRawXmlSaving());

  // Raw contents of articles are only read by article filters.
  parser->setRawContentsNeeded(!f->messageFilters().isEmpty());
  messages = parser->messages();

  qDebugNN << LOGSEC_STANDARD << "XML parsing for feed" << QUOTE_W_SPACE(f->title()) << "took"
           << NONQUOTE_W_SPACE(tmr.elapsed()) << "ms.";

  if (!parser->dateTimeFormat().isEmpty()) {
    f->setDateTimeFormat(parser->dateTimeFormat());
  }

  // The completion callback outlives this function; release references to its locals.
  parser->setResourceHandler({});

  if (messages.isEmpty() && f->reportAsBrokenIfEmpty()) {
    throw FeedFetchException(Feed::Status::ContainsNoArticles, tr("feed is working, but is empty"));
  }

  if (const auto format = f->articleFetchFormat();
      format && f->articleDownloadTiming() == StandardFeed::ArticleDownloadTiming::DuringRefresh &&
      f->type() != StandardFeed::Type::MediaWiki && FeedReader::fullArticleExtractionUnavailableReason().isEmpty()) {
    for (Message& msg : messages) {
      QUrl url = msg.m_url;

      if (!url.isValid() || url.isEmpty()) {
        qWarningNN << LOGSEC_STANDARD << "Cannot call article extractor with empty or invalid URL.";
        continue;
      }

      msg.setFetchedContents(FeedReader::getFullArticle(f, url, *format), *format);
    }
  }

  // Only MediaWiki stages a parser checkpoint. Other parsers can release their documents before storage.
  if (after_messages_stored != nullptr && f->type() == StandardFeed::Type::MediaWiki) {
    *after_messages_stored = [parser]() {
      parser->commitCustomDatabaseData();
    };
  }
  else {
    stage_validator(content_hash);
  }

  return messages;
}

std::optional<Message> StandardServiceRoot::modifyArticleOnOpen(Feed& feed, const Message& message) {
  auto* standard_feed = qobject_cast<StandardFeed*>(&feed);

  if (standard_feed == nullptr ||
      standard_feed->articleDownloadTiming() != StandardFeed::ArticleDownloadTiming::OnOpen ||
      message.m_contentsKind != Message::ContentsKind::Original ||
      standard_feed->type() == StandardFeed::Type::MediaWiki) {
    return std::nullopt;
  }

  const auto format = standard_feed->articleFetchFormat();
  const QUrl url(message.m_url);

  if (!format || !url.isValid() || url.host().isEmpty() ||
      (url.scheme() != QL1S("http") && url.scheme() != QL1S("https")) ||
      !FeedReader::fullArticleExtractionUnavailableReason().isEmpty()) {
    return std::nullopt;
  }

  Message updated(message);
  updated.setFetchedContents(FeedReader::getFullArticle(standard_feed, url, *format), *format);
  return updated;
}

QList<QAction*> StandardServiceRoot::feedContextActions(const QList<RootItem*>& selected_items,
                                                        RootItem* focused_item,
                                                        QObject& action_owner) {
  auto actions = ServiceRoot::feedContextActions(selected_items, focused_item, action_owner);
  QList<QAction*> selection_actions;

  const QPointer<StandardFeed> feed(qobject_cast<StandardFeed*>(focused_item));

  if (selected_items.size() == 1 && feed.data() == selected_items.constFirst() && belongsToAccount(feed, this)) {
    auto* clone = new QAction(qApp->icons()->fromTheme(QSL("edit-copy")), tr("Clone this"), &action_owner);
    clone->setObjectName(QSL("m_actionCloneFeed"));
    ActionMetadata::set(*clone,
                        {QSL("clone-feed"),
                         tr("Clone feed"),
                         {tr("duplicate feed"), tr("copy feed")},
                         ActionCategory::Feeds,
                         ActionScope::FeedSelection});
    connect(clone, &QAction::triggered, this, [this, feed]() {
      if (belongsToAccount(feed, this)) {
        cloneFeed(*feed);
      }
    });
    selection_actions.append(clone);
  }

  if (!selected_items.isEmpty() && qlinq::from(selected_items).all([](RootItem* it) {
    return it->kind() == RootItem::Kind::ServiceRoot || it->kind() == RootItem::Kind::Feed ||
           it->kind() == RootItem::Kind::Category;
  })) {
    QList<QPointer<RootItem> > selection;
    selection.reserve(selected_items.size());

    for (auto* item : selected_items) {
      selection.append(QPointer<RootItem>(item));
    }

    auto* fetch = new QAction(qApp->icons()->fromTheme(QSL("download"), QSL("emblem-downloads")),
                              tr("Fetch metadata"),
                              &action_owner);
    ActionMetadata::set(*fetch,
                        {QSL("fetch-metadata"),
                         {},
                         {tr("refresh"), tr("update feed details")},
                         ActionCategory::Feeds,
                         ActionScope::FeedSelection});
    connect(fetch, &QAction::triggered, this, [this, selection = std::move(selection)]() {
      fetchMetadataForSelection(selection);
    });
    selection_actions.append(fetch);
  }

  if (!actions.isEmpty() && !selection_actions.isEmpty()) {
    auto* sep = new QAction(&action_owner);
    sep->setSeparator(true);
    actions.append(sep);
  }

  actions.append(selection_actions);
  return actions;
}

void StandardServiceRoot::cloneFeed(const StandardFeed& source) {
  if (!qApp->feedUpdateLock()->tryLock()) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot clone feed"),
                          tr("Cannot clone feed because another critical operation is ongoing."),
                          QSystemTrayIcon::MessageIcon::Warning});
    return;
  }

  const auto unlock = qScopeGuard([]() {
    qApp->feedUpdateLock()->unlock();
  });
  auto* parent = source.parent();
  auto clone = source.cloneConfiguration();
  constexpr int max_feed_title_length = 400;
  const QString copy_title = tr("%1 (copy)");
  const int decoration_length = int(copy_title.arg(QString()).size());
  clone->setTitle(copy_title.arg(TextFactory::shorten(clone->title(), max_feed_title_length - decoration_length)));

  QList<QPointer<MessageFilter> > filters;

  for (const auto& filter : source.messageFilters()) {
    if (filter != nullptr) {
      filters.append(filter);
    }
  }

  try {
    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      auto connection = db;

      if (!connection.transaction()) {
        THROW_EX(SqlException, connection.lastError());
      }

      auto rollback = qScopeGuard([&]() {
        connection.rollback();
      });
      DatabaseQueries::createOverwriteFeed(connection, clone.get(), accountId(), parent->id());

      for (const auto& filter : std::as_const(filters)) {
        DatabaseQueries::assignMessageFilterToFeed(connection, clone->id(), filter->id());
      }

      if (!connection.commit()) {
        THROW_EX(SqlException, connection.lastError());
      }

      rollback.dismiss();
    });
  }
  catch (const ApplicationException& ex) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot clone feed"),
                          tr("Cannot save feed: %1").arg(ex.message()),
                          QSystemTrayIcon::MessageIcon::Critical});
    return;
  }

  clone->setMessageFilters(filters);
  auto* cloned_feed = clone.release();
  requestItemReassignment(cloned_feed, parent);
  itemChanged({cloned_feed});
  editItems({cloned_feed});
}

QVariantHash StandardServiceRoot::customDatabaseData() const {
  QVariantHash data = ServiceRoot::customDatabaseData();

  data[QSL("title")] = title();
  data[QSL("icon")] = IconFactory::toByteArray(icon());
  data[QSL("requests_spacing")] = spacingSameHostsRequests();

  return data;
}

void StandardServiceRoot::setCustomDatabaseData(const QVariantHash& data) {
  ServiceRoot::setCustomDatabaseData(data);

  setTitle(data.value(QSL("title"), defaultTitle()).toString());

  QByteArray icon_data = data.value(QSL("icon")).toByteArray();

  if (!icon_data.isEmpty()) {
    setIcon(IconFactory::fromByteArray(icon_data));
  }

  setSpacingSameHostsRequests(data.value(QSL("requests_spacing")).toInt());
}

QString StandardServiceRoot::defaultTitle() {
  return SystemFactory::loggedInUser() + QSL(" (RSS/ATOM/JSON)");
}

QString StandardServiceRoot::importSourceKey(const Feed& feed) {
  return feed.source().toLower();
}

QSet<QString> StandardServiceRoot::importSourceKeys(const RootItem& destination) {
  QSet<QString> sources;

  for (const Feed* feed : destination.getSubTreeFeeds()) {
    sources.insert(importSourceKey(*feed));
  }

  return sources;
}

bool StandardServiceRoot::mergeImportExportModel(FeedsImportExportModel* model,
                                                 RootItem* target_root_node,
                                                 QString& output_message) {
  QStack<RootItem*> original_parents;

  original_parents.push(target_root_node);
  QStack<RootItem*> new_parents;

  new_parents.push(model->sourceModel()->rootItem());
  bool some_feed_category_error = false;
  auto existing_sources = importSourceKeys(*target_root_node);

  // Iterate all new items we would like to merge into current model.
  while (!new_parents.isEmpty()) {
    RootItem* target_parent = original_parents.pop();
    RootItem* source_parent = new_parents.pop();
    auto sour_chi = source_parent->childItems();

    for (RootItem* source_item : std::as_const(sour_chi)) {
      if (!model->sourceModel()->isItemChecked(source_item)) {
        // We can skip this item, because it is not checked and should not be imported.
        // NOTE: All descendants are thus skipped too.
        continue;
      }

      if (source_item->kind() == RootItem::Kind::Category) {
        auto* source_category = qobject_cast<StandardCategory*>(source_item);
        auto* target_category = qlinq::from(target_parent->childItems(RootItem::Kind::Category))
          .firstOrDefault([source_category](const RootItem* child) {
          return child->title() == source_category->title();
        })
          .value_or(nullptr);

        if (target_category == nullptr) {
          auto new_category = std::make_unique<StandardCategory>(*source_category);
          new_category->clearChildren();

          try {
            qApp->database()->worker()->write([&](const QSqlDatabase& db) {
              DatabaseQueries::createOverwriteCategory(db,
                                                       new_category.get(),
                                                       target_root_node->account()->accountId(),
                                                       target_parent->id());
            });
          }
          catch (const ApplicationException& ex) {
            some_feed_category_error = true;
            qCriticalNN << LOGSEC_STANDARD << "Cannot import category:" << QUOTE_W_SPACE_DOT(ex.message());
            continue;
          }

          target_category = new_category.release();
          requestItemReassignment(target_category, target_parent);
        }

        original_parents.push(target_category);
        new_parents.push(source_category);
      }
      else if (source_item->kind() == RootItem::Kind::Feed) {
        auto* source_feed = qobject_cast<StandardFeed*>(source_item);
        const auto source_key = importSourceKey(*source_feed);

        if (existing_sources.contains(source_key)) {
          continue;
        }

        auto* new_feed = new StandardFeed(*source_feed);

        try {
          qApp->database()->worker()->write([&](const QSqlDatabase& db) {
            DatabaseQueries::createOverwriteFeed(db,
                                                 new_feed,
                                                 target_root_node->account()->accountId(),
                                                 target_parent->id());
          });

          existing_sources.insert(source_key);
          requestItemReassignment(new_feed, target_parent);
        }
        catch (const ApplicationException& ex) {
          qCriticalNN << LOGSEC_STANDARD << "Cannot import feed:" << QUOTE_W_SPACE_DOT(ex.message());
          some_feed_category_error = true;
        }
      }
    }
  }

  if (some_feed_category_error) {
    output_message = tr("Some feeds/folders were not imported due to error, check debug log for more details.");
  }
  else {
    output_message = tr("Import was completely successful.");
  }

  return !some_feed_category_error;
}

int StandardServiceRoot::spacingSameHostsRequests() const {
  return m_spacingSameHostsRequests;
}

void StandardServiceRoot::setSpacingSameHostsRequests(int spacing) {
  m_spacingSameHostsRequests = qMin(spacing, MAX_SPACING_SECONDS);
}

void StandardServiceRoot::addNewCategory(RootItem* selected_item) {
  if (!qApp->feedUpdateLock()->tryLock()) {
    // Lock was not obtained because
    // it is used probably by feed updater or application
    // is quitting.
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot add folder"),
                          tr("Cannot add folder because another critical operation is ongoing."),
                          QSystemTrayIcon::MessageIcon::Warning});

    // Thus, cannot delete and quit the method.
    return;
  }

  QScopedPointer<FormCategoryDetails> form_pointer(new FormCategoryDetails(this,
                                                                           selected_item,
                                                                           qApp->mainFormWidget()));

  form_pointer->addEditCategory<StandardCategory>();
  qApp->feedUpdateLock()->unlock();
}

void StandardServiceRoot::loadDefaultFeeds() {
  QString target_opml_file = APP_INITIAL_FEEDS_PATH + QDir::separator() + FEED_INITIAL_OPML_PATTERN;
  QString current_locale = qApp->localization()->loadedLanguage();
  QString file_to_load;

  if (QFile::exists(target_opml_file.arg(current_locale))) {
    file_to_load = target_opml_file.arg(current_locale);
  }
  else if (QFile::exists(target_opml_file.arg(QSL(DEFAULT_LOCALE)))) {
    file_to_load = target_opml_file.arg(QSL(DEFAULT_LOCALE));
  }

  FeedsImportExportModel model(this);
  QString output_msg;

  try {
    model.importAsOPML20(IOFactory::readFile(file_to_load), false, false, false);
    model.checkAllItems();

    if (mergeImportExportModel(&model, this, output_msg)) {
      requestItemExpand(getSubTree<RootItem>(), true);
    }
  }
  catch (ApplicationException& ex) {
    MsgBox::show({}, QMessageBox::Critical, tr("Error when loading initial feeds"), ex.message());
  }
}

void StandardServiceRoot::importFeeds() {
  QScopedPointer<FormStandardImportExport> form(new FormStandardImportExport(this, qApp->mainFormWidget()));

  form.data()->setMode(FeedsImportExportModel::Mode::Import);
  form.data()->exec();
}

void StandardServiceRoot::importFromQuiteRss() {
  try {
    QuiteRssImport(this, this).import();
  }
  catch (const ApplicationException& ex) {
    MsgBox::show({}, QMessageBox::Icon::Critical, tr("Error during file import"), ex.message());
  }
}

void StandardServiceRoot::importFromRssGuard4() {
  try {
    RssGuard4Import(this, this).import();
  }
  catch (const ApplicationException& ex) {
    MsgBox::show({}, QMessageBox::Icon::Critical, tr("Error during file import"), ex.message());
  }
}

void StandardServiceRoot::exportFeeds() {
  QScopedPointer<FormStandardImportExport> form(new FormStandardImportExport(this, qApp->mainFormWidget()));

  form.data()->setMode(FeedsImportExportModel::Mode::Export);
  form.data()->exec();
}

void StandardServiceRoot::fetchMetadataForSelection(QList<QPointer<RootItem> > selected_items) {
  if (!qApp->feedUpdateLock()->tryLock()) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot fetch feed metadata"),
                          tr("Feed metadata cannot be fetched because another critical operation is ongoing."),
                          QSystemTrayIcon::MessageIcon::Warning});
    return;
  }

  // Keep the account alive for per-host request spacing until all worker jobs have finished.
  const auto unlock = qScopeGuard([]() {
    qApp->feedUpdateLock()->unlock();
  });
  struct MetadataJob {
    FeedIconRequest m_request;
    std::variant<std::monostate, StandardFeed::Metadata, QString> m_result{};
  };

  QList<QPointer<StandardFeed> > targets;
  std::vector<MetadataJob> jobs;
  QSet<StandardFeed*> seen;

  for (const auto& item : std::as_const(selected_items)) {
    if (!belongsToAccount(item, this)) {
      continue;
    }

    const auto feeds = item->getSubTreeFeeds();

    for (auto* feed : feeds) {
      auto* standard_feed = qobject_cast<StandardFeed*>(feed);

      if (belongsToAccount(standard_feed, this) && !seen.contains(standard_feed)) {
        seen.insert(standard_feed);
        targets.append(QPointer<StandardFeed>(standard_feed));
        jobs.push_back({standard_feed->metadataRequest()});
      }
    }
  }

  if (jobs.empty()) {
    return;
  }

  QList<MetadataJob*> work;
  work.reserve(targets.size());

  for (auto& job : jobs) {
    work.append(&job);
  }

  // Each worker writes to its own job. doWork() waits for them before we apply any results.
  FormProgressWorker worker(qApp->mainFormWidget());
  bool cancelled = false;

  // Jobs which wait for their host give up at once, otherwise the dialog would wait for them.
  connect(&worker, &FormProgressWorker::cancelRequested, this, [this, &cancelled]() {
    if (!cancelled) {
      cancelled = true;
      interruptHostWaits();
    }
  });

  const auto resume_waits = qScopeGuard([this, &cancelled]() {
    if (cancelled) {
      resumeHostWaits();
    }
  });

  worker.doWork<MetadataJob*>(
    tr("Fetching metadata for %n feeds", nullptr, work.size()),
    true,
    work,
    [this](MetadataJob* job) {
    try {
      job->m_result = StandardFeed::fetchMetadata(job->m_request, *this);
    }
    catch (const ApplicationException& ex) {
      // A cancelled job has no result, it must not turn into an error of its feed.
      if (!hostWaitsInterrupted()) {
        job->m_result = ex.message();
      }
    }
  },
    [](int progress) {
    return tr("Fetched %n feeds...", nullptr, progress);
  });

  QList<RootItem*> changed;

  for (qsizetype index = 0; index < work.size(); ++index) {
    auto* feed = targets.at(index).data();
    const auto& job = *work.at(index);

    if (std::holds_alternative<std::monostate>(job.m_result) || !belongsToAccount(feed, this) ||
        feed->source() != job.m_request.m_source || feed->sourceType() != job.m_request.m_sourceType) {
      continue;
    }

    try {
      if (const auto* error = std::get_if<QString>(&job.m_result)) {
        throw ApplicationException(*error);
      }

      feed->applyMetadata(std::get<StandardFeed::Metadata>(job.m_result));
    }
    catch (const ApplicationException& ex) {
      feed->setStatus(Feed::Status::OtherError, ex.message());
      qCriticalNN << LOGSEC_DB << "Cannot save feed after metadata fetch:" << QUOTE_W_SPACE_DOT(ex.message());
    }
    changed.append(feed);
  }

  if (!changed.isEmpty()) {
    for (const auto& item : std::as_const(selected_items)) {
      if (belongsToAccount(item, this) && !changed.contains(item.data())) {
        changed.append(item.data());
      }
    }

    itemChanged(changed);
  }
}

QList<QAction*> StandardServiceRoot::serviceMenu() {
  if (m_serviceMenu.isEmpty()) {
    ServiceRoot::serviceMenu();

    auto* action_export_feeds = new QAction(qApp->icons()->fromTheme(QSL("document-export")), tr("Export feeds"), this);
    auto* action_import_feeds = new QAction(qApp->icons()->fromTheme(QSL("document-import")), tr("Import feeds"), this);
    ActionMetadata::set(*action_export_feeds,
                        {QSL("export-feeds"), {}, {QSL("OPML")}, ActionCategory::Feeds, ActionScope::Account});
    ActionMetadata::set(*action_import_feeds,
                        {QSL("import-feeds"), {}, {QSL("OPML")}, ActionCategory::Feeds, ActionScope::Account});
    auto* action_import_quiterss =
      new QAction(qApp->icons()->fromTheme(QSL("document-import")), tr("Import from QuiteRSS"), this);
    auto* action_import_rssguard4 =
      new QAction(qApp->icons()->fromTheme(QSL("document-import")), tr("Import from RSS Guard 4.x"), this);

    connect(action_export_feeds, &QAction::triggered, this, &StandardServiceRoot::exportFeeds);
    connect(action_import_feeds, &QAction::triggered, this, &StandardServiceRoot::importFeeds);
    connect(action_import_quiterss, &QAction::triggered, this, &StandardServiceRoot::importFromQuiteRss);
    connect(action_import_rssguard4, &QAction::triggered, this, &StandardServiceRoot::importFromRssGuard4);

    m_serviceMenu.append(action_export_feeds);
    m_serviceMenu.append(action_import_feeds);
    m_serviceMenu.append(action_import_quiterss);
    m_serviceMenu.append(action_import_rssguard4);
  }

  return m_serviceMenu;
}
