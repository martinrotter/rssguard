// For license of this file, see <project-root-folder>/LICENSE.md.

#include "database/databasefactory.h"
#include "database/databasequeries.h"
#include "database/databaseworker.h"
#include "exceptions/filteringexception.h"
#include "filtering/filteringsystem.h"
#include "miscellaneous/applicationpaths.h"
#include "miscellaneous/localization.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "miscellaneous/textfactory.h"
#include "services/abstract/feed.h"
#include "services/abstract/serviceroot.h"

#include <cstdlib>
#include <memory>

#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QMetaProperty>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

namespace {
  class TestServiceRoot : public ServiceRoot {
    public:
      TestServiceRoot()
        : ServiceRoot(false, nullptr) {
      }

      bool isSyncable() const override {
        return m_syncable;
      }

      void setSyncable(bool syncable) {
        m_syncable = syncable;
      }

      QString code() const override {
        return m_syncable ? QSL("filter-test") : QSL(SERVICE_CODE_STD_RSS);
      }

      QList<Message> obtainNewMessages(Feed*,
                                       const QHash<BagOfMessages, QStringList>&,
                                       const QHash<QString, QStringList>&) override {
        return {};
      }

    private:
      bool m_syncable = false;
  };

  void setScript(MessageFilter& filter, const QString& body) {
    filter.setName(QSL("Test filter"));
    filter.setScript(QSL("function filterMessage() { %1; return Msg.Accept; }").arg(body));
  }
} // namespace

class TestFiltering : public QObject {
  Q_OBJECT

  public:
    TestFiltering(DatabaseFactory& database, Settings& settings)
      : m_database(database), m_settings(settings), m_paths(&settings), m_localization(&settings) {
    }

  private slots:
    void initTestCase();
    void init();
    void cleanupTestCase();
    void filterActionRequiresAnExactNumber_data();
    void filterActionRequiresAnExactNumber();
    void ordinaryWritesDoNotRequestOverwrite();
    void writesArticleCustomData();
    void readsArticleJsonAsScriptObject();
    void writesArticleJsonAsScriptObject();
    void rejectsInvalidArticleJsonAssignments();
    void changingFetchedBodyOrUrlMarksItAdjusted();
    void overwriteSurvivesChainAndCanBeCancelled();
    void detachedLookupCannotOverwriteIncomingArticle();
    void exactDuplicateCheckReportsMatches();
    void winklerDuplicateCheckUsesCommonPrefix_data();
    void winklerDuplicateCheckUsesCommonPrefix();
    void winklerDuplicateCacheDropsPurgedArticles();
    void overwriteReachesDatabase_data();
    void overwriteReachesDatabase();
    void refreshKeepsRecycleBinState_data();
    void refreshKeepsRecycleBinState();
    void workflowsShareSavePolicy_data();
    void workflowsShareSavePolicy();
    void rejectedOverwriteDoesNotSave_data();
    void rejectedOverwriteDoesNotSave();

  private:
    Message message(const QString& id) const;
    Message storedMessage(int id) const;
    std::unique_ptr<FilteringSystem> system(FilteringSystem::FiteringUseCase mode =
                                            FilteringSystem::FiteringUseCase::NewArticles);

    DatabaseFactory& m_database;
    Settings& m_settings;
    ApplicationPaths m_paths;
    Localization m_localization;
    std::unique_ptr<TestServiceRoot> m_account;
    Feed* m_feed = nullptr;
};

void TestFiltering::initTestCase() {
  m_settings.setValue(GROUP(Messages), Messages::IgnoreContentsChanges, true);
  m_settings.setValue(GROUP(Messages), Messages::MarkUnreadOnUpdated, false);

  m_account = std::make_unique<TestServiceRoot>();
  m_account->setSortOrder(0);
  m_feed = new Feed(m_account.get());
  m_feed->setTitle(QSL("Filtering test feed"));
  m_feed->setCustomId(QSL("filtering-test-feed"));
  m_feed->setSortOrder(0);
  m_account->appendChild(m_feed);

  m_database.worker()->write([this](const QSqlDatabase& db) {
    DatabaseQueries::createOverwriteAccount(db, m_account.get());
    DatabaseQueries::createOverwriteFeed(db, m_feed, m_account->accountId(), NO_PARENT_CATEGORY);
  });
  QVERIFY(m_account->accountId() > 0);
  QVERIFY(m_feed->id() > 0);
}

void TestFiltering::cleanupTestCase() {
  m_account.reset();
  m_feed = nullptr;
}

void TestFiltering::init() {
  m_account->setSyncable(false);
  m_settings.setValue(GROUP(Messages), Messages::IgnoreContentsChanges, true);
  m_settings.setValue(GROUP(Messages), Messages::MarkUnreadOnUpdated, false);
}

Message TestFiltering::message(const QString& id) const {
  Message result;
  result.m_title = QSL("Article %1").arg(id);
  result.m_customId = id;
  result.m_url = QSL("https://example.com/%1").arg(id);
  result.m_author = QSL("Author");
  result.m_contents = QSL("Original body");
  result.m_created = QDateTime::fromMSecsSinceEpoch(1700000000000LL, Qt::UTC);
  result.m_retrieved = result.m_created;
  result.m_feedId = m_feed->id();
  result.m_accountId = m_account->accountId();
  result.m_enclosures.append(QSharedPointer<MessageEnclosure>::create(QSL("https://example.com/audio.mp3"),
                                                                      QSL("audio/mpeg")));
  return result;
}

Message TestFiltering::storedMessage(int id) const {
  return m_database.worker()->read<Message>([id](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.prepare(QSL("SELECT %1 FROM Messages WHERE id = :id;")
                  .arg(DatabaseQueries::messageTableAttributes().join(QSL(", "))));
    query.bindValue(QSL(":id"), id);
    query.exec();
    return query.next() ? Message::fromSqlQuery(query, {}) : Message();
  });
}

std::unique_ptr<FilteringSystem> TestFiltering::system(FilteringSystem::FiteringUseCase mode) {
  return std::make_unique<FilteringSystem>(mode,
                                           m_feed,
                                           m_account.get(),
                                           &m_paths,
                                           &m_database,
                                           nullptr,
                                           &m_localization,
                                           nullptr);
}

void TestFiltering::filterActionRequiresAnExactNumber_data() {
  using Action = FilterMessage::FilteringAction;
  QTest::addColumn<QString>("expression");
  QTest::addColumn<int>("expected");
  QTest::newRow("accept") << QSL("1") << int(Action::Accept);
  QTest::newRow("ignore") << QSL("2") << int(Action::Ignore);
  QTest::newRow("purge") << QSL("4") << int(Action::Purge);
  QTest::newRow("fraction") << QSL("4.5") << -1;
  QTest::newRow("positive-wrap") << QSL("4294967300") << -1;
  QTest::newRow("negative-wrap") << QSL("-4294967292") << -1;
  QTest::newRow("numeric-string") << QSL("'4'") << -1;
}

void TestFiltering::filterActionRequiresAnExactNumber() {
  QFETCH(QString, expression);
  QFETCH(int, expected);
  Message incoming = message(QSL("filter-action"));
  auto filtering = system(FilteringSystem::FiteringUseCase::ExistingArticles);
  filtering->setMessage(&incoming);
  MessageFilter filter;
  filter.setName(QSL("Test action"));
  filter.setScript(QSL("function filterMessage() { return %1; }").arg(expression));

  if (expected < 0) {
    QVERIFY_EXCEPTION_THROWN(filtering->filterMessage(filter), FilteringException);
  }
  else {
    QCOMPARE(int(filtering->filterMessage(filter)), expected);
  }
}

void TestFiltering::ordinaryWritesDoNotRequestOverwrite() {
  Message incoming = message(QSL("ordinary-writes"));
  auto filtering = system();
  filtering->setMessage(&incoming);
  MessageFilter filter;
  setScript(filter,
            QSL("msg.isRead = true; msg.isImportant = false; msg.isDeleted = true;"
                "msg.score = 20; msg.title = 'Changed'; msg.contents = 'Body';"
                "msg.enclosures[0].url = 'https://example.com/changed';"
                "msg.removeAllEnclosures(); msg.deassignAllLabels()"));
  QCOMPARE(filtering->filterMessage(filter), FilterMessage::FilteringAction::Accept);
  QVERIFY(incoming.m_isRead);
  QVERIFY(incoming.m_isDeleted);
  QVERIFY(!incoming.m_overwrite);
  QVERIFY(incoming.m_enclosures.isEmpty());
  const int property = FilterMessage::staticMetaObject.indexOfProperty("overwrite");
  QVERIFY(property >= 0);
  QVERIFY(FilterMessage::staticMetaObject.property(property).isWritable());
}

void TestFiltering::writesArticleCustomData() {
  const QString custom_id = QSL("filter-custom-data");
  const QJsonObject service_data{{QSL("service"), true}};
  QList<Message> batch{message(custom_id)};
  batch.first().setJsonData(service_data);
  DatabaseQueries::updateMessages(&m_database, &m_settings, batch, m_feed, false, false).throwIfFailed();
  const int id = batch.first().m_id;
  QVERIFY(id > 0);
  batch.first() = storedMessage(id);

  auto filtering = system(FilteringSystem::FiteringUseCase::ExistingArticles);
  filtering->setMessage(&batch.first());
  MessageFilter write, read, clear;
  const QString note = QSL("  Filter note\nSecond line  ");
  setScript(write, QSL("msg.customData = '  Filter note\\nSecond line  '"));
  QCOMPARE(filtering->filterMessage(write), FilterMessage::FilteringAction::Accept);
  QCOMPARE(batch.first().m_customData, note);
  auto report = DatabaseQueries::updateMessages(&m_database, &m_settings, batch, m_feed, false, false);
  report.throwIfFailed();
  QCOMPARE(report.count(MessageWriteOutcome::Updated), 1);
  QCOMPARE(storedMessage(id).m_customData, note);
  QCOMPARE(storedMessage(id).jsonData(), service_data);

  batch = {message(custom_id)};
  batch.first().m_title = QSL("Updated title");
  report = DatabaseQueries::updateMessages(&m_database, &m_settings, batch, m_feed, false, false);
  report.throwIfFailed();
  QCOMPARE(report.count(MessageWriteOutcome::Updated), 1);
  batch.first() = storedMessage(id);
  QCOMPARE(batch.first().m_customData, note);

  filtering->setMessage(&batch.first());
  setScript(read,
            QSL("if (msg.customData !== '  Filter note\\nSecond line  ') throw new Error('Expected the saved note')"));
  QCOMPARE(filtering->filterMessage(read), FilterMessage::FilteringAction::Accept);
  setScript(clear, QSL("msg.customData = ''"));
  QCOMPARE(filtering->filterMessage(clear), FilterMessage::FilteringAction::Accept);
  DatabaseQueries::updateMessages(&m_database, &m_settings, batch, m_feed, false, false).throwIfFailed();
  QVERIFY(storedMessage(id).m_customData.isEmpty());
  QCOMPARE(storedMessage(id).jsonData(), service_data);
}

void TestFiltering::readsArticleJsonAsScriptObject() {
  Message incoming = message(QSL("filter-json"));
  auto filtering = system(FilteringSystem::FiteringUseCase::ExistingArticles);
  filtering->setMessage(&incoming);
  MessageFilter empty, read, invalid;
  setScript(empty, QSL("if (Object.keys(msg.jsonData).length !== 0) throw new Error('Expected empty JSON')"));
  QCOMPARE(filtering->filterMessage(empty), FilterMessage::FilteringAction::Accept);

  const auto metadata = QJsonDocument::fromJson(R"({"event":{"values":[null,true,42,"label"]}})").object();
  QList<Message> batch{incoming};
  batch.first().setJsonData(metadata);
  DatabaseQueries::updateMessages(&m_database, &m_settings, batch, m_feed, false, false).throwIfFailed();
  incoming = storedMessage(batch.first().m_id);
  QVERIFY(incoming.m_id > 0);
  setScript(read,
            QSL("const values = msg.jsonData.event.values;"
                "if (!Array.isArray(values) || values[0] !== null || values[1] !== true ||"
                "    values[2] !== 42 || values[3] !== 'label') throw new Error('Wrong JSON values');"
                "values[1] = false;"
                "if (msg.jsonData.event.values[1] !== true) throw new Error('Expected a new snapshot')"));
  QCOMPARE(filtering->filterMessage(read), FilterMessage::FilteringAction::Accept);
  QCOMPARE(incoming.jsonData(), metadata);

  m_database.worker()->write([id = incoming.m_id](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.exec(QSL("UPDATE Messages SET json_data = '[' WHERE id = %1;").arg(id));
  });
  incoming = storedMessage(incoming.m_id);
  setScript(invalid, QSL("void msg.jsonData"));
  QVERIFY_EXCEPTION_THROWN(filtering->filterMessage(invalid), FilteringException);
}

void TestFiltering::writesArticleJsonAsScriptObject() {
  QList<Message> batch{message(QSL("filter-json-setter"))};
  batch.first().setJsonData({{QSL("old"), true}});
  DatabaseQueries::updateMessages(&m_database, &m_settings, batch, m_feed, false, false).throwIfFailed();
  const int id = batch.first().m_id;
  QVERIFY(id > 0);
  batch.first() = storedMessage(id);

  auto filtering = system(FilteringSystem::FiteringUseCase::ExistingArticles);
  filtering->setMessage(&batch.first());
  MessageFilter replace, clear;
  setScript(replace, QSL("msg.jsonData = { event: { values: [null, true, 42] } }"));
  QCOMPARE(filtering->filterMessage(replace), FilterMessage::FilteringAction::Accept);
  const auto expected = QJsonDocument::fromJson(R"({"event":{"values":[null,true,42]}})").object();
  QCOMPARE(batch.first().jsonData(), expected);

  auto report = DatabaseQueries::updateMessages(&m_database, &m_settings, batch, m_feed, false, false);
  report.throwIfFailed();
  QCOMPARE(report.count(MessageWriteOutcome::Updated), 1);
  QCOMPARE(storedMessage(id).jsonData(), expected);

  filtering->setMessage(&batch.first());
  setScript(clear, QSL("msg.jsonData = {}"));
  QCOMPARE(filtering->filterMessage(clear), FilterMessage::FilteringAction::Accept);
  report = DatabaseQueries::updateMessages(&m_database, &m_settings, batch, m_feed, false, false);
  report.throwIfFailed();
  QCOMPARE(report.count(MessageWriteOutcome::Updated), 1);
  QVERIFY(storedMessage(id).jsonData().isEmpty());
}

void TestFiltering::rejectsInvalidArticleJsonAssignments() {
  Message incoming = message(QSL("invalid-filter-json-setter"));
  const QJsonObject original{{QSL("old"), true}};
  incoming.setJsonData(original);
  auto filtering = system();
  filtering->setMessage(&incoming);
  MessageFilter array, text, cyclic;
  setScript(array, QSL("msg.jsonData = [1]"));
  setScript(text, QSL("msg.jsonData = '{\"old\": false}'"));
  setScript(cyclic, QSL("const data = {}; data.self = data; msg.jsonData = data"));

  for (const auto* filter : {&array, &text, &cyclic}) {
    QVERIFY_EXCEPTION_THROWN(filtering->filterMessage(*filter), FilteringException);
    QCOMPARE(incoming.jsonData(), original);
  }
}

void TestFiltering::changingFetchedBodyOrUrlMarksItAdjusted() {
  using Kind = Message::ContentsKind;
  Message incoming = message(QSL("fetched-contents"));
  incoming.setFetchedContents(QSL("Readable body"), ArticleFetchFormat::ReadableHtml);
  QCOMPARE(incoming.m_contentsKind, Kind::FetchedHtml);

  auto filtering = system();
  filtering->setMessage(&incoming);
  MessageFilter unchanged, replace_body, replace_url;
  setScript(unchanged, QSL("msg.contents = msg.contents; msg.url = msg.url"));
  setScript(replace_body, QSL("msg.contents = 'Replacement body'"));
  setScript(replace_url, QSL("msg.url = 'https://example.com/replacement'"));

  QCOMPARE(filtering->filterMessage(unchanged), FilterMessage::FilteringAction::Accept);
  QCOMPARE(incoming.m_contentsKind, Kind::FetchedHtml);
  QCOMPARE(filtering->filterMessage(replace_body), FilterMessage::FilteringAction::Accept);
  QCOMPARE(incoming.m_contentsKind, Kind::Adjusted);
  QCOMPARE(incoming.m_contents, QSL("Replacement body"));

  incoming.setFetchedContents(QSL("<html><body>Full page</body></html>"), ArticleFetchFormat::FullPageHtml);
  QCOMPARE(incoming.m_contentsKind, Kind::FetchedRaw);
  incoming.setFetchedContents(QSL("Plain text body"), ArticleFetchFormat::PlainText);
  QCOMPARE(incoming.m_contentsKind, Kind::FetchedText);
  QCOMPARE(filtering->filterMessage(replace_url), FilterMessage::FilteringAction::Accept);
  QCOMPARE(incoming.m_contentsKind, Kind::Adjusted);
  QCOMPARE(incoming.m_contents, QSL("Plain text body"));
}

void TestFiltering::overwriteSurvivesChainAndCanBeCancelled() {
  Message first = message(QSL("chain"));
  Message next = message(QSL("next"));
  auto filtering = system();
  MessageFilter enable, inspect, disable;
  setScript(enable, QSL("msg.overwrite = true"));
  setScript(inspect, QSL("if (!msg.overwrite) throw Error('Flag lost'); msg.isRead = true"));
  setScript(disable, QSL("msg.overwrite = false"));
  filtering->setMessage(&first);
  filtering->filterMessage(enable);
  filtering->filterMessage(inspect);
  QVERIFY(first.m_overwrite);
  filtering->filterMessage(disable);
  QVERIFY(!first.m_overwrite);
  filtering->filterMessage(enable);
  filtering->setMessage(nullptr);
  QVERIFY(first.m_overwrite);
  next.m_overwrite = true;
  filtering->setMessage(&next);
  QVERIFY(!next.m_overwrite);
  QVERIFY(first.m_overwrite);
}

void TestFiltering::detachedLookupCannotOverwriteIncomingArticle() {
  const QString id = QSL("detached");
  QList<Message> seed{message(id)};
  DatabaseQueries::updateMessages(&m_database, &m_settings, seed, m_feed, false, true);
  Message incoming = message(id);
  auto filtering = system();
  filtering->setMessage(&incoming);
  MessageFilter filter;
  setScript(filter,
            QSL("const previous = msg.getArticleFromDatabase(Msg.SameCustomId);"
                "if (previous === null) throw Error('Missing stored article');"
                "previous.overwrite = true; previous.isRead = true"));
  filtering->filterMessage(filter);
  QVERIFY(!incoming.m_overwrite);
  QVERIFY(!incoming.m_isRead);
  QVERIFY(!storedMessage(seed.first().m_id).m_isRead);
}

void TestFiltering::exactDuplicateCheckReportsMatches() {
  QList<Message> seed{message(QSL("duplicate-check-first")), message(QSL("duplicate-check-second"))};

  for (auto& article : seed) {
    article.m_author = QSL("Duplicate check author");
  }

  QVERIFY(DatabaseQueries::updateMessages(&m_database, &m_settings, seed, m_feed, false, true).succeeded());
  QVERIFY(seed.first().m_id > 0);

  Message existing = storedMessage(seed.first().m_id);
  existing.m_isImportant = true;
  auto filtering = system(FilteringSystem::FiteringUseCase::ExistingArticles);
  filtering->setMessage(&existing);
  MessageFilter filter;
  setScript(filter,
            QSL("msg.isRead = msg.isAlreadyInDatabase(Msg.SameAuthor);"
                "msg.isImportant = msg.isAlreadyInDatabase(Msg.SameCustomId)"));

  QCOMPARE(filtering->filterMessage(filter), FilterMessage::FilteringAction::Accept);
  QVERIFY(existing.m_isRead);
  QVERIFY(!existing.m_isImportant);
}

void TestFiltering::winklerDuplicateCheckUsesCommonPrefix_data() {
  QTest::addColumn<QString>("stored_title");
  QTest::addColumn<QString>("incoming_title");
  QTest::addColumn<double>("threshold");
  QTest::addColumn<bool>("expected_match");
  QTest::newRow("three-letter-prefix") << QSL("MARTHA") << QSL("MARHTA") << 0.045 << true;
  QTest::newRow("no-prefix") << QSL("YABCD") << QSL("XABCD") << 0.125 << false;
  QTest::newRow("four-letter-cap") << QSL("ABCDEFG") << QSL("ABCDEFH") << 0.05 << false;
}

void TestFiltering::winklerDuplicateCheckUsesCommonPrefix() {
  QFETCH(QString, stored_title);
  QFETCH(QString, incoming_title);
  QFETCH(double, threshold);
  QFETCH(bool, expected_match);

  QList<Message> seed{message(QSL("winkler-stored-") + stored_title)};
  seed.first().m_title = stored_title;
  DatabaseQueries::updateMessages(&m_database, &m_settings, seed, m_feed, false, true).throwIfFailed();

  Message incoming = message(QSL("winkler-incoming-") + incoming_title);
  incoming.m_title = incoming_title;
  auto filtering = system();
  filtering->setMessage(&incoming);
  MessageFilter filter;
  setScript(filter, QSL("msg.isRead = msg.isAlreadyInDatabaseWinkler(Msg.SameTitle, %1)").arg(threshold));
  QCOMPARE(filtering->filterMessage(filter), FilterMessage::FilteringAction::Accept);
  QCOMPARE(incoming.m_isRead, expected_match);
}

void TestFiltering::winklerDuplicateCacheDropsPurgedArticles() {
  QList<Message> seed{message(QSL("purge-cache-oldest")),
                      message(QSL("purge-cache-middle")),
                      message(QSL("purge-cache-newest"))};

  for (auto& article : seed) {
    article.m_title = QSL("Candidate for the purge cache test");
  }

  DatabaseQueries::updateMessages(&m_database, &m_settings, seed, m_feed, false, true).throwIfFailed();

  Message incoming = message(QSL("purge-cache-incoming"));
  incoming.m_title = seed.first().m_title;
  auto filtering = system(FilteringSystem::FiteringUseCase::ExistingArticles);
  filtering->setMessage(&incoming);
  MessageFilter filter;
  setScript(filter,
            QSL("const feed = msg.getArticleFromDatabaseWinkler(Msg.SameTitle, 0);"
                "const account = msg.getArticleFromDatabaseWinkler(Msg.SameTitle | Msg.AllFeedsSameAccount, 0);"
                "msg.customId = feed === null ? '' : feed.customId;"
                "msg.author = account === null ? '' : account.customId"));

  const auto matches = [&]() {
    filtering->filterMessage(filter);
    return qMakePair(incoming.m_customId, incoming.m_author);
  };
  const auto purge = [&](const Message& article) {
    m_database.worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::purgeMessage(db, article.m_id);
    });
    filtering->removeDuplicateCandidate(article.m_id);
  };

  const auto newest = qMakePair(seed.last().m_customId, seed.last().m_customId);
  QCOMPARE(matches(), newest);
  filtering->removeDuplicateCandidate(-1);
  purge(seed.at(1));
  QCOMPARE(matches(), newest);
  purge(seed.last());
  QCOMPARE(matches(), qMakePair(seed.first().m_customId, seed.first().m_customId));
  purge(seed.first());
  filtering->removeDuplicateCandidate(seed.first().m_id);
  QCOMPARE(matches(), qMakePair(QString(), QString()));
}

void TestFiltering::overwriteReachesDatabase_data() {
  QTest::addColumn<bool>("overwrite");
  QTest::addColumn<bool>("manual");
  QTest::addColumn<bool>("new_article");

  for (bool overwrite : {false, true}) {
    for (bool manual : {false, true}) {
      for (bool new_article : {false, true}) {
        if (manual && new_article) {
          continue;
        }

        QTest::newRow(qPrintable(QSL("overwrite%1-manual%2-new%3").arg(overwrite).arg(manual).arg(new_article)))
          << overwrite << manual << new_article;
      }
    }
  }
}

void TestFiltering::overwriteReachesDatabase() {
  QFETCH(bool, overwrite);
  QFETCH(bool, manual);
  QFETCH(bool, new_article);
  const QString id = QString::fromLatin1(QTest::currentDataTag());
  Message original = message(id);
  original.m_isImportant = true;
  QList<Message> seed{original};

  if (!new_article) {
    DatabaseQueries::updateMessages(&m_database, &m_settings, seed, m_feed, false, true);
  }

  QList<Message> incoming{manual ? storedMessage(seed.first().m_id) : message(id)};
  auto filtering =
    system(manual ? FilteringSystem::FiteringUseCase::ExistingArticles : FilteringSystem::FiteringUseCase::NewArticles);
  filtering->setMessage(&incoming.first());
  MessageFilter filter;
  setScript(filter,
            QSL("msg.isRead = true; msg.isImportant = false; msg.score = 9;"
                "msg.enclosures[0].mimeType = 'audio/ogg'; msg.overwrite = %1")
            .arg(overwrite ? QSL("true") : QSL("false")));
  QCOMPARE(filtering->filterMessage(filter), FilterMessage::FilteringAction::Accept);
  filtering->setMessage(nullptr);
  const auto updated = DatabaseQueries::updateMessages(&m_database, &m_settings, incoming, m_feed, false, false);
  const bool saved = new_article || overwrite;
  QCOMPARE(updated.m_all.size(), saved ? 1 : 0);
  const Message stored = storedMessage(incoming.first().m_id);
  QCOMPARE(stored.m_isRead, saved);
  QCOMPARE(stored.m_isImportant, !new_article && !overwrite);
  QCOMPARE(stored.m_score, saved ? 9.0 : 0.0);
  QCOMPARE(stored.m_enclosures.first()->mimeType(), saved ? QSL("audio/ogg") : QSL("audio/mpeg"));
  QVERIFY(!stored.m_overwrite);
}

void TestFiltering::refreshKeepsRecycleBinState_data() {
  QTest::addColumn<bool>("syncable");
  QTest::addColumn<bool>("title_changed");
  QTest::addColumn<QString>("script");
  QTest::addColumn<bool>("delete_during_update");
  QTest::addColumn<bool>("expected_deleted");

  QTest::newRow("ordinary-refresh") << false << true << QString() << false << true;
  QTest::newRow("unrelated-overwrite") << false << true << QSL("msg.overwrite = true") << false << true;
  QTest::newRow("explicit-restore") << false << true << QSL("msg.isDeleted = false") << false << false;
  QTest::newRow("forced-restore") << false << false << QSL("msg.isDeleted = false; msg.overwrite = true") << false
                                  << false;
  QTest::newRow("synced-refresh") << true << true << QString() << false << false;
  QTest::newRow("delete-during-update") << false << true << QString() << true << true;
}

void TestFiltering::refreshKeepsRecycleBinState() {
  QFETCH(bool, syncable);
  QFETCH(bool, title_changed);
  QFETCH(QString, script);
  QFETCH(bool, delete_during_update);
  QFETCH(bool, expected_deleted);
  m_account->setSyncable(syncable);

  const QString custom_id = QString::fromLatin1(QTest::currentDataTag());
  QList<Message> seed{message(custom_id)};
  DatabaseQueries::updateMessages(&m_database, &m_settings, seed, m_feed, false, true).throwIfFailed();
  const int id = seed.first().m_id;
  QVERIFY(id > 0);

  if (!delete_during_update) {
    m_database.worker()->write([id](const QSqlDatabase& db) {
      DatabaseQueries::deleteOrRestoreMessagesToFromBin(db, {QString::number(id)}, true);
    });
  }

  QList<Message> incoming{message(custom_id)};

  if (title_changed) {
    incoming.first().m_title = QSL("Revised title");
  }

  if (!script.isEmpty()) {
    auto filtering = system();
    filtering->setMessage(&incoming.first());
    MessageFilter filter;
    setScript(filter, script);
    QCOMPARE(filtering->filterMessage(filter), FilterMessage::FilteringAction::Accept);
    filtering->setMessage(nullptr);
  }

  const auto preview = DatabaseQueries::previewMessageUpdates(&m_database, &m_settings, incoming, m_feed);
  QCOMPARE(preview.size(), 1);
  QCOMPARE(preview.first().m_decision.m_action, MessageSaveAction::Update);
  QCOMPARE(preview.first().m_expectedStored.m_isDeleted, expected_deleted && !delete_during_update);

  if (delete_during_update) {
    m_database.worker()->write([id](const QSqlDatabase& db) {
      SqlQuery query(db);
      query.exec(QSL("CREATE TEMP TRIGGER trash_before_title_update BEFORE UPDATE OF title ON Messages "
                     "WHEN OLD.id = %1 BEGIN UPDATE Messages SET is_deleted = 1 WHERE id = OLD.id; END;")
                 .arg(id));
    });
  }

  const auto updated = DatabaseQueries::updateMessages(&m_database, &m_settings, incoming, m_feed, false, false);

  if (delete_during_update) {
    m_database.worker()->write([](const QSqlDatabase& db) {
      SqlQuery query(db);
      query.exec(QSL("DROP TRIGGER trash_before_title_update;"));
    });
  }

  QVERIFY2(updated.succeeded(), qPrintable(updated.m_error));
  QCOMPARE(updated.m_all.size(), 1);
  QCOMPARE(updated.m_all.first().m_id, id);
  QCOMPARE(updated.m_all.first().m_isDeleted, expected_deleted);
  QCOMPARE(updated.m_unread.size(), expected_deleted ? 0 : 1);
  const auto stored = storedMessage(id);
  QCOMPARE(stored.m_title, incoming.first().m_title);
  QCOMPARE(stored.m_isDeleted, expected_deleted);
}

void TestFiltering::workflowsShareSavePolicy_data() {
  QTest::addColumn<bool>("manual");
  QTest::addColumn<bool>("overwrite");
  QTest::addColumn<bool>("ignore_body");
  QTest::addColumn<bool>("mark_unread");
  QTest::addColumn<QString>("change");
  const QStringList changes{QSL("accept"), QSL("states"), QSL("body"), QSL("title-read"), QSL("body-read")};

  for (bool manual : {false, true}) {
    for (bool overwrite : {false, true}) {
      for (bool ignore_body : {false, true}) {
        for (bool mark_unread : {false, true}) {
          for (const QString& change : changes) {
            QTest::newRow(qPrintable(QSL("%1-manual%2-overwrite%3-ignore%4-mark%5")
                                     .arg(change)
                                     .arg(manual)
                                     .arg(overwrite)
                                     .arg(ignore_body)
                                     .arg(mark_unread)))
              << manual << overwrite << ignore_body << mark_unread << change;
          }
        }
      }
    }
  }
}

void TestFiltering::workflowsShareSavePolicy() {
  QFETCH(bool, manual);
  QFETCH(bool, overwrite);
  QFETCH(bool, ignore_body);
  QFETCH(bool, mark_unread);
  QFETCH(QString, change);
  m_settings.setValue(GROUP(Messages), Messages::IgnoreContentsChanges, ignore_body);
  m_settings.setValue(GROUP(Messages), Messages::MarkUnreadOnUpdated, mark_unread);

  const QString id = QSL("shared-policy-%1").arg(QString::fromLatin1(QTest::currentDataTag()));
  const Message original = message(id);
  QList<Message> seed{original};
  DatabaseQueries::updateMessages(&m_database, &m_settings, seed, m_feed, false, true);
  QList<Message> incoming{manual ? storedMessage(seed.first().m_id) : message(id)};
  auto filtering =
    system(manual ? FilteringSystem::FiteringUseCase::ExistingArticles : FilteringSystem::FiteringUseCase::NewArticles);
  filtering->setMessage(&incoming.first());

  const bool body_changed = change.startsWith(QL1S("body"));
  const bool title_changed = change == QL1S("title-read");
  const bool states_changed = change == QL1S("states") || change.endsWith(QL1S("-read"));
  QString script;

  if (body_changed) {
    script += QSL("msg.contents = 'Replacement body';");
  }

  if (title_changed) {
    script += QSL("msg.title = 'Replacement title';");
  }

  if (states_changed) {
    script += QSL("msg.isRead = true; msg.score = 17;");
  }

  script += QSL("msg.overwrite = %1;").arg(overwrite ? QSL("true") : QSL("false"));
  MessageFilter filter;
  setScript(filter, script);
  QCOMPARE(filtering->filterMessage(filter), FilterMessage::FilteringAction::Accept);
  filtering->setMessage(nullptr);

  // Both callers now enter persistence without workflow-specific overrides.
  const auto preview = DatabaseQueries::previewMessageUpdates(&m_database, &m_settings, incoming, m_feed);
  QCOMPARE(preview.size(), 1);
  const auto updated = DatabaseQueries::updateMessages(&m_database, &m_settings, incoming, m_feed, false, false);
  QVERIFY2(updated.succeeded(), qPrintable(updated.m_error));
  const bool saved = overwrite || title_changed || (body_changed && !ignore_body);
  QCOMPARE(preview.first().m_decision.m_action, saved ? MessageSaveAction::Update : MessageSaveAction::Skip);
  QCOMPARE(updated.m_all.size(), saved ? 1 : 0);
  QCOMPARE(incoming.first().m_id, seed.first().m_id);
  const Message stored = storedMessage(seed.first().m_id);
  QCOMPARE(stored.m_isRead, saved && states_changed && (overwrite || mark_unread));
  QCOMPARE(stored.m_score, saved && states_changed ? 17.0 : 0.0);
  QCOMPARE(stored.m_contents, saved && body_changed ? QSL("Replacement body") : original.m_contents);
  QCOMPARE(stored.m_title, saved && title_changed ? QSL("Replacement title") : original.m_title);
  QCOMPARE(preview.first().m_expectedStored.m_isRead, stored.m_isRead);
  QCOMPARE(preview.first().m_expectedStored.m_score, stored.m_score);
  QCOMPARE(preview.first().m_expectedStored.m_contents, stored.m_contents);
  QCOMPARE(preview.first().m_expectedStored.m_title, stored.m_title);
  QCOMPARE(updated.m_unread.size(), saved && !stored.m_isRead ? 1 : 0);
}

void TestFiltering::rejectedOverwriteDoesNotSave_data() {
  QTest::addColumn<QString>("decision");
  QTest::newRow("ignore") << QSL("Ignore");
  QTest::newRow("purge-during-fetch") << QSL("Purge");
}

void TestFiltering::rejectedOverwriteDoesNotSave() {
  QFETCH(QString, decision);
  const QString id = QSL("rejected-%1").arg(decision);
  QList<Message> seed{message(id)};
  DatabaseQueries::updateMessages(&m_database, &m_settings, seed, m_feed, false, true);
  QList<Message> incoming{message(id)};
  auto filtering = system();
  filtering->setMessage(&incoming.first());
  MessageFilter filter;
  filter.setName(id);
  filter.setScript(QSL("function filterMessage() { msg.isRead = true; msg.overwrite = true; return Msg.%1; }")
                   .arg(decision));
  const auto result = filtering->filterMessage(filter);
  QVERIFY(result != FilterMessage::FilteringAction::Accept);
  filtering->setMessage(nullptr);
  // FeedDownloader removes rejected articles before calling persistence.
  incoming.clear();
  QVERIFY(DatabaseQueries::updateMessages(&m_database, &m_settings, incoming, m_feed, false, false).m_all.isEmpty());
  QVERIFY(!storedMessage(seed.first().m_id).m_isRead);
}
int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  QTemporaryDir data_directory;

  if (!data_directory.isValid() || !QDir().mkpath(data_directory.filePath(QSL("config")))) {
    return EXIT_FAILURE;
  }

  QSettings::setDefaultFormat(QSettings::IniFormat);
  QCoreApplication::setApplicationName(QSL(APP_NAME));
  QCoreApplication::setApplicationVersion(QSL(APP_VERSION));
  QCoreApplication::setOrganizationDomain(QSL(APP_URL));
  int result;
  {
    Settings settings(data_directory.filePath(QSL("config/config.ini")),
                      QSettings::IniFormat,
                      SettingsProperties::SettingsType::Custom);
    TextFactory::initializeSecretEncryptionKey(settings.pathName());
    DatabaseFactory database(APP_DB_SQLITE_DRIVER, data_directory.path());
    QLoggingCategory::setFilterRules(QSL("*.debug=false"));
    TestFiltering test(database, settings);
    result = QTest::qExec(&test, argc, argv);
  }

  for (const QString& connection : QSqlDatabase::connectionNames()) {
    QSqlDatabase::removeDatabase(connection);
  }

  return result;
}

#include "test_filtering.moc"
