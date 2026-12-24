// For license of this file, see <project-root-folder>/LICENSE.md.

#include "core/feedsmodel.h"
#include "core/feedsproxymodel.h"
#include "core/messagesproxymodel.h"
#include "database/databasequeries.h"
#include "gui/dialogs/formmain.h"
#include "gui/feedmessageviewer.h"
#include "gui/feedsview.h"
#include "gui/messagesview.h"
#include "gui/tabwidget.h"
#include "gui/toolbars/feedstoolbar.h"
#include "gui/toolbars/messagestoolbar.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "services/abstract/accountcheckmodel.h"
#include "services/abstract/category.h"

#include <functional>
#include <memory>

#include <QActionGroup>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QMetaMethod>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

namespace {
  using Mode = FilteringProxyModel::FilterMatchMode;
  QString profilePath;

  class TestServiceRoot : public ServiceRoot {
    public:
      QString code() const override {
        return QSL("filter-match-mode-test");
      }

      QList<Message> obtainNewMessages(Feed*,
                                       const QHash<BagOfMessages, QStringList>&,
                                       const QHash<QString, QStringList>&) override {
        return {};
      }

      void editItems(const QList<RootItem*>& items) override {
        for (auto* item : items) {
          item->setTitle(item->title() + QSL(" renamed"));
        }
      }
  };

  QMetaMethod filterSignal(QObject* toolbar) {
    const auto* meta = toolbar->metaObject();

    for (int i = 0; i < meta->methodCount(); ++i) {
      const auto method = meta->method(i);

      if (method.methodType() == QMetaMethod::Signal &&
          (method.name() == "feedFilterChanged" || method.name() == "messageFilterChanged")) {
        return method;
      }
    }

    return {};
  }

  QToolButton* filterButton(QObject* toolbar) {
    for (auto* button : toolbar->findChildren<QToolButton*>()) {
      if (button->menu() != nullptr && button->menu()->findChild<QAction*>(QSL("filter_match_any")) != nullptr) {
        return button;
      }
    }

    return nullptr;
  }

  void prepareProfile(const QString& profile) {
    QDir().mkpath(profile + QDir::separator() + QSL(APP_CFG_PATH));
    QSettings settings(profile + QDir::separator() + QSL(APP_CFG_PATH) + QDir::separator() + QSL(APP_CFG_FILE),
                       QSettings::IniFormat);
    settings.setValue(GROUP(General) + QSL("/") + General::ShowSplashScreen, false);
    settings.setValue(GROUP(General) + QSL("/") + General::UpdateOnStartup, false);
    settings.setValue(GROUP(GUI) + QSL("/") + GUI::UseToastNotifications, false);
    settings.setValue(GROUP(Feeds) + QSL("/") + Feeds::FeedsUpdateOnStartup, false);
    settings.setValue(GROUP(Feeds) + QSL("/") + Feeds::AutoUpdateEnabled, false);
    settings.setValue(GROUP(Messages) + QSL("/") + Messages::ArticleMarkOnSelection,
                      int(MessagesView::ArticleMarkingPolicy::MarkOnlyManually));
    settings.sync();
  }
} // namespace

class TestFilterMatchMode : public QObject {
  Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void cleanup();
    void cleanupTestCase();
    void savedSearchOptionsRecover_data();
    void savedSearchOptionsRecover();
    void defaultAndInvalidModes();
    void feedsMatchAnyAndAll();
    void pinnedFeedOrdering();
    void feedTextSearchIntersectsWithBothModes();
    void feedTextSearchAppliesSensitivityOnce_data();
    void feedTextSearchAppliesSensitivityOnce();
    void clearingWildcardSearchRestoresMatchingFeeds();
    void feedTextSearchRestoresOnlyLatestExpansionState();
    void everywhereSearchOnlyBuildsTooltipsWhenNeeded();
    void foldersAndSelectedFeedRemainVisible();
    void editingFeedRefreshesEveryArticleFeedTitle();
    void articlesRefreshWhenOnlyModeChanges();
    void articlesFilterByContentKind();
    void articlesFilterByDayAndWeek();
    void textSearchIntersectsWithBothModes();
    void articleTextSearchMatchesEveryColumn_data();
    void articleTextSearchMatchesEveryColumn();
    void articleTextSearchAgreesWithPlainMatching();
    void selectedArticleRetainsItsException();
    void modeControlsAreSeparateFromCriteria_data();
    void modeControlsAreSeparateFromCriteria();
    void independentModesAndCriteriaSurviveRestart();
    void restoreWithoutCriteriaAppliesMode();
    void nextUnreadArticle_data();
    void nextUnreadArticle();

  private:
    FeedMessageViewer* viewer() const;
    bool visible(const RootItem* item) const;
    void trigger(QObject* toolbar, const QString& name);
    void selectArticles();
    void clearArticleSelection();
    QSet<QString> articleTitles() const;
    bool setArticleMarkingPolicy(MessagesView::ArticleMarkingPolicy policy);
    void verifyRestart(Mode feeds,
                       Mode articles,
                       const QStringList& feed_criteria = {},
                       const QStringList& article_criteria = {});

    std::unique_ptr<FormMain> m_window;
    TestServiceRoot* m_account = nullptr;
    Category* m_folder = nullptr;
    Feed* m_enabledUnread = nullptr;
    Feed* m_disabledUnread = nullptr;
    Feed* m_enabledRead = nullptr;
};

void TestFilterMatchMode::initTestCase() {
  qRegisterMetaType<Mode>();
  qRegisterMetaType<FeedsProxyModel::FeedListFilter>();
  qRegisterMetaType<MessagesProxyModel::MessageListFilter>();
  m_account = new TestServiceRoot();
  m_account->setTitle(QSL("Filter mode account"));
  m_folder = new Category(m_account);
  m_folder->setTitle(QSL("Parent folder"));
  m_account->appendChild(m_folder);
  auto make_feed = [this](const QString& title, RootItem* parent) {
    auto* feed = new Feed(parent);
    feed->setTitle(title);
    feed->setCustomId(title);
    parent->appendChild(feed);
    return feed;
  };
  m_enabledUnread = make_feed(QSL("Enabled unread"), m_folder);
  m_disabledUnread = make_feed(QSL("Disabled unread"), m_folder);
  m_disabledUnread->setIsSwitchedOff(true);
  m_enabledRead = make_feed(QSL("Enabled read"), m_account);
  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::createOverwriteAccount(db, m_account);
    DatabaseQueries::createOverwriteCategory(db, m_folder, m_account->accountId(), NO_PARENT_CATEGORY);

    for (Feed* feed : {m_enabledUnread, m_disabledUnread, m_enabledRead}) {
      DatabaseQueries::createOverwriteFeed(db,
                                           feed,
                                           m_account->accountId(),
                                           feed->parent() == m_account ? NO_PARENT_CATEGORY : m_folder->id());
    }
  });
  QList<Message> articles;
  using Kind = Message::ContentsKind;
  constexpr Kind kinds[] = {Kind::Original, Kind::Adjusted, Kind::FetchedText, Kind::FetchedRaw};

  for (int i = 0; i < 4; ++i) {
    Message article;
    article.m_title = QStringList{QSL("Both"), QSL("Unread"), QSL("Important"), QSL("Neither")}.at(i);
    article.m_customId = article.m_title;
    article.m_contents = QSL("Filter mode article");
    article.m_contentsKind = kinds[i];
    article.m_accountId = m_account->accountId();
    article.m_feedId = m_enabledUnread->id();
    article.m_isRead = i >= 2;
    article.m_isImportant = i == 0 || i == 2;
    article.m_created = QDateTime::currentDateTimeUtc().addSecs(-i);
    article.m_retrieved = article.m_created;
    articles.append(article);
  }

  DatabaseQueries::updateMessages(qApp->database(), qApp->settings(), articles, m_enabledUnread, false, true)
  .throwIfFailed();
  qApp->feedReader()->feedsModel()->rootItem()->appendChild(m_account);
  qApp->feedReader()->feedsModel()->reloadWholeLayout();
  qApp->settings()->setValue(QSL("feed_list_searcher"), QSL("search_mode"), 99);
  qApp->settings()->setValue(QSL("article_list_searcher"), QSL("criteria"), 99);
  m_window = std::make_unique<FormMain>();
  QCOMPARE(qApp->feedReader()->feedsProxyModel()->filterMatchMode(), Mode::Any);
  QCOMPARE(qApp->feedReader()->messagesProxyModel()->filterMatchMode(), Mode::Any);
}

void TestFilterMatchMode::init() {
  qApp->settings()->remove(GROUP(GUI), GUI::FeedsFilterMatchMode);
  qApp->settings()->remove(GROUP(GUI), GUI::MessagesFilterMatchMode);
  m_enabledUnread->setCountOfUnreadMessages(2);
  m_disabledUnread->setCountOfUnreadMessages(1);
  m_enabledRead->setCountOfUnreadMessages(0);

  for (BaseBar* bar :
       {static_cast<BaseBar*>(viewer()->feedsToolBar()), static_cast<BaseBar*>(viewer()->messagesToolBar())}) {
    auto* toolbar = dynamic_cast<QObject*>(bar);
    const bool feeds = toolbar == viewer()->feedsToolBar();
    trigger(toolbar, feeds ? QSL("feedlist_no_filtering") : QSL("articlelist_no_filtering"));
    trigger(toolbar, QSL("filter_match_any"));
    qApp->settings()->setValue(GROUP(GUI),
                               feeds ? GUI::FeedsToolbarActions : GUI::MessagesToolbarDefaultButtons,
                               feeds ? GUI::FeedsToolbarActionsDef : GUI::MessagesToolbarDefaultButtonsDef);
    bar->loadSavedActions();
    auto* search = toolbar->findChild<QLineEdit*>();
    search->clear();
    QTest::keyClick(search, Qt::Key_Return);
  }

  const auto account_index =
    qApp->feedReader()->feedsProxyModel()->mapFromSource(qApp->feedReader()->feedsModel()->indexForItem(m_account));
  viewer()->feedsView()->selectionModel()->setCurrentIndex(account_index, QItemSelectionModel::ClearAndSelect);
  viewer()->feedsView()->selectionModel()->clear();
  clearArticleSelection();
}

void TestFilterMatchMode::cleanup() {
  viewer()->feedsView()->selectionModel()->clear();
  clearArticleSelection();
}

void TestFilterMatchMode::cleanupTestCase() {
  m_window.reset();
}

void TestFilterMatchMode::pinnedFeedOrdering() {
  class InspectableAccountModel : public AccountCheckSortedModel {
    public:
      using AccountCheckSortedModel::AccountCheckSortedModel;
      using AccountCheckSortedModel::lessThan;
  };

  auto* reader = qApp->feedReader();
  QSortFilterProxyModel* feeds = reader->feedsProxyModel();
  const int previous_column = feeds->sortColumn();
  const auto previous_order = feeds->sortOrder();
  const auto restore = qScopeGuard([&]() {
    m_enabledUnread->setKeepOnTop(false);
    m_disabledUnread->setKeepOnTop(false);
    m_enabledUnread->setCountOfUnreadMessages(2);
    m_disabledUnread->setCountOfUnreadMessages(1);
    feeds->sort(previous_column, previous_order);
    feeds->invalidate();
  });

  m_enabledUnread->setCountOfUnreadMessages(1);
  m_disabledUnread->setCountOfUnreadMessages(2);
  m_disabledUnread->setKeepOnTop(true);
  const auto enabled = reader->feedsModel()->indexForItem(m_enabledUnread);
  const auto disabled = reader->feedsModel()->indexForItem(m_disabledUnread);

  for (const auto order : {Qt::SortOrder::AscendingOrder, Qt::SortOrder::DescendingOrder}) {
    m_enabledUnread->setKeepOnTop(false);
    feeds->sort(FDS_MODEL_COUNTS_INDEX, order);
    feeds->invalidate();
    QCOMPARE(feeds->mapFromSource(disabled).row(), 0);

    m_enabledUnread->setKeepOnTop(true);
    feeds->invalidate();
    QCOMPARE(feeds->mapFromSource(enabled).row(), order == Qt::SortOrder::AscendingOrder ? 0 : 1);
    QCOMPARE(feeds->mapFromSource(disabled).row(), order == Qt::SortOrder::AscendingOrder ? 1 : 0);
  }

  QObject owner;
  InspectableAccountModel checked(&owner);
  checked.setRootItem(m_account, false);
  const auto checked_enabled = checked.sourceModel()->indexForItem(m_enabledUnread);
  const auto checked_disabled = checked.sourceModel()->indexForItem(m_disabledUnread);
  QVERIFY(checked_enabled.isValid());
  QVERIFY(checked_disabled.isValid());
  QVERIFY(checked.lessThan(checked_disabled, checked_enabled));
  QVERIFY(!checked.lessThan(checked_enabled, checked_disabled));
  QVERIFY(!checked.lessThan(checked_enabled, checked_enabled));
}

FeedMessageViewer* TestFilterMatchMode::viewer() const {
  return m_window->tabWidget()->feedMessageViewer();
}

bool TestFilterMatchMode::visible(const RootItem* item) const {
  return qApp->feedReader()
         ->feedsProxyModel()
         ->mapFromSource(qApp->feedReader()->feedsModel()->indexForItem(item))
         .isValid();
}

void TestFilterMatchMode::trigger(QObject* toolbar, const QString& name) {
  auto* action = toolbar->findChild<QAction*>(name);
  QVERIFY2(action != nullptr, qPrintable(name));
  action->trigger();
}

void TestFilterMatchMode::clearArticleSelection() {
  viewer()->messagesView()->selectionModel()->clear();
}

void TestFilterMatchMode::selectArticles() {
  auto* proxy = qApp->feedReader()->feedsProxyModel();
  const auto index = proxy->mapFromSource(qApp->feedReader()->feedsModel()->indexForItem(m_enabledUnread));
  QVERIFY(index.isValid());
  viewer()->feedsView()->selectionModel()->setCurrentIndex(index,
                                                           QItemSelectionModel::ClearAndSelect |
                                                           QItemSelectionModel::Rows);
  QTRY_COMPARE(viewer()->messagesView()->model()->rowCount(), 4);
  clearArticleSelection();
}

QSet<QString> TestFilterMatchMode::articleTitles() const {
  QSet<QString> titles;
  auto* model = viewer()->messagesView()->model();

  for (int row = 0; row < model->rowCount(); ++row) {
    titles.insert(model->index(row, MSG_MDL_TITLE_INDEX).data(Qt::EditRole).toString());
  }

  return titles;
}

void TestFilterMatchMode::verifyRestart(Mode feeds,
                                        Mode articles,
                                        const QStringList& feed_criteria,
                                        const QStringList& article_criteria) {
  qApp->settings()->sync();
  QProcess process;
  process.start(QCoreApplication::applicationFilePath(),
                {QSL("--verify-filter-modes"),
                 profilePath,
                 QString::number(int(feeds)),
                 QString::number(int(articles)),
                 feed_criteria.join(QL1C(';')),
                 article_criteria.join(QL1C(';'))});
  QVERIFY(process.waitForStarted());
  QVERIFY(process.waitForFinished(60000));
  const QByteArray output = process.readAllStandardOutput() + process.readAllStandardError();
  QVERIFY2(process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0, output.constData());
}

void TestFilterMatchMode::savedSearchOptionsRecover_data() {
  QTest::addColumn<QString>("searcher");
  QTest::addColumn<QString>("invalid_option");

  QTest::newRow("mode") << QSL("feed_list_searcher") << QSL("search_mode");
  QTest::newRow("criterion") << QSL("article_list_searcher") << QSL("criteria");
}

void TestFilterMatchMode::savedSearchOptionsRecover() {
  QFETCH(QString, searcher);
  QFETCH(QString, invalid_option);

  auto* search = m_window->findChild<QLineEdit*>(searcher);
  QVERIFY(search != nullptr);
  QCOMPARE(qApp->settings()->value(searcher, invalid_option).toInt(), 99);

  search->setText(QSL("Enabled"));
  QTest::keyClick(search, Qt::Key_Return);

  QCOMPARE(qApp->settings()->value(searcher, QSL("search_mode")).toInt(),
           int(SearchLineEdit::SearchMode::FixedString));
  QCOMPARE(qApp->settings()->value(searcher, QSL("criteria")).toInt(), int(BaseToolBar::SearchFields::SearchAll));
  search->clear();
}

void TestFilterMatchMode::defaultAndInvalidModes() {
  for (QObject* toolbar :
       {static_cast<QObject*>(viewer()->feedsToolBar()), static_cast<QObject*>(viewer()->messagesToolBar())}) {
    QVERIFY(toolbar->findChild<QAction*>(QSL("filter_match_any"))->isChecked());
    QVERIFY(!toolbar->findChild<QAction*>(QSL("filter_match_all"))->isChecked());
  }

  QCOMPARE(qApp->feedReader()->feedsProxyModel()->filterMatchMode(), Mode::Any);
  QCOMPARE(qApp->feedReader()->messagesProxyModel()->filterMatchMode(), Mode::Any);
  qApp->settings()->setValue(GROUP(GUI), GUI::FeedsFilterMatchMode, 99);
  qApp->settings()->setValue(GROUP(GUI), GUI::MessagesFilterMatchMode, -1);
  verifyRestart(Mode::Any, Mode::Any);
}

void TestFilterMatchMode::feedsMatchAnyAndAll() {
  auto* toolbar = viewer()->feedsToolBar();
  trigger(toolbar, QSL("feedlist_switched_on"));
  QVERIFY(visible(m_enabledUnread));
  QVERIFY(visible(m_enabledRead));
  QVERIFY(!visible(m_disabledUnread));
  trigger(toolbar, QSL("feedlist_show_unread"));
  QVERIFY(visible(m_disabledUnread));
  trigger(toolbar, QSL("filter_match_all"));
  QVERIFY(visible(m_enabledUnread));
  QVERIFY(!visible(m_enabledRead));
  QVERIFY(!visible(m_disabledUnread));
  QVERIFY(visible(m_folder));
  trigger(toolbar, QSL("feedlist_switched_on"));
  QVERIFY(visible(m_disabledUnread));
  QVERIFY(!visible(m_enabledRead));
  trigger(toolbar, QSL("feedlist_no_filtering"));
  QVERIFY(visible(m_enabledUnread));
  QVERIFY(visible(m_enabledRead));
  QVERIFY(visible(m_disabledUnread));
  QCOMPARE(qApp->feedReader()->feedsProxyModel()->filterMatchMode(), Mode::All);
}

void TestFilterMatchMode::foldersAndSelectedFeedRemainVisible() {
  auto* toolbar = viewer()->feedsToolBar();
  const auto selected = qApp->feedReader()
    ->feedsProxyModel()
    ->mapFromSource(qApp->feedReader()->feedsModel()->indexForItem(m_disabledUnread));
  QVERIFY(selected.isValid());
  viewer()->feedsView()->selectionModel()->setCurrentIndex(selected,
                                                           QItemSelectionModel::ClearAndSelect |
                                                           QItemSelectionModel::Rows);
  QCOMPARE(viewer()->feedsView()->selectionModel()->selectedRows().size(), 1);
  trigger(toolbar, QSL("feedlist_show_feeds"));
  trigger(toolbar, QSL("feedlist_show_folders"));
  QVERIFY(visible(m_enabledUnread));
  trigger(toolbar, QSL("filter_match_all"));
  QVERIFY(!visible(m_enabledUnread));
  QVERIFY(!visible(m_enabledRead));
  QVERIFY(visible(m_disabledUnread));
  QVERIFY(visible(m_folder));
  QVERIFY(visible(m_account));
  viewer()->feedsView()->selectionModel()->clear();
  QTRY_VERIFY(!visible(m_disabledUnread));
  trigger(toolbar, QSL("filter_match_any"));
  QVERIFY(visible(m_enabledUnread));
}

void TestFilterMatchMode::feedTextSearchIntersectsWithBothModes() {
  auto* toolbar = viewer()->feedsToolBar();
  trigger(toolbar, QSL("feedlist_switched_on"));
  trigger(toolbar, QSL("feedlist_show_unread"));
  auto* search = toolbar->findChild<QLineEdit*>();
  QVERIFY(search != nullptr);
  search->setText(QSL("Enabled read"));
  QTest::keyClick(search, Qt::Key_Return);
  QTRY_VERIFY(visible(m_enabledRead));
  QTRY_VERIFY(!visible(m_enabledUnread));
  QVERIFY(!visible(m_disabledUnread));
  trigger(toolbar, QSL("filter_match_all"));
  QVERIFY(!visible(m_enabledRead));
  trigger(toolbar, QSL("feedlist_no_filtering"));
  QVERIFY(visible(m_enabledRead));
  QVERIFY(!visible(m_enabledUnread));
}

void TestFilterMatchMode::feedTextSearchAppliesSensitivityOnce_data() {
  QTest::addColumn<int>("search_mode");
  QTest::addColumn<QString>("phrase");
  QTest::newRow("fixed") << int(SearchLineEdit::SearchMode::FixedString) << QSL("enabled read");
  QTest::newRow("wildcard") << int(SearchLineEdit::SearchMode::Wildcard) << QSL("enabled rea?");
  QTest::newRow("regular-expression") << int(SearchLineEdit::SearchMode::RegularExpression) << QSL("^enabled rea[d]$");
}

void TestFilterMatchMode::feedTextSearchAppliesSensitivityOnce() {
  QFETCH(int, search_mode);
  QFETCH(QString, phrase);
  auto* feeds = viewer()->feedsView();
  const auto mode = SearchLineEdit::SearchMode(search_mode);
  const int criteria = int(BaseToolBar::SearchFields::SearchTitleOnly);

  feeds->searchItems(mode, Qt::CaseSensitive, criteria, phrase);
  QVERIFY(!visible(m_enabledRead));
  feeds->searchItems(mode, Qt::CaseInsensitive, criteria, phrase);
  QVERIFY(visible(m_enabledRead));
  QVERIFY(!visible(m_enabledUnread));

  QSignalSpy removed(feeds->model(), &QAbstractItemModel::rowsRemoved);
  QSignalSpy inserted(feeds->model(), &QAbstractItemModel::rowsInserted);
  QVERIFY(removed.isValid());
  QVERIFY(inserted.isValid());
  feeds->searchItems(mode, Qt::CaseInsensitive, criteria, phrase);
  QCOMPARE(removed.size(), 0);
  QCOMPARE(inserted.size(), 0);
  QVERIFY(visible(m_enabledRead));

  feeds->searchItems(mode, Qt::CaseInsensitive, criteria, {});
  QVERIFY(visible(m_enabledRead));
  QVERIFY(visible(m_enabledUnread));
}

void TestFilterMatchMode::clearingWildcardSearchRestoresMatchingFeeds() {
  trigger(viewer()->feedsToolBar(), QSL("feedlist_switched_on"));
  auto* feeds = viewer()->feedsView();
  const auto mode = SearchLineEdit::SearchMode::Wildcard;
  const auto sensitivity = Qt::CaseSensitivity::CaseInsensitive;
  const int criteria = int(BaseToolBar::SearchFields::SearchTitleOnly);

  feeds->searchItems(mode, sensitivity, criteria, QSL("Enabled rea?"));
  QVERIFY(visible(m_enabledRead));
  QVERIFY(!visible(m_enabledUnread));

  feeds->searchItems(mode, sensitivity, criteria, {});
  QVERIFY(visible(m_enabledRead));
  QVERIFY(visible(m_enabledUnread));
  QVERIFY(!visible(m_disabledUnread));
}

void TestFilterMatchMode::feedTextSearchRestoresOnlyLatestExpansionState() {
  // Use a fresh view so expansion work from earlier searches cannot affect the observation.
  FeedsView feeds;
  const auto proxy_index = [&feeds](const RootItem* item) {
    return feeds.model()->mapFromSource(feeds.sourceModel()->indexForItem(item));
  };
  const auto mode = SearchLineEdit::SearchMode::FixedString;
  const int criteria = int(BaseToolBar::SearchFields::SearchTitleOnly);
  const QString phrase = m_enabledUnread->title();

  feeds.searchItems(mode, Qt::CaseInsensitive, criteria, phrase);
  QVERIFY(!proxy_index(m_enabledRead).isValid());
  feeds.searchItems(mode, Qt::CaseInsensitive, criteria, {});
  QVERIFY(proxy_index(m_enabledRead).isValid());

  const QPersistentModelIndex account = proxy_index(m_account);
  const QPersistentModelIndex folder = proxy_index(m_folder);
  QVERIFY(account.isValid());
  QVERIFY(folder.isValid());
  const QString group = GROUP(CategoriesExpandStates);
  const QString account_key = m_account->hashCode();
  const QString folder_key = m_folder->hashCode();
  auto* settings = qApp->settings();
  const auto previous_account = settings->value(group, account_key, QVariant());
  const auto previous_folder = settings->value(group, folder_key, QVariant());
  const auto restore = qScopeGuard([&]() {
    for (const auto& entry : {qMakePair(account_key, previous_account), qMakePair(folder_key, previous_folder)}) {
      if (entry.second.isValid()) {
        settings->setValue(group, entry.first, entry.second);
      }
      else {
        settings->remove(group, entry.first);
      }
    }
  });
  feeds.setExpanded(account, false);
  feeds.setExpanded(folder, false);
  settings->setValue(group, account_key, true);
  settings->setValue(group, folder_key, false);

  int folder_expansions = 0;
  QObject observer;
  connect(&feeds, &QTreeView::expanded, &observer, [&](const QModelIndex& index) {
    if (index == folder) {
      ++folder_expansions;
    }
  });

  // Both delayed callbacks in the old implementation can expire in either order.
  bool settled = false;
  QTimer::singleShot(400, &observer, [&]() {
    settled = true;
  });
  QTRY_VERIFY(settled);
  QVERIFY(feeds.isExpanded(account));
  QCOMPARE(folder_expansions, 0);
  QVERIFY(!feeds.isExpanded(folder));

  feeds.searchItems(mode, Qt::CaseInsensitive, criteria, phrase);
  QTRY_VERIFY(feeds.isExpanded(folder));
  QCOMPARE(settings->value(group, folder_key).toBool(), false);
  feeds.searchItems(mode, Qt::CaseInsensitive, criteria, {});
  QTRY_VERIFY(!feeds.isExpanded(folder));
}

void TestFilterMatchMode::everywhereSearchOnlyBuildsTooltipsWhenNeeded() {
  class CountingFeed : public Feed {
    public:
      using Feed::Feed;

      QString additionalTooltip() const override {
        ++m_tooltipReads;
        return QSL("tooltip-only phrase");
      }

      mutable int m_tooltipReads = 0;
  };

  FeedReader reader(qApp);
  const auto stop_reader = qScopeGuard([&reader]() {
    reader.quit();
  });
  auto* account = new TestServiceRoot();
  auto* feed = new CountingFeed(account);
  feed->setTitle(QSL("Matching feed title"));
  account->appendChild(feed);
  auto* model = reader.feedsModel();
  QVERIFY(model->addServiceAccount(account, true));

  QSortFilterProxyModel* proxy = reader.feedsProxyModel();
  const auto feed_index = model->indexForItem(feed);
  QVERIFY(feed_index.isValid());
  proxy->setFilterKeyColumn(-1);
  QVERIFY(proxy->mapFromSource(feed_index).isValid());
  QCOMPARE(feed->m_tooltipReads, 0);

  proxy->setFilterRegularExpression(QRegularExpression(QSL("Matching feed title")));
  QVERIFY(proxy->mapFromSource(feed_index).isValid());
  QCOMPARE(feed->m_tooltipReads, 0);

  proxy->setFilterRegularExpression(QRegularExpression(QSL("tooltip-only phrase")));
  QVERIFY(proxy->mapFromSource(feed_index).isValid());
  QVERIFY(feed->m_tooltipReads > 0);
}

void TestFilterMatchMode::editingFeedRefreshesEveryArticleFeedTitle() {
  selectArticles();
  auto* view = viewer()->messagesView();
  auto* model = view->sourceModel();
  const QString original_title = m_enabledUnread->title();
  const QString renamed_title = original_title + QSL(" renamed");
  const auto restore = qScopeGuard([&]() {
    m_enabledUnread->setTitle(original_title);
  });
  const auto middle_title = model->index(1, MSG_MDL_FEED_TITLE_INDEX);
  QCOMPARE(middle_title.data().toString(), original_title);
  view->selectionModel()->setCurrentIndex(view->model()->index(1, MSG_MDL_TITLE_INDEX),
                                          QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);

  auto* edit = m_window->findChild<QAction*>(QSL("m_actionEditFeedOfSelectedArticle"));
  QVERIFY(edit != nullptr && edit->isEnabled());
  QSignalSpy changed(model, &QAbstractItemModel::dataChanged);
  edit->trigger();

  QCOMPARE(middle_title.data().toString(), renamed_title);
  const auto first_title = model->index(0, MSG_MDL_FEED_TITLE_INDEX);
  const auto last_title = model->index(model->rowCount() - 1, MSG_MDL_FEED_TITLE_INDEX);
  bool notified_full_column = false;

  for (const auto& range : std::as_const(changed)) {
    notified_full_column |= range.at(0).value<QModelIndex>() == first_title &&
      range.at(1).value<QModelIndex>() == last_title;
  }

  QVERIFY(notified_full_column);
}

void TestFilterMatchMode::articlesRefreshWhenOnlyModeChanges() {
  selectArticles();
  auto* toolbar = viewer()->messagesToolBar();
  trigger(toolbar, QSL("articlelist_show_unread"));
  clearArticleSelection();
  trigger(toolbar, QSL("articlelist_show_important"));
  QCOMPARE(articleTitles(), (QSet<QString>{QSL("Both"), QSL("Unread"), QSL("Important")}));
  clearArticleSelection();
  trigger(toolbar, QSL("filter_match_all"));
  QCOMPARE(articleTitles(), (QSet<QString>{QSL("Both")}));
  clearArticleSelection();
  trigger(toolbar, QSL("articlelist_show_important"));
  QCOMPARE(articleTitles(), (QSet<QString>{QSL("Both"), QSL("Unread")}));
  clearArticleSelection();
  trigger(toolbar, QSL("articlelist_show_read"));
  QVERIFY(articleTitles().isEmpty());
  trigger(toolbar, QSL("filter_match_any"));
  QCOMPARE(articleTitles().size(), 4);
}

void TestFilterMatchMode::articlesFilterByContentKind() {
  selectArticles();
  auto* toolbar = viewer()->messagesToolBar();

  trigger(toolbar, QSL("articlelist_contents_original"));
  QCOMPARE(articleTitles(), (QSet<QString>{QSL("Both")}));
  clearArticleSelection();
  trigger(toolbar, QSL("articlelist_contents_adjusted"));
  QCOMPARE(articleTitles(), (QSet<QString>{QSL("Both"), QSL("Unread")}));
  clearArticleSelection();
  trigger(toolbar, QSL("filter_match_all"));
  QVERIFY(articleTitles().isEmpty());

  trigger(toolbar, QSL("articlelist_no_filtering"));
  clearArticleSelection();
  trigger(toolbar, QSL("articlelist_contents_fetched"));
  QCOMPARE(articleTitles(), (QSet<QString>{QSL("Important"), QSL("Neither")}));
  clearArticleSelection();
  trigger(toolbar, QSL("articlelist_show_important"));
  QCOMPARE(articleTitles(), (QSet<QString>{QSL("Important")}));
  clearArticleSelection();
  static_cast<BaseBar*>(toolbar)->loadSavedActions();
  QCOMPARE(articleTitles(), (QSet<QString>{QSL("Important")}));
}

void TestFilterMatchMode::articlesFilterByDayAndWeek() {
  const QDateTime now = QDateTime::currentDateTime();
  const QDate today = now.date();
  const QDate monday = today.addDays(1 - today.dayOfWeek());

  if (now.secsTo(today.endOfDay()) < 120 || today.startOfDay().secsTo(now) < 120) {
    QSKIP("Too close to midnight, the day could change during the test.");
  }

  // Articles sit right at the limits of days and weeks and one millisecond out of them.
  const QList<QPair<QString, QDateTime> > dated = {
    {QSL("Day a minute ago"), now.addSecs(-60)},
    {QSL("Day in a minute"), now.addSecs(60)},
    {QSL("Day today first"), today.startOfDay()},
    {QSL("Day today last"), today.endOfDay()},
    {QSL("Day tomorrow first"), today.endOfDay().addMSecs(1)},
    {QSL("Day yesterday last"), today.startOfDay().addMSecs(-1)},
    {QSL("Day yesterday first"), today.addDays(-1).startOfDay()},
    {QSL("Day before yesterday last"), today.addDays(-1).startOfDay().addMSecs(-1)},
    {QSL("Day 24 hours inside"), now.addSecs(-24 * 60 * 60 + 60)},
    {QSL("Day 24 hours outside"), now.addSecs(-24 * 60 * 60 - 60)},
    {QSL("Day 48 hours inside"), now.addSecs(-48 * 60 * 60 + 60)},
    {QSL("Day 48 hours outside"), now.addSecs(-48 * 60 * 60 - 60)},
    {QSL("Day this week first"), monday.startOfDay()},
    {QSL("Day this week last"), monday.addDays(7).startOfDay().addMSecs(-1)},
    {QSL("Day next week first"), monday.addDays(7).startOfDay()},
    {QSL("Day last week last"), monday.startOfDay().addMSecs(-1)},
    {QSL("Day last week first"), monday.addDays(-7).startOfDay()},
    {QSL("Day before last week"), monday.addDays(-7).startOfDay().addMSecs(-1)},
    {QSL("Day a year ago"), now.addYears(-1)},
    {QSL("Day same week a year ago"), monday.addDays(-364).startOfDay().addSecs(12 * 60 * 60)},
    {QSL("Day at epoch"), QDateTime::fromMSecsSinceEpoch(0)}};
  QList<Message> articles;

  for (const auto& entry : dated) {
    Message article;

    article.m_title = entry.first;
    article.m_customId = entry.first;
    article.m_contents = QSL("Day filter article");
    article.m_accountId = m_account->accountId();
    article.m_feedId = m_enabledRead->id();
    article.m_isRead = true;
    article.m_created = entry.second.toUTC();
    article.m_retrieved = article.m_created;
    articles.append(article);
  }

  DatabaseQueries::updateMessages(qApp->database(), qApp->settings(), articles, m_enabledRead, false, true)
  .throwIfFailed();

  const auto remove_articles = qScopeGuard([this]() {
    qApp->database()->worker()->write([this](const QSqlDatabase& db) {
      QSqlQuery query(db);

      query.prepare(QSL("DELETE FROM Messages WHERE feed = :feed;"));
      query.bindValue(QSL(":feed"), m_enabledRead->id());
      query.exec();
    });
  });

  auto* toolbar = viewer()->messagesToolBar();
  auto* model = viewer()->messagesView()->model();
  const auto feed_index =
    qApp->feedReader()->feedsProxyModel()->mapFromSource(qApp->feedReader()->feedsModel()->indexForItem(m_enabledRead));

  QVERIFY(feed_index.isValid());
  viewer()->feedsView()->selectionModel()->setCurrentIndex(feed_index,
                                                           QItemSelectionModel::ClearAndSelect |
                                                           QItemSelectionModel::Rows);
  QTRY_COMPARE(model->rowCount(), dated.size());
  clearArticleSelection();

  // What each filter has to show is worked out from the dates the list really holds, with dates and not timestamps.
  QHash<QString, QDateTime> created;

  for (int row = 0; row < model->rowCount(); ++row) {
    created.insert(model->index(row, MSG_MDL_TITLE_INDEX).data(Qt::EditRole).toString(),
                   model->index(row, MSG_MDL_DCREATED_INDEX).data(Qt::EditRole).toDateTime());
  }

  for (const auto& entry : dated) {
    QCOMPARE(created.value(entry.first).toMSecsSinceEpoch(), entry.second.toMSecsSinceEpoch());
  }

  const auto same_week = [](const QDate& first, const QDate& second) {
    int first_year = 0;
    int second_year = -1;

    return first.weekNumber(&first_year) == second.weekNumber(&second_year) && first_year == second_year;
  };
  const auto expected = [&](const std::function<bool(const QDateTime&)>& accepts) {
    QSet<QString> titles;

    for (auto it = created.cbegin(); it != created.cend(); ++it) {
      if (accepts(it.value())) {
        titles.insert(it.key());
      }
    }

    return titles;
  };
  const auto shown_by = [&](const QString& filter) {
    trigger(toolbar, QSL("articlelist_no_filtering"));
    trigger(toolbar, filter);

    return articleTitles();
  };

  const QSet<QString> today_titles = expected([&](const QDateTime& dt) {
    return today.startOfDay() <= dt && dt <= today.endOfDay();
  });

  QCOMPARE(today_titles,
           (QSet<QString>{QSL("Day a minute ago"), QSL("Day in a minute"), QSL("Day today first"),
                          QSL("Day today last")}));
  QCOMPARE(shown_by(QSL("articlelist_show_today")), today_titles);

  const QSet<QString> yesterday_titles = expected([&](const QDateTime& dt) {
    return today.addDays(-1).startOfDay() <= dt && dt <= today.addDays(-1).endOfDay();
  });

  QVERIFY(yesterday_titles.contains(QSL("Day yesterday first")));
  QVERIFY(yesterday_titles.contains(QSL("Day yesterday last")));
  QVERIFY(!yesterday_titles.contains(QSL("Day before yesterday last")));
  QVERIFY(!yesterday_titles.contains(QSL("Day today first")));
  QCOMPARE(shown_by(QSL("articlelist_show_yesterday")), yesterday_titles);

  // These two go by the current time, which moves on during the test, the articles are a minute from the limits.
  for (int hours : {24, 48}) {
    const QDateTime current = QDateTime::currentDateTime();
    const QSet<QString> hour_titles = expected([&](const QDateTime& dt) {
      return current.addSecs(-hours * 60 * 60) <= dt && dt <= current;
    });

    QVERIFY(hour_titles.contains(QSL("Day a minute ago")));
    QVERIFY(hour_titles.contains(QSL("Day 24 hours inside")));
    QVERIFY(!hour_titles.contains(QSL("Day in a minute")));
    QVERIFY(!hour_titles.contains(QSL("Day 48 hours outside")));
    QCOMPARE(hour_titles.contains(QSL("Day 24 hours outside")), hours == 48);
    QCOMPARE(hour_titles.contains(QSL("Day 48 hours inside")), hours == 48);
    QCOMPARE(shown_by(QSL("articlelist_show_last%1hours").arg(hours)), hour_titles);
  }

  const QSet<QString> this_week_titles = expected([&](const QDateTime& dt) {
    return same_week(today, dt.toLocalTime().date());
  });

  QVERIFY(this_week_titles.contains(QSL("Day this week first")));
  QVERIFY(this_week_titles.contains(QSL("Day this week last")));
  QVERIFY(this_week_titles.contains(QSL("Day in a minute")));
  QVERIFY(!this_week_titles.contains(QSL("Day next week first")));
  QVERIFY(!this_week_titles.contains(QSL("Day last week last")));
  QVERIFY(!this_week_titles.contains(QSL("Day same week a year ago")));
  QCOMPARE(shown_by(QSL("articlelist_show_this_week")), this_week_titles);

  const QSet<QString> last_week_titles = expected([&](const QDateTime& dt) {
    return same_week(today.addDays(-7), dt.toLocalTime().date());
  });

  QVERIFY(last_week_titles.contains(QSL("Day last week first")));
  QVERIFY(last_week_titles.contains(QSL("Day last week last")));
  QVERIFY(!last_week_titles.contains(QSL("Day before last week")));
  QVERIFY(!last_week_titles.contains(QSL("Day this week first")));
  QCOMPARE(shown_by(QSL("articlelist_show_last_week")), last_week_titles);

  // Filters of days still combine with the other filters.
  trigger(toolbar, QSL("articlelist_no_filtering"));
  trigger(toolbar, QSL("articlelist_show_today"));
  trigger(toolbar, QSL("articlelist_show_yesterday"));
  QCOMPARE(articleTitles(), today_titles + yesterday_titles);
  trigger(toolbar, QSL("filter_match_all"));
  QVERIFY(articleTitles().isEmpty());
  trigger(toolbar, QSL("articlelist_show_yesterday"));
  trigger(toolbar, QSL("articlelist_show_this_week"));
  QCOMPARE(articleTitles(), today_titles);

  trigger(toolbar, QSL("articlelist_no_filtering"));
  trigger(toolbar, QSL("filter_match_any"));
  QCOMPARE(articleTitles().size(), dated.size());
}

void TestFilterMatchMode::textSearchIntersectsWithBothModes() {
  selectArticles();
  auto* toolbar = viewer()->messagesToolBar();
  trigger(toolbar, QSL("articlelist_show_unread"));
  clearArticleSelection();
  trigger(toolbar, QSL("articlelist_show_important"));
  clearArticleSelection();
  auto* search = static_cast<QLineEdit*>(toolbar->findChild<QLineEdit*>());
  QVERIFY(search != nullptr);
  search->setText(QSL("Important"));
  QTest::keyClick(search, Qt::Key_Return);
  QTRY_COMPARE(articleTitles(), (QSet<QString>{QSL("Important")}));
  clearArticleSelection();
  trigger(toolbar, QSL("filter_match_all"));
  QVERIFY(articleTitles().isEmpty());
  trigger(toolbar, QSL("articlelist_no_filtering"));
  QCOMPARE(articleTitles(), (QSet<QString>{QSL("Important")}));
}

void TestFilterMatchMode::articleTextSearchMatchesEveryColumn_data() {
  using SearchMode = SearchLineEdit::SearchMode;
  using Fields = BaseToolBar::SearchFields;
  const QSet<QString> all{QSL("Both"), QSL("Unread"), QSL("Important"), QSL("Neither")};

  QTest::addColumn<int>("search_mode");
  QTest::addColumn<bool>("case_sensitive");
  QTest::addColumn<int>("criteria");
  QTest::addColumn<QString>("phrase");
  QTest::addColumn<QSet<QString> >("expected");

  QTest::newRow("title") << int(SearchMode::FixedString) << false << int(Fields::SearchAll) << QSL("important")
                         << QSet<QString>{QSL("Important")};
  QTest::newRow("title, case sensitive") << int(SearchMode::FixedString) << true << int(Fields::SearchAll)
                                         << QSL("important") << QSet<QString>{};
  QTest::newRow("contents") << int(SearchMode::FixedString) << false << int(Fields::SearchAll) << QSL("MODE article")
                            << all;
  QTest::newRow("contents, titles only") << int(SearchMode::FixedString) << false << int(Fields::SearchTitleOnly)
                                         << QSL("MODE article") << QSet<QString>{};
  QTest::newRow("titles only") << int(SearchMode::FixedString) << false << int(Fields::SearchTitleOnly) << QSL("e")
                               << QSet<QString>{QSL("Unread"), QSL("Neither")};
  QTest::newRow("feed title") << int(SearchMode::FixedString) << true << int(Fields::SearchAll) << QSL("Enabled unread")
                              << all;

  // Columns which are not texts are matched by their text form too.
  QTest::newRow("flag") << int(SearchMode::FixedString) << true << int(Fields::SearchAll) << QSL("true")
                        << QSet<QString>{QSL("Both"), QSL("Important"), QSL("Neither")};
  QTest::newRow("date") << int(SearchMode::RegularExpression) << true << int(Fields::SearchAll)
                        << QSL("^\\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2}") << all;

  QTest::newRow("wildcard") << int(SearchMode::Wildcard) << false << int(Fields::SearchAll) << QSL("nei*r")
                            << QSet<QString>{QSL("Neither")};
  QTest::newRow("regular expression, titles only") << int(SearchMode::RegularExpression) << true
                                                   << int(Fields::SearchTitleOnly) << QSL("^(Both|Neither)$")
                                                   << QSet<QString>{QSL("Both"), QSL("Neither")};
  QTest::newRow("invalid regular expression") << int(SearchMode::RegularExpression) << false << int(Fields::SearchAll)
                                              << QSL("(") << QSet<QString>{};
  QTest::newRow("no match") << int(SearchMode::FixedString) << false << int(Fields::SearchAll) << QSL("zzz-nothing")
                            << QSet<QString>{};
  QTest::newRow("empty phrase") << int(SearchMode::FixedString) << false << int(Fields::SearchAll) << QString() << all;
}

void TestFilterMatchMode::articleTextSearchMatchesEveryColumn() {
  QFETCH(int, search_mode);
  QFETCH(bool, case_sensitive);
  QFETCH(int, criteria);
  QFETCH(QString, phrase);
  QFETCH(QSet<QString>, expected);

  selectArticles();

  const auto search = [this](SearchLineEdit::SearchMode mode, Qt::CaseSensitivity sensitivity, int fields,
                             const QString& text) {
    return QMetaObject::invokeMethod(viewer()->messagesView(),
                                     "searchMessages",
                                     Qt::ConnectionType::DirectConnection,
                                     Q_ARG(SearchLineEdit::SearchMode, mode),
                                     Q_ARG(Qt::CaseSensitivity, sensitivity),
                                     Q_ARG(int, fields),
                                     Q_ARG(QString, text));
  };

  QVERIFY(search(SearchLineEdit::SearchMode(search_mode),
                 case_sensitive ? Qt::CaseSensitivity::CaseSensitive : Qt::CaseSensitivity::CaseInsensitive,
                 criteria,
                 phrase));
  QCOMPARE(articleTitles(), expected);

  // The same search gives the same articles when it is repeated.
  QVERIFY(search(SearchLineEdit::SearchMode(search_mode),
                 case_sensitive ? Qt::CaseSensitivity::CaseSensitive : Qt::CaseSensitivity::CaseInsensitive,
                 criteria,
                 phrase));
  QCOMPARE(articleTitles(), expected);

  // List filters still narrow the found articles down.
  trigger(viewer()->messagesToolBar(), QSL("articlelist_show_unread"));

  QSet<QString> expected_unread = expected;

  expected_unread.intersect({QSL("Both"), QSL("Unread")});
  QCOMPARE(articleTitles(), expected_unread);

  QVERIFY(search(SearchLineEdit::SearchMode::FixedString,
                 Qt::CaseSensitivity::CaseInsensitive,
                 int(BaseToolBar::SearchFields::SearchAll),
                 {}));
}

void TestFilterMatchMode::articleTextSearchAgreesWithPlainMatching() {
#if QT_VERSION_MAJOR == 5
  // The article list of Qt 5 builds searches with the stock code of Qt, which treats wildcards
  // and case in its own way. The faster search checked here is only compiled with Qt 6.
  QSKIP("The article list search of Qt 5 builds is not covered by this test.");
#else
  selectArticles();

  auto* model = viewer()->messagesView()->model();
  const int column_count = model->columnCount();

  // Text of every column of every article, as the search sees it.
  QHash<QString, QStringList> texts;
  QSet<QChar> characters;

  for (int row = 0; row < model->rowCount(); ++row) {
    QStringList article_texts;

    for (int column = 0; column < column_count; ++column) {
      article_texts.append(model->index(row, column).data(Qt::EditRole).toString());

      for (const QChar character : article_texts.constLast()) {
        characters.insert(character);
      }
    }

    texts.insert(model->index(row, MSG_MDL_TITLE_INDEX).data(Qt::EditRole).toString(), article_texts);
  }

  QCOMPARE(texts.size(), 4);
  QVERIFY(characters.contains(QL1C('T')));
  QVERIFY(characters.contains(QL1C('+')));
  QVERIFY(characters.contains(QL1C(':')));
  QVERIFY(characters.contains(QL1C('f')));

  using SearchMode = SearchLineEdit::SearchMode;

  struct Search {
    SearchMode m_mode;
    QString m_phrase;
  };

  QList<Search> searches;

  // Every character which some column holds, in both cases, and characters which no column holds.
  for (const QChar character : std::as_const(characters)) {
    searches.append({SearchMode::FixedString, QString(character)});
    searches.append({SearchMode::FixedString, QString(character.toUpper())});
    searches.append({SearchMode::FixedString, QString(character.toLower())});
  }

  for (const QString& phrase :
       {QSL("true"), QSL("false"), QSL("TRUE"), QSL("fals"), QSL("rue"),
        QSL("rust"), QSL("tea"), QSL("z"), QSL("T1"), QSL("-"),
        QSL(":"), QSL("."), QSL(".000Z"), QSL("+"), QSL("e"),
        QSL("20"), QSL("0"), QSL("1"), QSL("d"), QSL("x"),
        QSL("q"), QSL("zzz"), QSL("Filter"), QSL("mode article"), QSL(" "),
        QSL("_"), QSL("\\"), QSL("a.c"), QSL("(tr"), QSL("[0"),
        QSL("fal\u017Fe"), QSL("\u017F"), QSL("\u212A"), QSL("\u0130"), QSL("\u0131"),
        QSL("\u00E9"), QSL("\u017E"), QSL("\u0434"), QSL("tru\u00E9"), QSL("\u4E2D"),
        QString::fromUcs4(U"\U0001F600"), QSL("0\u0434")}) {
    searches.append({SearchMode::FixedString, phrase});
    searches.append({SearchMode::Wildcard, phrase});
  }

  for (const QString& phrase :
       {QSL("true"), QSL("d|1"), QSL("d|q"), QSL("\\d\\d:"), QSL("\\w"), QSL("x*"),
        QSL("^$"), QSL("fal.e"), QSL("[ft]"), QSL("\\."), QSL("\\-"), QSL("d"),
        QSL("\\d"), QSL("d\\."), QSL("tru\\e"), QSL("T\\d"), QSL("(?i)TRUE"), QSL("^false$"),
        QSL("\\x74rue"), QSL("\\Qd\\E|1"), QSL("\u0434|e"), QSL("\\"), QSL("d\\"), QSL("(")}) {
    searches.append({SearchMode::RegularExpression, phrase});
  }

  for (const QString& phrase : {QSL("tru?"), QSL("d*"), QSL("*"), QSL("fal?e"), QSL("[0-9]"), QSL("q?")}) {
    searches.append({SearchMode::Wildcard, phrase});
  }

  int searches_with_some_articles = 0;
  int searches_with_no_article = 0;

  for (const Search& searched : std::as_const(searches)) {
    for (const auto sensitivity : {Qt::CaseSensitivity::CaseSensitive, Qt::CaseSensitivity::CaseInsensitive}) {
      // The same expression as the list makes, used on every text with no shortcuts.
      QString pattern = searched.m_phrase;

      if (searched.m_mode == SearchMode::FixedString) {
        pattern = QRegularExpression::escape(pattern);
      }
      else if (searched.m_mode == SearchMode::Wildcard) {
        pattern = QRegularExpression::wildcardToRegularExpression(pattern,
                                                                  QRegularExpression::UnanchoredWildcardConversion);
      }

      const QRegularExpression expression(pattern,
                                          sensitivity == Qt::CaseSensitivity::CaseInsensitive
                                            ? QRegularExpression::PatternOption::CaseInsensitiveOption
                                            : QRegularExpression::PatternOption::NoPatternOption);
      QSet<QString> expected;

      for (auto it = texts.cbegin(); it != texts.cend(); ++it) {
        for (const QString& text : it.value()) {
          if (pattern.isEmpty() || (expression.isValid() && text.contains(expression))) {
            expected.insert(it.key());
            break;
          }
        }
      }

      QVERIFY(QMetaObject::invokeMethod(viewer()->messagesView(),
                                        "searchMessages",
                                        Qt::ConnectionType::DirectConnection,
                                        Q_ARG(SearchLineEdit::SearchMode, searched.m_mode),
                                        Q_ARG(Qt::CaseSensitivity, sensitivity),
                                        Q_ARG(int, int(BaseToolBar::SearchFields::SearchAll)),
                                        Q_ARG(QString, searched.m_phrase)));

      const QSet<QString> shown = articleTitles();

      if (shown != expected) {
        qWarning() << "Search mode" << int(searched.m_mode) << "case sensitive"
                   << (sensitivity == Qt::CaseSensitivity::CaseSensitive) << "phrase" << searched.m_phrase << "pattern"
                   << pattern;
      }

      QCOMPARE(shown, expected);
      searches_with_some_articles += expected.isEmpty() ? 0 : 1;
      searches_with_no_article += expected.isEmpty() ? 1 : 0;
    }
  }

  // Both outcomes are well covered.
  QVERIFY(searches_with_some_articles > 50);
  QVERIFY(searches_with_no_article > 50);

  QVERIFY(QMetaObject::invokeMethod(viewer()->messagesView(),
                                    "searchMessages",
                                    Qt::ConnectionType::DirectConnection,
                                    Q_ARG(SearchLineEdit::SearchMode, SearchMode::FixedString),
                                    Q_ARG(Qt::CaseSensitivity, Qt::CaseSensitivity::CaseInsensitive),
                                    Q_ARG(int, int(BaseToolBar::SearchFields::SearchAll)),
                                    Q_ARG(QString, QString())));
#endif
}

void TestFilterMatchMode::selectedArticleRetainsItsException() {
  selectArticles();
  auto* view = viewer()->messagesView();

  for (int row = 0; row < view->model()->rowCount(); ++row) {
    const auto index = view->model()->index(row, MSG_MDL_TITLE_INDEX);

    if (index.data(Qt::EditRole).toString() == QSL("Neither")) {
      view->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
      break;
    }
  }

  auto* toolbar = viewer()->messagesToolBar();
  trigger(toolbar, QSL("articlelist_show_unread"));
  trigger(toolbar, QSL("articlelist_show_important"));
  trigger(toolbar, QSL("filter_match_all"));
  QCOMPARE(articleTitles(), (QSet<QString>{QSL("Both"), QSL("Neither")}));
}

void TestFilterMatchMode::modeControlsAreSeparateFromCriteria_data() {
  QTest::addColumn<bool>("feeds");
  QTest::newRow("feeds") << true;
  QTest::newRow("articles") << false;
}

void TestFilterMatchMode::modeControlsAreSeparateFromCriteria() {
  QFETCH(bool, feeds);
  QObject* toolbar =
    feeds ? static_cast<QObject*>(viewer()->feedsToolBar()) : static_cast<QObject*>(viewer()->messagesToolBar());
  BaseBar* bar =
    feeds ? static_cast<BaseBar*>(viewer()->feedsToolBar()) : static_cast<BaseBar*>(viewer()->messagesToolBar());
  const auto key = feeds ? GUI::FeedsToolbarActions : GUI::MessagesToolbarDefaultButtons;
  const auto first = feeds ? QSL("feedlist_switched_on") : QSL("articlelist_show_unread");
  const auto second = feeds ? QSL("feedlist_show_unread") : QSL("articlelist_show_important");
  trigger(toolbar, first);
  trigger(toolbar, second);
  QSignalSpy changes(toolbar, filterSignal(toolbar));
  QVERIFY(changes.isValid());
  auto* button = filterButton(toolbar);
  QVERIFY(button != nullptr);
  const auto icon = button->icon().pixmap(32, 32).toImage();
  const auto saved = qApp->settings()->value(GROUP(GUI), key).toString();
  trigger(toolbar, QSL("filter_match_all"));
  QCOMPARE(changes.count(), 1);
  QCOMPARE(changes.first().at(1).value<Mode>(), Mode::All);
  QCOMPARE(qApp->settings()->value(GROUP(GUI), key).toString(), saved);
  QCOMPARE(button->icon().pixmap(32, 32).toImage(), icon);
  QVERIFY(button->toolTip().startsWith(toolbar->findChild<QAction*>(QSL("filter_match_all"))->text()));

  for (auto* action : bar->availableActions()) {
    QVERIFY(!action->objectName().startsWith(QSL("filter_match_")));
  }

  trigger(toolbar, feeds ? QSL("feedlist_no_filtering") : QSL("articlelist_no_filtering"));
  QVERIFY(toolbar->findChild<QAction*>(QSL("filter_match_all"))->isChecked());
  QVERIFY(!toolbar->findChild<QAction*>(first)->isChecked());
  QVERIFY(!toolbar->findChild<QAction*>(second)->isChecked());
  QVERIFY(qApp->settings()->value(GROUP(GUI), key).toString().contains(QSL("filter[]")));
  QVERIFY(!qApp->settings()->value(GROUP(GUI), key).toString().contains(QSL("filter_match_")));
}

void TestFilterMatchMode::independentModesAndCriteriaSurviveRestart() {
  trigger(viewer()->feedsToolBar(), QSL("feedlist_switched_on"));
  trigger(viewer()->feedsToolBar(), QSL("feedlist_show_unread"));
  trigger(viewer()->feedsToolBar(), QSL("filter_match_all"));
  trigger(viewer()->messagesToolBar(), QSL("articlelist_show_unread"));
  const auto saved_feeds = qApp->settings()->value(GROUP(GUI), GUI::FeedsToolbarActions).toString();
  verifyRestart(Mode::All,
                Mode::Any,
                {QSL("feedlist_switched_on"), QSL("feedlist_show_unread")},
                {QSL("articlelist_show_unread")});
  QCOMPARE(qApp->feedReader()->feedsProxyModel()->filterMatchMode(), Mode::All);
  QCOMPARE(qApp->feedReader()->messagesProxyModel()->filterMatchMode(), Mode::Any);
  QVERIFY(viewer()->feedsToolBar()->findChild<QAction*>(QSL("feedlist_switched_on"))->isChecked());
  QVERIFY(viewer()->feedsToolBar()->findChild<QAction*>(QSL("feedlist_show_unread"))->isChecked());
  QVERIFY(viewer()->messagesToolBar()->findChild<QAction*>(QSL("articlelist_show_unread"))->isChecked());
  QCOMPARE(qApp->settings()->value(GROUP(GUI), GUI::FeedsToolbarActions).toString(), saved_feeds);
  QSignalSpy restored(viewer()->feedsToolBar(), filterSignal(viewer()->feedsToolBar()));
  static_cast<BaseBar*>(viewer()->feedsToolBar())->loadSavedActions();
  QCOMPARE(restored.count(), 1);
  QCOMPARE(restored.first().at(1).value<Mode>(), Mode::All);
  trigger(viewer()->messagesToolBar(), QSL("filter_match_all"));
  trigger(viewer()->feedsToolBar(), QSL("filter_match_any"));
  qApp->settings()->sync();
  QSettings stored(qApp->settings()->fileName(), QSettings::IniFormat);
  QCOMPARE(stored.value(GROUP(GUI) + QSL("/") + GUI::FeedsFilterMatchMode).toInt(), int(Mode::Any));
  QCOMPARE(stored.value(GROUP(GUI) + QSL("/") + GUI::MessagesFilterMatchMode).toInt(), int(Mode::All));
  verifyRestart(Mode::Any,
                Mode::All,
                {QSL("feedlist_switched_on"), QSL("feedlist_show_unread")},
                {QSL("articlelist_show_unread")});
  QCOMPARE(qApp->feedReader()->feedsProxyModel()->filterMatchMode(), Mode::Any);
  QCOMPARE(qApp->feedReader()->messagesProxyModel()->filterMatchMode(), Mode::All);
}

void TestFilterMatchMode::restoreWithoutCriteriaAppliesMode() {
  for (BaseBar* bar :
       {static_cast<BaseBar*>(viewer()->feedsToolBar()), static_cast<BaseBar*>(viewer()->messagesToolBar())}) {
    auto* toolbar = dynamic_cast<QObject*>(bar);
    trigger(toolbar, QSL("filter_match_all"));
    QSignalSpy changes(toolbar, filterSignal(toolbar));
    bar->loadSavedActions();
    QCOMPARE(changes.count(), 1);
    QCOMPARE(changes.first().at(0).toInt(), 1);
    QCOMPARE(changes.first().at(1).value<Mode>(), Mode::All);
  }

  verifyRestart(Mode::All, Mode::All);
  QCOMPARE(qApp->feedReader()->feedsProxyModel()->filterMatchMode(), Mode::All);
  QCOMPARE(qApp->feedReader()->messagesProxyModel()->filterMatchMode(), Mode::All);
  QVERIFY(visible(m_enabledUnread));
  QVERIFY(visible(m_disabledUnread));
}

void TestFilterMatchMode::nextUnreadArticle_data() {
  QTest::addColumn<bool>("auto_mark");
  QTest::addColumn<int>("selected_row");
  QTest::addColumn<int>("unread_row");
  QTest::addColumn<bool>("other_feed_unread");
  QTest::addColumn<bool>("show_unread_node");
  QTest::addColumn<QString>("expected_title");

  QTest::newRow("forward-manual") << false << 0 << 1 << false << false << QSL("Unread");
  QTest::newRow("forward-immediate") << true << 0 << 1 << false << false << QSL("Unread");
  QTest::newRow("wrap") << false << 3 << 0 << false << false << QSL("Both");
  QTest::newRow("no-selection") << false << -1 << 0 << false << false << QSL("Both");
  QTest::newRow("another-feed") << false << 0 << -1 << true << false << QSL("Other feed article");
  QTest::newRow("no-destination") << true << 0 << -1 << false << false << QSL("Both");
  QTest::newRow("same-article-in-unread-node") << true << 0 << -1 << false << true << QSL("Both");
}

bool TestFilterMatchMode::setArticleMarkingPolicy(MessagesView::ArticleMarkingPolicy policy) {
  if (qApp->settings()->value(GROUP(Messages), SETTING(Messages::ArticleMarkOnSelection)).toInt() == int(policy)) {
    return true;
  }

  auto* action = m_window->findChild<QAction*>(QSL("m_actionSettings"));

  if (action == nullptr || !action->isEnabled()) {
    return false;
  }

  bool applied = false;
  QTimer::singleShot(0, [&]() {
    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());

    if (dialog != nullptr) {
      QMetaObject::invokeMethod(dialog, "openSettingsCategory", Qt::DirectConnection, Q_ARG(int, 4));
      auto* marking = dialog->findChild<QComboBox*>(QSL("m_cmbArticleMarkingPolicy"));
      const int index = marking == nullptr ? -1 : marking->findData(int(policy));

      if (index >= 0) {
        marking->setCurrentIndex(index);
        applied = QMetaObject::invokeMethod(dialog, "applySettings", Qt::DirectConnection);
      }

      dialog->done(QDialog::Rejected);
    }
  });
  action->trigger();
  return applied;
}

void TestFilterMatchMode::nextUnreadArticle() {
  QFETCH(bool, auto_mark);
  QFETCH(int, selected_row);
  QFETCH(int, unread_row);
  QFETCH(bool, other_feed_unread);
  QFETCH(bool, show_unread_node);
  QFETCH(QString, expected_title);

  selectArticles();
  auto* view = viewer()->messagesView();
  auto* model = view->model();
  QStringList ids;

  for (int row = 0; row < model->rowCount(); ++row) {
    ids.append(model->index(row, MSG_MDL_ID_INDEX).data(Qt::EditRole).toString());
  }

  Message other_article;
  other_article.m_title = other_article.m_customId = QSL("Other feed article");
  other_article.m_feedId = m_disabledUnread->id();
  other_article.m_accountId = m_account->accountId();
  other_article.m_isRead = !other_feed_unread;
  other_article.m_created = other_article.m_retrieved = QDateTime::currentDateTimeUtc();
  QList<Message> other_articles{other_article};
  DatabaseQueries::updateMessages(qApp->database(), qApp->settings(), other_articles, m_disabledUnread, true, false)
  .throwIfFailed();

  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::markMessagesReadUnread(db, ids, RootItem::ReadStatus::Read);
    DatabaseQueries::markFeedsReadUnread(db,
                                         {QString::number(m_disabledUnread->id())},
                                         other_feed_unread ? RootItem::ReadStatus::Unread : RootItem::ReadStatus::Read);

    if (unread_row >= 0) {
      DatabaseQueries::markMessagesReadUnread(db, {ids.at(unread_row)}, RootItem::ReadStatus::Unread);
    }
  });
  m_account->updateCounts();

  if (selected_row >= 0 && unread_row < 0 && !other_feed_unread && !show_unread_node) {
    // Force the fallback to inspect a feed whose count has not caught up yet.
    m_disabledUnread->setCountOfUnreadMessages(1);
  }

  m_account->setNodeShowUnread(show_unread_node);
  m_account->setNodeShowImportant(false);
  viewer()->feedsView()->model()->invalidate();
  viewer()->feedsView()->selectionModel()->clear();
  selectArticles();

  const auto marking_policy = auto_mark ? MessagesView::ArticleMarkingPolicy::MarkImmediately
                                        : MessagesView::ArticleMarkingPolicy::MarkOnlyManually;
  QVERIFY(setArticleMarkingPolicy(marking_policy));

  auto* toggle = m_window->findChild<QAction*>(QSL("m_actionToggleArticlesReadUnread"));
  auto* next = m_window->findChild<QAction*>(QSL("m_actionSelectNextUnreadMessage"));
  QVERIFY(toggle != nullptr);
  QVERIFY(next != nullptr);

  if (selected_row >= 0) {
    view->selectionModel()->setCurrentIndex(model->index(selected_row, MSG_MDL_TITLE_INDEX),
                                            QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    QVERIFY(toggle->isEnabled());
    toggle->trigger();
    QCOMPARE(model->index(selected_row, MSG_MDL_READ_INDEX).data(Qt::EditRole).toBool(), false);
  }

  QVERIFY(next->isEnabled());
  next->trigger();
  const auto current = view->currentIndex();
  QVERIFY(current.isValid());
  QCOMPARE(current.sibling(current.row(), MSG_MDL_TITLE_INDEX).data(Qt::EditRole).toString(), expected_title);

  auto* expected_feed = other_feed_unread ? m_disabledUnread : m_enabledUnread;
  QCOMPARE(viewer()->feedsView()->selectedItem(), static_cast<RootItem*>(expected_feed));

  if (selected_row >= 0 && !other_feed_unread) {
    QCOMPARE(model->index(selected_row, MSG_MDL_READ_INDEX).data(Qt::EditRole).toBool(), false);
  }
}

int main(int argc, char* argv[]) {
  QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
  QTemporaryDir directory;

  if (!directory.isValid()) {
    return 1;
  }

  const bool verify_modes = argc == 7 && QString::fromLocal8Bit(argv[1]) == QSL("--verify-filter-modes");
  profilePath = verify_modes ? QString::fromLocal8Bit(argv[2]) : directory.path();

  if (!verify_modes) {
    prepareProfile(profilePath);
  }

  QStringList arguments{QString::fromLocal8Bit(argv[0]),
                        QSL("--data"),
                        profilePath,
                        QSL("--no-single-instance"),
                        QSL("--force-text-browser")};
  Application application(QSL("rssguard-filter-match-mode-test"), argc, argv, arguments);
  application.setQuitOnLastWindowClosed(false);
  application.setFeedReader(new FeedReader(&application));

  if (verify_modes) {
    FormMain window;
    auto* viewer = window.tabWidget()->feedMessageViewer();
    auto verify = [](BaseBar* bar, Mode actual, const QString& expected, const QString& criteria) {
      const auto mode = static_cast<Mode>(expected.toInt());
      auto* toolbar = dynamic_cast<QObject*>(bar);
      auto* action =
        toolbar->findChild<QAction*>(mode == Mode::All ? QSL("filter_match_all") : QSL("filter_match_any"));

      if (actual != mode || action == nullptr || !action->isChecked()) {
        qWarning() << "Restored filter mode differs from expected mode" << expected;
        return false;
      }

      const auto names = criteria.split(QL1C(';'), SPLIT_BEHAVIOR::SkipEmptyParts);

      for (const auto& name : names) {
        auto* criterion = toolbar->findChild<QAction*>(name);

        if (criterion == nullptr || !criterion->isChecked()) {
          qWarning() << "Criterion was not restored" << name;
          return false;
        }
      }

      for (auto* criterion : bar->extraActions()) {
        const auto name = criterion->objectName();

        if ((name.startsWith(QSL("feedlist_")) || name.startsWith(QSL("articlelist_show_"))) &&
            criterion->isChecked() != names.contains(name)) {
          qWarning() << "Unexpected restored criterion" << name;
          return false;
        }
      }

      return true;
    };
    return verify(viewer->feedsToolBar(),
                  application.feedReader()->feedsProxyModel()->filterMatchMode(),
                  QString::fromLocal8Bit(argv[3]),
                  QString::fromLocal8Bit(argv[5])) &&
           verify(viewer->messagesToolBar(),
                  application.feedReader()->messagesProxyModel()->filterMatchMode(),
                  QString::fromLocal8Bit(argv[4]),
                  QString::fromLocal8Bit(argv[6]))
             ? 0
             : 2;
  }

  TestFilterMatchMode tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "test_filtermatchmode.moc"
