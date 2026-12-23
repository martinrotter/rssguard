// For license of this file, see <project-root-folder>/LICENSE.md.

#include "core/feedsmodel.h"
#include "core/messagesmodelsqllayer.h"
#include "database/databasequeries.h"
#include "gui/dialogs/formmain.h"
#include "gui/feedmessageviewer.h"
#include "gui/messagesview.h"
#include "gui/tabwidget.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "services/abstract/category.h"
#include "services/abstract/unreadnode.h"

#include <memory>

#include <QCheckBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QPointer>
#include <QProcess>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalBlocker>
#include <QSignalSpy>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QTimer>

namespace {
  using SortStates = BaseTreeView::ColumnSortStates;

  class TestServiceRoot : public ServiceRoot {
    public:
      QString code() const override {
        return QSL("article-sorting-test");
      }

      QList<Message> obtainNewMessages(Feed*,
                                       const QHash<BagOfMessages, QStringList>&,
                                       const QHash<QString, QStringList>&) override {
        return {};
      }
  };

  const SortStates defaultSort{{MSG_MDL_DCREATED_INDEX, Qt::DescendingOrder},
    {MSG_MDL_TITLE_INDEX, Qt::AscendingOrder}};

  QJsonObject headerState(BaseTreeView* view) {
    return QJsonDocument::fromJson(view->saveHeaderState()).object();
  }

  void setSortStates(QJsonObject& state, const SortStates& sorts) {
    state[QSL("sort_count")] = sorts.size();

    for (int i = 0; i < sorts.size(); ++i) {
      state[QSL("sort_%1_column").arg(i)] = sorts.at(i).first;
      state[QSL("sort_%1_order").arg(i)] = sorts.at(i).second;
    }
  }

  SortStates sortStates(const QJsonObject& state) {
    SortStates sorts;

    for (int i = 0; i < state[QSL("sort_count")].toInt(); ++i) {
      sorts.append({state[QSL("sort_%1_column").arg(i)].toInt(),
                    Qt::SortOrder(state[QSL("sort_%1_order").arg(i)].toInt())});
    }

    return sorts;
  }

  void saveProfile(const QString& key, const QJsonObject& state) {
    qApp->settings()->setValue(GROUP(GUI), key, QString(QJsonDocument(state).toJson().toBase64()));
  }

  void prepareProfile(const QString& profile) {
    QDir().mkpath(profile + QDir::separator() + QSL(APP_CFG_PATH));
    QSettings settings(profile + QDir::separator() + QSL(APP_CFG_PATH) + QDir::separator() + QSL(APP_CFG_FILE),
                       QSettings::IniFormat);
    settings.setValue(GROUP(General) + QSL("/") + General::ShowSplashScreen, false);
    settings.setValue(GROUP(General) + QSL("/") + General::UpdateOnStartup, false);
    settings.setValue(GROUP(GUI) + QSL("/") + GUI::UseTrayIcon, false);
    settings.setValue(GROUP(GUI) + QSL("/") + GUI::UseToastNotifications, false);
    settings.setValue(GROUP(Feeds) + QSL("/") + Feeds::FeedsUpdateOnStartup, false);
    settings.setValue(GROUP(Feeds) + QSL("/") + Feeds::AutoUpdateEnabled, false);
    settings.setValue(GROUP(Messages) + QSL("/") + Messages::ArticleMarkOnSelection,
                      int(MessagesView::ArticleMarkingPolicy::MarkOnlyManually));
    settings.sync();
  }
} // namespace

class TestArticleSorting : public QObject {
  Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void cleanupTestCase();
    void completeSortingSurvivesRestore_data();
    void completeSortingSurvivesRestore();
    void sqlSortIgnoresUnmappedColumn();
    void contentsKindColumnRestoresLayoutAndSorts();
    void invalidSortingFallsBack_data();
    void invalidSortingFallsBack();
    void sortingValidationIsIndependentOfLayout();
    void feedSelectionUsesModelSorting();
    void articleIdsFollowOrderOfArticles();
    void headerSortingMatchesFreshLoad_data();
    void headerSortingMatchesFreshLoad();
    void headerSortingSeesArticlesChangedInDatabase();
    void headerSortingKeepsSelectedArticle();
    void headerSortingRefreshesFeedTitles();
    void headerSortingDropsArticlesReadInUnreadNode();
    void articleActionsFollowSelection();
    void leavingBigArticleListShowsNextList();
    void secondaryCtrlSortingKeepsPrimaryIndicator();
    void hiddenSortingSurvivesVisibilityAndProfiles();
    void profileToggleRefreshesArticles_data();
    void profileToggleRefreshesArticles();
    void nestedHeaderSignalBlockingIsPreserved();
    void reopeningArticleMenuReleasesGeneratedSubmenus();
    void sortingSurvivesRestartWithoutSelectingFeed();

  private:
    FeedMessageViewer* viewer() const;
    MessagesView* view() const;
    void loadItem(RootItem* item);
    QStringList articles() const;
    QStringList articlesWithFeeds() const;
    bool toggleProfiles(bool settings_dialog);

    std::unique_ptr<FormMain> m_window;
    TestServiceRoot* m_account = nullptr;
    Category* m_folder = nullptr;
    Feed* m_first = nullptr;
    Feed* m_second = nullptr;
};

void TestArticleSorting::initTestCase() {
  m_account = new TestServiceRoot();
  m_account->setTitle(QSL("Sorting account"));
  m_folder = new Category(m_account);
  m_folder->setTitle(QSL("Sorting folder"));
  m_account->appendChild(m_folder);
  m_first = new Feed(m_folder);
  m_first->setTitle(QSL("First feed"));
  m_first->setCustomId(QSL("first"));
  m_folder->appendChild(m_first);
  m_second = new Feed(m_account);
  m_second->setTitle(QSL("Second feed"));
  m_second->setCustomId(QSL("second"));
  m_account->appendChild(m_second);
  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::createOverwriteAccount(db, m_account);
    DatabaseQueries::createOverwriteCategory(db, m_folder, m_account->accountId(), NO_PARENT_CATEGORY);
    DatabaseQueries::createOverwriteFeed(db, m_first, m_account->accountId(), m_folder->id());
    DatabaseQueries::createOverwriteFeed(db, m_second, m_account->accountId(), NO_PARENT_CATEGORY);
  });
  using Kind = Message::ContentsKind;
  constexpr Kind kinds[] = {Kind::FetchedHtml, Kind::Adjusted, Kind::FetchedRaw, Kind::Original};

  for (auto* feed : {m_first, m_second}) {
    QList<Message> articles;

    for (int i = 0; i < 4; ++i) {
      Message article;
      article.m_title = QStringList{QSL("Zulu"), QSL("Alpha"), QSL("Alpha"), QSL("Beta")}.at(i);
      article.m_author = QStringList{QSL("A"), QSL("Z"), QSL("A"), QSL("B")}.at(i);
      article.m_customId = QString::number(i);
      article.m_accountId = m_account->accountId();
      article.m_feedId = feed->id();
      article.m_created = QDateTime::fromMSecsSinceEpoch(1700000000000).addSecs(i == 3 ? -1 : 0);
      article.m_retrieved = article.m_created;
      article.m_contentsKind = kinds[i];
      articles.append(article);
    }

    DatabaseQueries::updateMessages(qApp->database(), qApp->settings(), articles, feed, false, true).throwIfFailed();
  }

  qApp->feedReader()->feedsModel()->rootItem()->appendChild(m_account);
  qApp->feedReader()->feedsModel()->reloadWholeLayout();
  m_window = std::make_unique<FormMain>();
}

void TestArticleSorting::init() {
  QTest::keyRelease(view(), Qt::Key_Control);
  loadItem(nullptr);
  qApp->settings()->setValue(GROUP(Messages), Messages::ArticleListColumnProfiles, false);

  for (const auto& key : {GUI::MessageViewState,
                          GUI::MessageViewStateFeed,
                          GUI::MessageViewStateCategory,
                          GUI::MessageViewStateAccount}) {
    qApp->settings()->remove(GROUP(GUI), key);
  }

  viewer()->loadSize();
}

void TestArticleSorting::cleanupTestCase() {
  m_window.reset();
}

FeedMessageViewer* TestArticleSorting::viewer() const {
  return m_window->tabWidget()->feedMessageViewer();
}

MessagesView* TestArticleSorting::view() const {
  return viewer()->messagesView();
}

void TestArticleSorting::loadItem(RootItem* item) {
  QVERIFY(QMetaObject::invokeMethod(view(), "loadItem", Qt::DirectConnection, Q_ARG(RootItem*, item)));
}

QStringList TestArticleSorting::articles() const {
  const QAbstractItemModel* model = view()->model();
  QStringList articles;

  for (int row = 0; row < model->rowCount(); ++row) {
    articles.append(model->data(model->index(row, MSG_MDL_TITLE_INDEX), Qt::EditRole).toString() + QSL("|") +
                    model->data(model->index(row, MSG_MDL_AUTHOR_INDEX), Qt::EditRole).toString());
  }

  return articles;
}

QStringList TestArticleSorting::articlesWithFeeds() const {
  const QAbstractItemModel* model = view()->model();
  QStringList articles;

  for (int row = 0; row < model->rowCount(); ++row) {
    articles.append(model->data(model->index(row, MSG_MDL_TITLE_INDEX), Qt::EditRole).toString() + QSL("|") +
                    model->data(model->index(row, MSG_MDL_AUTHOR_INDEX), Qt::EditRole).toString() + QSL("|") +
                    model->data(model->index(row, MSG_MDL_FEED_TITLE_INDEX), Qt::EditRole).toString());
  }

  return articles;
}

void TestArticleSorting::articleIdsFollowOrderOfArticles() {
  class SqlLayer : public MessagesModelSqlLayer {
    public:
      using MessagesModelSqlLayer::fetchMessageIds;
      using MessagesModelSqlLayer::fetchMessages;
  };

  const auto ids_of = [](const QList<Message>& articles) {
    QList<int> ids;

    for (const Message& article : articles) {
      ids.append(article.m_id);
    }

    return ids;
  };
  const QString in_account = QSL("Messages.account_id = %1 AND Messages.is_deleted = 0 AND Messages.is_pdeleted = 0")
    .arg(m_account->accountId());
  SqlLayer sql;

  sql.setFilter(in_account);

  const QList<int> unsorted_ids = sql.fetchMessageIds();

  QCOMPARE(unsorted_ids.size(), 8);
  QCOMPARE(unsorted_ids, ids_of(sql.fetchMessages({}, 0, 0)));

  // Every column, including those which are sorted by another column or not at all.
  for (int column = 0; column <= MSG_MDL_CONTENTS_KIND; column++) {
    for (const auto order : {Qt::AscendingOrder, Qt::DescendingOrder}) {
      sql.clearSortStates();
      sql.addSortState(column, order, true);

      const QList<int> ids = sql.fetchMessageIds();

      QCOMPARE(ids.size(), 8);
      QCOMPARE(ids, ids_of(sql.fetchMessages({}, 0, 0)));
    }
  }

  // More sort keys.
  sql.clearSortStates();
  sql.addSortState(MSG_MDL_DCREATED_INDEX, Qt::DescendingOrder, true);
  sql.addSortState(MSG_MDL_LABELS, Qt::AscendingOrder, true);
  sql.addSortState(MSG_MDL_TITLE_INDEX, Qt::AscendingOrder, true);
  QCOMPARE(sql.sortColumnAndOrders().m_columns.size(), 3);
  QCOMPARE(sql.fetchMessageIds(), ids_of(sql.fetchMessages({}, 0, 0)));

  // Article which is listed although it does not match the filter.
  const int additional_id = unsorted_ids.constLast();

  sql.setFilter(in_account + QSL(" AND Messages.feed = %1").arg(m_first->id()));

  const QList<int> ids_of_feed = sql.fetchMessageIds();

  QCOMPARE(ids_of_feed.size(), 4);
  QVERIFY(!ids_of_feed.contains(additional_id));

  const QList<int> ids_with_additional = sql.fetchMessageIds(additional_id);

  QCOMPARE(ids_with_additional.size(), 5);
  QVERIFY(ids_with_additional.contains(additional_id));
  QCOMPARE(ids_with_additional, ids_of(sql.fetchMessages({}, 0, 0, additional_id)));
}

void TestArticleSorting::headerSortingMatchesFreshLoad_data() {
  QTest::addColumn<int>("column");
  QTest::addColumn<Qt::SortOrder>("order");
  QTest::addColumn<QStringList>("expected");

  QTest::newRow("title") << MSG_MDL_TITLE_INDEX << Qt::AscendingOrder
                         << QStringList{QSL("Alpha|Z|First feed"),
                 QSL("Alpha|A|First feed"),
                 QSL("Alpha|Z|Second feed"),
                 QSL("Alpha|A|Second feed"),
                 QSL("Beta|B|First feed"),
                 QSL("Beta|B|Second feed"),
                 QSL("Zulu|A|First feed"),
                 QSL("Zulu|A|Second feed")};
  QTest::newRow("title, descending") << MSG_MDL_TITLE_INDEX << Qt::DescendingOrder
                                     << QStringList{QSL("Zulu|A|Second feed"),
                 QSL("Zulu|A|First feed"),
                 QSL("Beta|B|Second feed"),
                 QSL("Beta|B|First feed"),
                 QSL("Alpha|A|Second feed"),
                 QSL("Alpha|Z|Second feed"),
                 QSL("Alpha|A|First feed"),
                 QSL("Alpha|Z|First feed")};
  QTest::newRow("author") << MSG_MDL_AUTHOR_INDEX << Qt::AscendingOrder << QStringList();
  QTest::newRow("feed, descending") << MSG_MDL_FEED_TITLE_INDEX << Qt::DescendingOrder << QStringList();
  QTest::newRow("id, descending") << MSG_MDL_ID_INDEX << Qt::DescendingOrder << QStringList();
  QTest::newRow("date") << MSG_MDL_DCREATED_INDEX << Qt::AscendingOrder << QStringList();
  QTest::newRow("labels") << MSG_MDL_LABELS << Qt::AscendingOrder << QStringList();
  QTest::newRow("kind, descending") << MSG_MDL_CONTENTS_KIND << Qt::DescendingOrder << QStringList();
}

void TestArticleSorting::headerSortingMatchesFreshLoad() {
  QFETCH(int, column);
  QFETCH(Qt::SortOrder, order);
  QFETCH(QStringList, expected);

  loadItem(m_account);
  QCOMPARE(articlesWithFeeds().size(), 8);

  // This is what a click on the header of the column does.
  view()->header()->setSortIndicator(column, order);

  const QStringList sorted = articlesWithFeeds();
  const SortStates sorts = sortStates(headerState(view()));

  QCOMPARE(sorts.constFirst().first, column);
  QCOMPARE(sorts.constFirst().second, order);
  QCOMPARE(sorted.size(), 8);

  if (!expected.isEmpty()) {
    QCOMPARE(sorted, expected);
  }

  // Sorting the other way round and back gives the same list.
  view()->header()->setSortIndicator(column,
                                     order == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder);
  QCOMPARE(articlesWithFeeds().size(), 8);
  view()->header()->setSortIndicator(column, order);
  QCOMPARE(articlesWithFeeds(), sorted);

  // Articles loaded from scratch come in the same order.
  viewer()->saveSize();
  loadItem(nullptr);
  QCOMPARE(articlesWithFeeds().size(), 0);
  loadItem(m_account);
  QCOMPARE(sortStates(headerState(view())), sorts);
  QCOMPARE(articlesWithFeeds(), sorted);
}

void TestArticleSorting::headerSortingSeesArticlesChangedInDatabase() {
  loadItem(m_second);
  view()->header()->setSortIndicator(MSG_MDL_TITLE_INDEX, Qt::AscendingOrder);
  QCOMPARE(articles(), QStringList({QSL("Alpha|Z"), QSL("Alpha|A"), QSL("Beta|B"), QSL("Zulu|A")}));

  // Article stored behind the back of the article list appears when the list is sorted.
  Message extra;

  extra.m_title = QSL("Mike");
  extra.m_author = QSL("M");
  extra.m_customId = QSL("extra-article");
  extra.m_accountId = m_account->accountId();
  extra.m_feedId = m_second->id();
  extra.m_created = QDateTime::fromMSecsSinceEpoch(1700000000000);
  extra.m_retrieved = extra.m_created;

  QList<Message> extras{extra};

  DatabaseQueries::updateMessages(qApp->database(), qApp->settings(), extras, m_second, false, true).throwIfFailed();

  const auto remove_extras = [](const QString& custom_id_pattern) {
    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      QSqlQuery query(db);

      query.exec(QSL("DELETE FROM Messages WHERE custom_id LIKE '%1';").arg(custom_id_pattern));
    });
  };
  const auto cleanup = qScopeGuard([&]() {
    remove_extras(QSL("extra-article%"));
  });

  view()->header()->setSortIndicator(MSG_MDL_TITLE_INDEX, Qt::DescendingOrder);
  QCOMPARE(articles(), QStringList({QSL("Zulu|A"), QSL("Mike|M"), QSL("Beta|B"), QSL("Alpha|A"), QSL("Alpha|Z")}));

  // The same number of articles, but one of them is another article.
  extra.m_title = QSL("November");
  extra.m_author = QSL("N");
  extra.m_customId = QSL("extra-article-2");
  extras = {extra};
  DatabaseQueries::updateMessages(qApp->database(), qApp->settings(), extras, m_second, false, true).throwIfFailed();
  remove_extras(QSL("extra-article"));
  view()->header()->setSortIndicator(MSG_MDL_TITLE_INDEX, Qt::AscendingOrder);
  QCOMPARE(articles(),
           QStringList({QSL("Alpha|Z"), QSL("Alpha|A"), QSL("Beta|B"), QSL("November|N"), QSL("Zulu|A")}));

  // Removed article disappears.
  remove_extras(QSL("extra-article%"));
  view()->header()->setSortIndicator(MSG_MDL_TITLE_INDEX, Qt::DescendingOrder);
  QCOMPARE(articles(), QStringList({QSL("Zulu|A"), QSL("Beta|B"), QSL("Alpha|A"), QSL("Alpha|Z")}));
}

void TestArticleSorting::headerSortingKeepsSelectedArticle() {
  loadItem(m_second);
  view()->header()->setSortIndicator(MSG_MDL_TITLE_INDEX, Qt::AscendingOrder);

  const QAbstractItemModel* model = view()->model();

  view()->setCurrentIndex(model->index(2, MSG_MDL_TITLE_INDEX));
  QCOMPARE(model->data(view()->currentIndex().siblingAtColumn(MSG_MDL_TITLE_INDEX), Qt::EditRole).toString(),
           QSL("Beta"));

  for (const auto order : {Qt::DescendingOrder, Qt::AscendingOrder}) {
    view()->header()->setSortIndicator(MSG_MDL_TITLE_INDEX, order);
    QCOMPARE(articles().size(), 4);
    QVERIFY(view()->currentIndex().isValid());
    QCOMPARE(model->data(view()->currentIndex().siblingAtColumn(MSG_MDL_TITLE_INDEX), Qt::EditRole).toString(),
             QSL("Beta"));
    QCOMPARE(view()->selectionModel()->selectedRows().size(), 1);
  }

  QCOMPARE(view()->currentIndex().row(), 2);
}

void TestArticleSorting::headerSortingRefreshesFeedTitles() {
  loadItem(m_account);
  view()->header()->setSortIndicator(MSG_MDL_TITLE_INDEX, Qt::AscendingOrder);
  QCOMPARE(articlesWithFeeds().filter(QSL("|Second feed")).size(), 4);

  // Feed gets renamed while its articles are listed, as its edit dialog does.
  const QString original_title = m_second->title();
  const auto restore_title = qScopeGuard([&]() {
    m_second->setTitle(original_title);
  });

  m_second->setTitle(QSL("Renamed feed"));
  view()->header()->setSortIndicator(MSG_MDL_TITLE_INDEX, Qt::DescendingOrder);

  const QStringList sorted = articlesWithFeeds();

  QCOMPARE(sorted.size(), 8);
  QCOMPARE(sorted.filter(QSL("|Renamed feed")).size(), 4);
  QCOMPARE(sorted.filter(QSL("|First feed")).size(), 4);
  QCOMPARE(sorted.constFirst(), QSL("Zulu|A|Renamed feed"));
}

void TestArticleSorting::headerSortingDropsArticlesReadInUnreadNode() {
  const auto mark_all_unread = [this]() {
    qApp->database()->worker()->write([this](const QSqlDatabase& db) {
      DatabaseQueries::markAccountReadUnread(db, m_account->accountId(), RootItem::ReadStatus::Unread);
    });
  };
  const auto cleanup = qScopeGuard(mark_all_unread);

  mark_all_unread();

  auto* unread_node = m_account->unreadNode();

  QVERIFY(unread_node != nullptr);
  loadItem(unread_node);
  view()->header()->setSortIndicator(MSG_MDL_TITLE_INDEX, Qt::AscendingOrder);
  QCOMPARE(articles().size(), 8);

  const QAbstractItemModel* model = view()->model();
  const auto read_titles = [&]() {
    QStringList titles;

    for (int row = 0; row < model->rowCount(); row++) {
      if (model->data(model->index(row, MSG_MDL_READ_INDEX), Qt::EditRole).toInt() != 0) {
        titles.append(model->data(model->index(row, MSG_MDL_TITLE_INDEX), Qt::EditRole).toString());
      }
    }

    return titles;
  };

  // Two articles are read in the list, they stay listed until the list is loaded again.
  view()->selectionModel()->select(QItemSelection(model->index(4, 0), model->index(5, model->columnCount() - 1)),
                                   QItemSelectionModel::ClearAndSelect);
  QVERIFY(QMetaObject::invokeMethod(view(), "markSelectedMessagesRead", Qt::DirectConnection));
  QCOMPARE(articles().size(), 8);
  QCOMPARE(read_titles(), QStringList({QSL("Beta"), QSL("Beta")}));

  // Sorting loads the list again, as the read articles do not belong to it anymore.
  view()->header()->setSortIndicator(MSG_MDL_TITLE_INDEX, Qt::DescendingOrder);
  QCOMPARE(articles(),
           QStringList({QSL("Zulu|A"), QSL("Zulu|A"), QSL("Alpha|A"), QSL("Alpha|Z"), QSL("Alpha|A"), QSL("Alpha|Z")}));
  QCOMPARE(read_titles(), QStringList());
}

void TestArticleSorting::leavingBigArticleListShowsNextList() {
  // A list with this many articles is freed out of the GUI thread when another list replaces it.
  constexpr int bulk_count = 1500;
  QList<Message> bulk;

  for (int i = 0; i < bulk_count; ++i) {
    Message article;

    article.m_title = QSL("Bulk %1").arg(i, 4, 10, QL1C('0'));
    article.m_author = QSL("bulk");
    article.m_customId = QSL("bulk-%1").arg(i);
    article.m_contents = QSL("Contents of bulk article %1.").arg(i);
    article.m_url = QSL("https://example.test/bulk/%1").arg(i);
    article.m_accountId = m_account->accountId();
    article.m_feedId = m_first->id();
    article.m_created = QDateTime::fromMSecsSinceEpoch(1700000000000).addSecs(i);
    article.m_retrieved = article.m_created;
    article.m_enclosures.append(QSharedPointer<MessageEnclosure>(new MessageEnclosure(QSL("https://example.test/%1.mp3")
                                                                                      .arg(i),
                                                                                      QSL("audio/mpeg"))));
    bulk.append(article);
  }

  DatabaseQueries::updateMessages(qApp->database(), qApp->settings(), bulk, m_first, false, true).throwIfFailed();

  const auto remove_bulk = qScopeGuard([]() {
    qApp->database()->worker()->write([](const QSqlDatabase& db) {
      QSqlQuery query(db);

      query.exec(QSL("DELETE FROM Messages WHERE custom_id LIKE 'bulk-%';"));
    });
  });

  const QAbstractItemModel* model = view()->model();
  const QStringList second_feed = {QSL("Alpha|Z"), QSL("Alpha|A"), QSL("Beta|B"), QSL("Zulu|A")};

  view()->header()->setSortIndicator(MSG_MDL_TITLE_INDEX, Qt::AscendingOrder);

  for (int round = 0; round < 3; ++round) {
    loadItem(m_account);
    QCOMPARE(model->rowCount(), bulk_count + 8);

    // An article is opened, so its data are held outside of the list too when the list goes away.
    const QModelIndex opened = model->index(700 + round, MSG_MDL_TITLE_INDEX);
    const QString opened_title = opened.data(Qt::EditRole).toString();

    QVERIFY(opened_title.startsWith(QSL("Bulk ")));
    view()->setCurrentIndex(opened);

    // The big list is replaced with a small one.
    loadItem(m_second);
    QCOMPARE(articles(), second_feed);

    // The big list is replaced with another big one.
    loadItem(m_account);
    loadItem(m_first);
    QCOMPARE(model->rowCount(), bulk_count + 4);
    QCOMPARE(model->index(3 + round, MSG_MDL_TITLE_INDEX).data(Qt::EditRole).toString(),
             QSL("Bulk %1").arg(round, 4, 10, QL1C('0')));
    QCOMPARE(model->index(model->rowCount() - 1, MSG_MDL_TITLE_INDEX).data(Qt::EditRole).toString(), QSL("Zulu"));

    // The big list is replaced with nothing.
    loadItem(nullptr);
    QCOMPARE(model->rowCount(), 0);
  }

  QVERIFY(QThreadPool::globalInstance()->waitForDone(30000));
  loadItem(m_second);
  QCOMPARE(articles(), second_feed);
}

void TestArticleSorting::articleActionsFollowSelection() {
  loadItem(m_account);

  QAbstractItemModel* model = view()->model();
  QItemSelectionModel* selection = view()->selectionModel();
  const int last_column = model->columnCount() - 1;

  QCOMPARE(model->rowCount(), 8);

  const auto enabled = [this](const QString& action_name) {
    auto* action = m_window->findChild<QAction*>(action_name);

    return action != nullptr && action->isEnabled();
  };

  // Actions for any number of articles, for exactly one article, and the two which look at the articles.
  const auto check = [&](bool any_article, bool one_article, bool can_delete) {
    QCOMPARE(enabled(QSL("m_actionMarkSelectedMessagesAsRead")), any_article);
    QCOMPARE(enabled(QSL("m_actionMarkSelectedMessagesAsUnread")), any_article);
    QCOMPARE(enabled(QSL("m_actionSwitchImportanceOfSelectedMessages")), any_article);
    QCOMPARE(enabled(QSL("m_actionCopyDataOfSelectedArticles")), any_article);
    QCOMPARE(enabled(QSL("m_actionMarkArticlesBelowRead")), one_article);
    QCOMPARE(enabled(QSL("m_actionOpenSelectedMessagesInternally")), one_article);
    QCOMPARE(enabled(QSL("m_actionGoToMotherFeed")), one_article);
    QCOMPARE(enabled(QSL("m_actionDeleteSelectedMessages")), can_delete);
    QCOMPARE(enabled(QSL("m_actionRestoreSelectedMessages")), false);
  };
  const auto rows = [&](int from, int to) {
    return QItemSelection(model->index(from, 0), model->index(to, last_column));
  };

  view()->clearSelection();
  check(false, false, false);
  QVERIFY(!view()->currentIndex().isValid());

  // One article.
  view()->setCurrentIndex(model->index(1, MSG_MDL_TITLE_INDEX));
  QCOMPARE(selection->selectedRows().size(), 1);
  check(true, true, true);

  // One range of articles.
  selection->select(rows(0, 2), QItemSelectionModel::ClearAndSelect);
  QCOMPARE(selection->selectedRows().size(), 3);
  check(true, false, true);

  // More ranges, as Ctrl+click gives them.
  selection->select(model->index(5, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
  selection->select(model->index(7, 0), QItemSelectionModel::Select | QItemSelectionModel::Rows);
  QCOMPARE(selection->selectedRows().size(), 5);
  check(true, false, true);

  // Ranges which share rows.
  QItemSelection overlapping = rows(0, 3);

  overlapping.append(QItemSelectionRange(model->index(2, 0), model->index(5, last_column)));
  selection->select(overlapping, QItemSelectionModel::ClearAndSelect);
  QCOMPARE(selection->selectedRows().size(), 6);
  check(true, false, true);

  // Two ranges with one and the same row are one selected article.
  QItemSelection same_row = rows(4, 4);

  same_row.append(QItemSelectionRange(model->index(4, 0), model->index(4, last_column)));
  selection->select(same_row, QItemSelectionModel::ClearAndSelect);
  QCOMPARE(selection->selectedRows().size(), 1);
  view()->setCurrentIndex(model->index(4, MSG_MDL_TITLE_INDEX));
  check(true, true, true);

  // All articles.
  view()->selectAll();
  QCOMPARE(selection->selectedRows().size(), 8);
  check(true, false, true);

  // A cell alone is not a selected article.
  selection->select(model->index(2, MSG_MDL_TITLE_INDEX), QItemSelectionModel::ClearAndSelect);
  QCOMPARE(selection->selectedRows().size(), 0);
  check(false, false, false);

  // One whole row and a cell of another row give one selected article.
  selection->select(rows(6, 6), QItemSelectionModel::ClearAndSelect);
  selection->select(model->index(2, MSG_MDL_TITLE_INDEX), QItemSelectionModel::Select);
  QCOMPARE(selection->selectedRows().size(), 1);
  view()->setCurrentIndex(model->index(6, MSG_MDL_TITLE_INDEX));
  check(true, true, true);

  view()->clearSelection();
  check(false, false, false);

  qApp->database()->worker()->write([this](const QSqlDatabase& db) {
    DatabaseQueries::markAccountReadUnread(db, m_account->accountId(), RootItem::ReadStatus::Unread);
  });
}

void TestArticleSorting::completeSortingSurvivesRestore_data() {
  QTest::addColumn<SortStates>("sorts");
  QTest::newRow("single-key") << SortStates{{MSG_MDL_TITLE_INDEX, Qt::AscendingOrder}};
  QTest::newRow("three-keys") << SortStates{{MSG_MDL_DCREATED_INDEX, Qt::DescendingOrder},
    {MSG_MDL_TITLE_INDEX, Qt::AscendingOrder},
    {MSG_MDL_AUTHOR_INDEX, Qt::DescendingOrder}};
  QTest::newRow("hidden-id") << SortStates{{MSG_MDL_ID_INDEX, Qt::DescendingOrder}};
}

void TestArticleSorting::completeSortingSurvivesRestore() {
  QFETCH(SortStates, sorts);
  auto state = headerState(view());
  setSortStates(state, sorts);
  saveProfile(GUI::MessageViewState, state);
  {
    const QSignalBlocker blocker(view()->header());
    view()->header()->setSortIndicator(sorts.first().first, sorts.first().second);
  }
  QSignalSpy header_changes(view()->header(), &QHeaderView::sortIndicatorChanged);
  // Restoring the same indicator must still restore every SQL key, without a header signal.
  QTest::keyPress(view(), Qt::Key_Control, Qt::ControlModifier);
  QVERIFY(QApplication::queryKeyboardModifiers().testFlag(Qt::ControlModifier));
  viewer()->loadSize();
  QTest::keyRelease(view(), Qt::Key_Control);
  QCOMPARE(sortStates(headerState(view())), sorts);
  QCOMPARE(header_changes.count(), 0);
  loadItem(m_first);
  QCOMPARE(sortStates(headerState(view())), sorts);

  if (sorts.size() == 3) {
    QCOMPARE(articles(), QStringList({QSL("Alpha|Z"), QSL("Alpha|A"), QSL("Zulu|A"), QSL("Beta|B")}));
  }

  viewer()->saveSize();
  viewer()->loadSize();
  QCOMPARE(sortStates(headerState(view())), sorts);
}

void TestArticleSorting::sqlSortIgnoresUnmappedColumn() {
  MessagesModelSqlLayer sql;
  sql.addSortState(MSG_MDL_TITLE_INDEX, Qt::DescendingOrder, true);
  sql.addSortState(999, Qt::AscendingOrder, true);
  QCOMPARE(sql.sortColumnAndOrders().m_columns, QList<int>{MSG_MDL_TITLE_INDEX});
  QCOMPARE(sql.sortColumnAndOrders().m_orders, QList<Qt::SortOrder>{Qt::DescendingOrder});
}

void TestArticleSorting::contentsKindColumnRestoresLayoutAndSorts() {
  auto* header = view()->header();
  QVERIFY(header->isSectionHidden(MSG_MDL_CONTENTS_KIND));

  auto legacy = headerState(view());
  legacy[QSL("header_count")] = MSG_MDL_CONTENTS_KIND;
  legacy[QSL("header_%1_size").arg(MSG_MDL_TITLE_INDEX)] = 247;
  legacy[QSL("header_%1_resize_mode").arg(MSG_MDL_TITLE_INDEX)] = int(QHeaderView::Interactive);
  saveProfile(GUI::MessageViewState, legacy);

  header->setSectionHidden(MSG_MDL_CONTENTS_KIND, false);
  viewer()->loadSize();
  QVERIFY(header->isSectionHidden(MSG_MDL_CONTENTS_KIND));
  QCOMPARE(header->sectionSize(MSG_MDL_TITLE_INDEX), 247);

  loadItem(m_first);
  view()->showColumn(MSG_MDL_CONTENTS_KIND);
  view()->sortByColumn(MSG_MDL_CONTENTS_KIND, Qt::AscendingOrder);
  QTRY_COMPARE(articles(), (QStringList{QSL("Beta|B"), QSL("Alpha|Z"), QSL("Zulu|A"), QSL("Alpha|A")}));

  const auto* model = view()->model();
  const auto cell = model->index(0, MSG_MDL_CONTENTS_KIND);
  QCOMPARE(cell.data(Qt::DisplayRole).toString(), QCoreApplication::translate("MessagesModel", "Original"));
  QVERIFY(!cell.flags().testFlag(Qt::ItemIsEditable));
  view()->sortByColumn(MSG_MDL_CONTENTS_KIND, Qt::DescendingOrder);
  QTRY_COMPARE(model->index(0, MSG_MDL_CONTENTS_KIND).data().toString(),
               QCoreApplication::translate("MessagesModel", "Full page HTML"));
}

void TestArticleSorting::invalidSortingFallsBack_data() {
  QTest::addColumn<QByteArray>("state");
  QTest::newRow("malformed-json") << QByteArray("{");
  QTest::newRow("empty-object") << QByteArray("{}");
  QTest::newRow("empty-sorts") << QByteArray("{\"header_count\":19,\"sort_count\":0}");
  QTest::newRow("missing-column") << QByteArray("{\"header_count\":19,\"sort_count\":1,\"sort_0_order\":0}");
  QTest::newRow("missing-order") << QByteArray("{\"header_count\":19,\"sort_count\":1,\"sort_0_column\":6}");
  QTest::newRow("invalid-column")
    << QByteArray("{\"header_count\":19,\"sort_count\":1,\"sort_0_column\":99,\"sort_0_order\":0}");
  QTest::newRow("invalid-order")
    << QByteArray("{\"header_count\":19,\"sort_count\":1,\"sort_0_column\":6,\"sort_0_order\":7}");
}

void TestArticleSorting::invalidSortingFallsBack() {
  QFETCH(QByteArray, state);
  qApp->settings()->setValue(GROUP(GUI), GUI::MessageViewState, QString(state.toBase64()));
  viewer()->loadSize();
  QCOMPARE(sortStates(headerState(view())), defaultSort);
  QCOMPARE(view()->header()->sortIndicatorSection(), MSG_MDL_DCREATED_INDEX);
  QCOMPARE(view()->header()->sortIndicatorOrder(), Qt::DescendingOrder);
}

void TestArticleSorting::sortingValidationIsIndependentOfLayout() {
  auto state = headerState(view());
  const SortStates expected{{MSG_MDL_TITLE_INDEX, Qt::DescendingOrder},
    {MSG_MDL_ID_INDEX, Qt::AscendingOrder},
    {MSG_MDL_DCREATED_INDEX, Qt::DescendingOrder}};
  setSortStates(state,
                {{99, Qt::AscendingOrder},
                  {MSG_MDL_TITLE_INDEX, Qt::DescendingOrder},
                  {MSG_MDL_TITLE_INDEX, Qt::AscendingOrder},
                  {MSG_MDL_AUTHOR_INDEX, Qt::SortOrder(7)},
                  {MSG_MDL_ID_INDEX, Qt::AscendingOrder},
                  {MSG_MDL_DCREATED_INDEX, Qt::DescendingOrder},
                  {MSG_MDL_DRETRIEVED_INDEX, Qt::AscendingOrder}});
  state[QSL("header_count")] = 1;
  saveProfile(GUI::MessageViewState, state);
  viewer()->loadSize();
  QCOMPARE(sortStates(headerState(view())), expected);
  QVERIFY(view()->isColumnHidden(MSG_MDL_ID_INDEX));
}

void TestArticleSorting::feedSelectionUsesModelSorting() {
  const SortStates sorts{{MSG_MDL_DCREATED_INDEX, Qt::DescendingOrder},
    {MSG_MDL_TITLE_INDEX, Qt::AscendingOrder},
    {MSG_MDL_AUTHOR_INDEX, Qt::DescendingOrder}};
  auto state = headerState(view());
  setSortStates(state, sorts);
  saveProfile(GUI::MessageViewState, state);
  viewer()->loadSize();
  {
    const QSignalBlocker blocker(view()->header());
    view()->header()->setSortIndicator(MSG_MDL_AUTHOR_INDEX, Qt::DescendingOrder);
  }

  for (auto* feed : {m_first, m_second, m_first}) {
    loadItem(feed);
    QCOMPARE(sortStates(headerState(view())), sorts);
    QCOMPARE(view()->header()->sortIndicatorSection(), MSG_MDL_DCREATED_INDEX);
    QCOMPARE(view()->header()->sortIndicatorOrder(), Qt::DescendingOrder);
    QCOMPARE(articles(), QStringList({QSL("Alpha|Z"), QSL("Alpha|A"), QSL("Zulu|A"), QSL("Beta|B")}));
  }
}

void TestArticleSorting::hiddenSortingSurvivesVisibilityAndProfiles() {
  const SortStates sorts{{MSG_MDL_TITLE_INDEX, Qt::AscendingOrder}, {MSG_MDL_ID_INDEX, Qt::DescendingOrder}};
  auto state = headerState(view());
  setSortStates(state, sorts);
  state[QSL("header_%1_hidden").arg(MSG_MDL_TITLE_INDEX)] = true;
  saveProfile(GUI::MessageViewState, state);
  saveProfile(GUI::MessageViewStateFeed, state);
  viewer()->loadSize();
  loadItem(m_first);
  const auto sorted_articles = articles();

  for (bool hidden : {false, true}) {
    view()->setColumnHidden(MSG_MDL_TITLE_INDEX, hidden);
    QCOMPARE(sortStates(headerState(view())), sorts);
    QCOMPARE(articles(), sorted_articles);
  }

  QVERIFY(toggleProfiles(false));
  loadItem(m_folder);
  loadItem(m_second);
  QCOMPARE(sortStates(headerState(view())), sorts);
  QCOMPARE(articles(), sorted_articles);
  QVERIFY(view()->isColumnHidden(MSG_MDL_TITLE_INDEX));
  QVERIFY(view()->isColumnHidden(MSG_MDL_ID_INDEX));
  QCOMPARE(view()->header()->sortIndicatorSection(), MSG_MDL_TITLE_INDEX);
}

void TestArticleSorting::secondaryCtrlSortingKeepsPrimaryIndicator() {
  auto state = headerState(view());
  setSortStates(state, {{MSG_MDL_DCREATED_INDEX, Qt::DescendingOrder}});
  saveProfile(GUI::MessageViewState, state);
  viewer()->loadSize();
  QTest::keyPress(view(), Qt::Key_Control, Qt::ControlModifier);
  QVERIFY(QApplication::queryKeyboardModifiers().testFlag(Qt::ControlModifier));

  for (const auto order : {Qt::AscendingOrder, Qt::DescendingOrder, Qt::AscendingOrder}) {
    // With the arrow on the primary key, Qt starts a secondary header click at AscendingOrder.
    view()->header()->setSortIndicator(MSG_MDL_TITLE_INDEX, Qt::AscendingOrder);
    const SortStates expected{{MSG_MDL_DCREATED_INDEX, Qt::DescendingOrder}, {MSG_MDL_TITLE_INDEX, order}};
    QCOMPARE(sortStates(headerState(view())), expected);
    QCOMPARE(view()->header()->sortIndicatorSection(), MSG_MDL_DCREATED_INDEX);
    QCOMPARE(view()->header()->sortIndicatorOrder(), Qt::DescendingOrder);
  }

  QTest::keyRelease(view(), Qt::Key_Control);
}

bool TestArticleSorting::toggleProfiles(bool settings_dialog) {
  bool toggled = false;

  if (settings_dialog) {
    auto* action = m_window->findChild<QAction*>(QSL("m_actionSettings"));

    if (action == nullptr) {
      return false;
    }

    QTimer::singleShot(0, [&]() {
      auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());

      if (dialog != nullptr) {
        QMetaObject::invokeMethod(dialog, "openSettingsCategory", Qt::DirectConnection, Q_ARG(int, 4));
        auto* checkbox = dialog->findChild<QCheckBox*>(QSL("m_checkArticleListColumnProfiles"));

        if (checkbox != nullptr) {
          checkbox->setChecked(!checkbox->isChecked());
          toggled = QMetaObject::invokeMethod(dialog, "applySettings", Qt::DirectConnection);
        }

        dialog->done(QDialog::Rejected);
      }
    });
    action->trigger();
  }
  else {
    QTimer::singleShot(0, [&]() {
      auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());

      if (menu != nullptr) {
        for (auto* action : menu->actions()) {
          if (action->text() ==
              QCoreApplication::translate("MessagesView", "Use source-specific article list columns")) {
            action->trigger();
            toggled = true;
            break;
          }
        }

        menu->close();
      }
    });
    QMetaObject::invokeMethod(view()->header(),
                              "customContextMenuRequested",
                              Qt::DirectConnection,
                              Q_ARG(QPoint, QPoint(5, 5)));
  }

  return toggled;
}

void TestArticleSorting::profileToggleRefreshesArticles_data() {
  QTest::addColumn<bool>("settings_dialog");
  QTest::newRow("header-menu") << false;
  QTest::newRow("settings-dialog") << true;
}

void TestArticleSorting::profileToggleRefreshesArticles() {
  QFETCH(bool, settings_dialog);
  const SortStates common{{MSG_MDL_TITLE_INDEX, Qt::AscendingOrder}};
  const SortStates feeds{{MSG_MDL_TITLE_INDEX, Qt::DescendingOrder}};
  auto state = headerState(view());
  setSortStates(state, common);
  saveProfile(GUI::MessageViewState, state);
  setSortStates(state, feeds);
  saveProfile(GUI::MessageViewStateFeed, state);
  viewer()->loadSize();
  loadItem(m_first);
  const auto common_articles = articles();
  const QAbstractItemModel* model = view()->sourceModel();
  QSignalSpy resets(model, &QAbstractItemModel::modelReset);
  QVERIFY(toggleProfiles(settings_dialog));
  QCOMPARE(sortStates(headerState(view())), feeds);
  QCOMPARE(articles().first(), QSL("Zulu|A"));
  QCOMPARE(resets.count(), 1);
  QVERIFY(toggleProfiles(settings_dialog));
  QCOMPARE(sortStates(headerState(view())), common);
  QCOMPARE(articles(), common_articles);
  QCOMPARE(resets.count(), 2);
  const auto saved_common = QJsonDocument::fromJson(QByteArray::fromBase64(qApp->settings()
                                                                           ->value(GROUP(GUI), GUI::MessageViewState)
                                                                           .toString()
                                                                           .toLatin1()))
    .object();
  const auto saved_feeds =
    QJsonDocument::fromJson(QByteArray::fromBase64(qApp->settings()
                                                   ->value(GROUP(GUI), GUI::MessageViewStateFeed)
                                                   .toString()
                                                   .toLatin1()))
    .object();
  QCOMPARE(sortStates(saved_common), common);
  QCOMPARE(sortStates(saved_feeds), feeds);
}

void TestArticleSorting::nestedHeaderSignalBlockingIsPreserved() {
  const QSignalBlocker blocker(view()->header());
  QVERIFY(QMetaObject::invokeMethod(view(),
                                    "onSortIndicatorChanged",
                                    Qt::DirectConnection,
                                    Q_ARG(int, MSG_MDL_AUTHOR_INDEX),
                                    Q_ARG(Qt::SortOrder, Qt::AscendingOrder)));
  QVERIFY(view()->header()->signalsBlocked());
}

void TestArticleSorting::reopeningArticleMenuReleasesGeneratedSubmenus() {
  m_window->show();
  const auto hide_window = qScopeGuard([this]() {
    m_window->hide();
  });
  loadItem(m_first);

  auto* articles = view();
  const auto row = articles->model()->index(0, MSG_MDL_TITLE_INDEX);
  QVERIFY(row.isValid());
  articles->selectionModel()->select(row, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  articles->scrollTo(row);
  const auto position = articles->visualRect(row).center();
  QVERIFY(articles->viewport()->rect().contains(position));
  QCOMPARE(articles->indexAt(position), row);

  QPointer<QAction> shared_action = m_window->findChild<QAction*>(QSL("m_actionOpenSelectedMessagesInternally"));
  QVERIFY(!shared_action.isNull());
  const auto tools_title = QCoreApplication::translate("MessagesView", "Open with external tool");
  QList<QPointer<QObject> > first_menu_objects;

  for (int opening = 0; opening < 2; ++opening) {
    int submenu_count = 0;
    bool shared_action_visible = false;
    QTimer dismiss_popup;
    dismiss_popup.setSingleShot(true);
    connect(&dismiss_popup, &QTimer::timeout, this, [&]() {
      if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
        const auto submenus = menu->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly);
        submenu_count = submenus.size();
        shared_action_visible = menu->actions().contains(shared_action.data());

        if (opening == 0) {
          for (auto* submenu : submenus) {
            first_menu_objects.append(QPointer<QObject>(submenu));

            if (submenu->title() == tools_title && submenu->actions().size() == 1) {
              first_menu_objects.append(QPointer<QObject>(submenu->actions().constFirst()));
            }
          }
        }

        menu->close();
      }
    });
    dismiss_popup.start(0);
    QContextMenuEvent event(QContextMenuEvent::Mouse, position, articles->viewport()->mapToGlobal(position));
    QApplication::sendEvent(articles->viewport(), &event);
    QCOMPARE(submenu_count, 2);
    QVERIFY(shared_action_visible);
  }

  QCOMPARE(first_menu_objects.size(), 3);

  for (const auto& object : first_menu_objects) {
    QVERIFY(object.isNull());
  }
}

void TestArticleSorting::sortingSurvivesRestartWithoutSelectingFeed() {
  auto state = headerState(view());
  setSortStates(state, {{MSG_MDL_ID_INDEX, Qt::DescendingOrder}});
  state[QSL("header_%1_hidden").arg(MSG_MDL_ID_INDEX)] = true;
  saveProfile(GUI::MessageViewState, state);
  qApp->settings()->sync();
  const auto profile = QFileInfo(qApp->settings()->fileName()).absoluteDir().absoluteFilePath(QSL(".."));

  for (int restart = 0; restart < 2; ++restart) {
    QProcess process;
    process.start(QCoreApplication::applicationFilePath(), {QSL("--verify-sorting"), profile});
    QVERIFY(process.waitForFinished(30000));
    const QByteArray output = process.readAllStandardOutput() + process.readAllStandardError();
    QVERIFY2(process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0, output.constData());
  }
}

int main(int argc, char* argv[]) {
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
  }

  QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
  QTemporaryDir directory;

  if (!directory.isValid()) {
    return 1;
  }

  const bool verify_sorting = argc == 3 && QString::fromLocal8Bit(argv[1]) == QSL("--verify-sorting");
  const QString profile = verify_sorting ? QString::fromLocal8Bit(argv[2]) : directory.path();

  if (!verify_sorting) {
    prepareProfile(profile);
  }

  QStringList arguments{QString::fromLocal8Bit(argv[0]),
                        QSL("--data"),
                        profile,
                        QSL("--no-single-instance"),
                        QSL("--force-text-browser")};
  Application application(QSL("rssguard-article-sorting-test"), argc, argv, arguments);
  application.setQuitOnLastWindowClosed(false);
  application.setFeedReader(new FeedReader(&application));

  if (verify_sorting) {
    FormMain window;
    auto* viewer = window.tabWidget()->feedMessageViewer();
    auto* view = viewer->messagesView();

    if (sortStates(headerState(view)) != SortStates{{MSG_MDL_ID_INDEX, Qt::DescendingOrder}} ||
        !view->isColumnHidden(MSG_MDL_ID_INDEX)) {
      qWarning() << "Article sorting was lost on restart";
      return 2;
    }

    viewer->saveSize();
    application.settings()->sync();
    return 0;
  }

  TestArticleSorting tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "test_articlesorting.moc"
