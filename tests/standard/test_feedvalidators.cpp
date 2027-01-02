// For license of this file, see <project-root-folder>/LICENSE.md.

#include "database/databasequeries.h"
#include "exceptions/applicationexception.h"
#include "filtering/messagefilter.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/mutex.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "services/abstract/serviceentrypoint.h"

#include <librssguard-standard/src/standardfeed.h>

#include <algorithm>
#include <functional>

#include <QAction>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QPluginLoader>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTest>
#include <QThreadPool>
#include <QTimer>

namespace {
  // Seed an account and feed, then reopen them through the real standard plugin.
  class SeedAccount : public ServiceRoot {
    public:
      QString code() const override {
        return QSL(SERVICE_CODE_STD_RSS);
      }
      QList<Message> obtainNewMessages(Feed*, const QHash<BagOfMessages, QStringList>&,
                                       const QHash<QString, QStringList>&) override {
        return {};
      }
  };
} // namespace

class TestFeedValidators : public QObject {
  Q_OBJECT

  private slots:
    void commitOnlyAfterSuccessfulStorage();
    void unchangedFeedDataAreNotProcessedAgain();
    void unchangedFeedDataAreNotStoredAgain();
    void changedProcessingSetupIsUsedForUnchangedFeed_data();
    void changedProcessingSetupIsUsedForUnchangedFeed();
    void changedProcessingSetupChangesStoredArticles();
    void unchangedLocalFileIsNotProcessedAgain();
    void calendarEventsPopulateArticles_data();
    void calendarEventsPopulateArticles();
    void calendarPropertiesWithParameters();
    void hostSpacingKeepsFetchThreadsFree();
    void cancelledMetadataFetchDoesNotWaitForHost();
};

void TestFeedValidators::commitOnlyAfterSuccessfulStorage() {
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  const QString source = QSL("http://127.0.0.1:%1/feed").arg(server.serverPort());
  QByteArray etag = "\"one\"";
  const QByteArray valid_body = "<rss version=\"2.0\"><channel><title>Test</title><item>"
    "<title>Article</title><guid>id-1</guid></item></channel></rss>";
  QByteArray body = valid_body;
  bool redirect_metadata = false;
  QList<QByteArray> requests;
  connect(&server, &QTcpServer::newConnection, this, [&]() {
    QTcpSocket* socket = server.nextPendingConnection();
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    connect(socket, &QTcpSocket::readyRead, socket, [&, socket, request = QByteArray()]() mutable {
      request += socket->readAll();

      if (!request.contains("\r\n\r\n")) {
        return;
      }

      if (redirect_metadata && request.startsWith("GET /feed HTTP/")) {
        socket->write(
          "HTTP/1.1 301 Moved Permanently\r\nLocation: /new-feed\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        socket->disconnectFromHost();
        return;
      }

      QByteArray validator;

      for (const QByteArray& line : request.split('\n')) {
        if (line.toLower().startsWith("if-none-match:")) {
          validator = line.mid(line.indexOf(':') + 1).trimmed();
        }
      }

      requests.append(validator);

      if (!etag.isEmpty() && validator == etag) {
        socket->write("HTTP/1.1 304 Not Modified\r\nConnection: close\r\n\r\n");
      }
      else {
        const QByteArray header = etag.isEmpty() ? QByteArray() : "ETag: " + etag + "\r\n";
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/rss+xml\r\n" + header +
                      "Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
      }

      socket->disconnectFromHost();
    });
  });

  QPluginLoader loader(QString::fromUtf8(TEST_STANDARD_PLUGIN));
  auto* plugin = qobject_cast<ServiceEntryPoint*>(loader.instance());
  QVERIFY2(plugin, qPrintable(loader.errorString()));
  SeedAccount seed;
  seed.setTitle(QSL("Validator account"));
  Feed seed_feed(&seed);
  seed_feed.setCustomId(QSL("feed"));
  seed_feed.setTitle(QSL("Validator test"));
  seed_feed.setSource(source);
  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::createOverwriteAccount(db, &seed);
    DatabaseQueries::createOverwriteFeed(db, &seed_feed, seed.accountId(), NO_PARENT_CATEGORY);
  });
  const auto roots = plugin->initializeSubtree();
  QCOMPARE(roots.size(), 1);
  std::unique_ptr<ServiceRoot> account(roots.first());
  account->start(false);
  QCOMPARE(account->getSubTreeFeeds().size(), 1);
  Feed* feed = account->getSubTreeFeeds().first();
  account->setNetworkProxy(QNetworkProxy::NoProxy);
  auto config = feed->customDatabaseData();
  config[QSL("type")] = int(StandardFeed::Type::Rss2X);
  config[QSL("use_account_proxy")] = true;
  config[QSL("encoding")] = QSL("UTF-8");
  feed->setCustomDatabaseData(config);

  const auto refresh = [&]() {
    QSignalSpy finished(qApp->feedReader(), &FeedReader::feedUpdatesFinished);
    QSignalSpy unlocked(qApp->feedUpdateLock(), &Mutex::unlocked);
    qApp->feedReader()->updateFeeds({feed}, true);
    return (!finished.isEmpty() || finished.wait(10000)) && (!unlocked.isEmpty() || unlocked.wait(10000));
  };
  const auto stored = [&]() {
    return qApp->database()->worker()->read<int>([](const QSqlDatabase& db) {
      SqlQuery query(db);
      query.exec(QSL("SELECT COUNT(*) FROM Messages;"));
      return query.next() ? query.value(0).toInt() : -1;
    });
  };
  qApp->database()->worker()->write([](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.exec(QSL("CREATE TEMP TRIGGER reject_feed_item BEFORE INSERT ON Messages "
                   "BEGIN SELECT RAISE(ABORT, 'controlled write failure'); END;"));
  });
  QVERIFY(refresh());
  QCOMPARE(feed->status(), Feed::Status::SqlError);
  QCOMPARE(stored(), 0);
  qApp->database()->worker()->write([](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.exec(QSL("DROP TRIGGER reject_feed_item;"));
  });
  QVERIFY(refresh());
  QCOMPARE(requests.last(), QByteArray());
  QCOMPARE(stored(), 1);

  // Both 304s omit the ETag. The client must keep sending the committed validator.
  QVERIFY(refresh());
  QVERIFY(refresh());
  QCOMPARE(requests, QList<QByteArray>({{}, {}, etag, etag}));

  const QByteArray previous_etag = etag;
  etag = "\"two\"";
  body = "<broken";
  QVERIFY(refresh());
  QCOMPARE(feed->status(), Feed::Status::ParsingError);
  QCOMPARE(requests.last(), previous_etag);
  body = valid_body;
  body.replace("id-1", "id-2");
  QVERIFY(refresh());
  QCOMPARE(requests.last(), previous_etag);
  QCOMPARE(stored(), 2);
  QVERIFY(refresh());
  QCOMPARE(requests.last(), etag);

  etag.clear();
  QVERIFY(refresh()); // A successful 200 without ETag clears the prior validator.
  QVERIFY(refresh());
  QCOMPARE(requests.last(), QByteArray());

  // Resetting a feed between retrieval and commit invalidates its pending validator.
  etag = "\"new\"";
  const auto pending = account->obtainNewMessagesForUpdate(feed, {}, {});
  QVERIFY(pending.afterMessagesStored);
  account->onDatabaseCleanup();
  pending.afterMessagesStored();
  QVERIFY(refresh());
  QCOMPARE(requests.last(), QByteArray());

  // Batch metadata refresh may replace a feed's source with the redirect target.
  redirect_metadata = true;
  QObject action_owner;
  const auto actions = account->feedContextActions({feed}, feed, action_owner);
  const QString metadata_title = QCoreApplication::translate("StandardServiceRoot", "Fetch metadata");
  const auto metadata = std::find_if(actions.cbegin(), actions.cend(), [&metadata_title](const QAction* action) {
    return action->text() == metadata_title;
  });
  QVERIFY(metadata != actions.cend());
  (*metadata)->trigger();
  QVERIFY(feed->source().endsWith(QL1S("/new-feed")));
  QVERIFY(refresh());
  QCOMPARE(requests.last(), QByteArray());
}

namespace {
  const QByteArray s_feedBody = "<rss version=\"2.0\"><channel><title>Test</title><item>"
    "<title>Article</title><guid>id-1</guid></item></channel></rss>";

  // Seeds an account with one feed and opens it through the real standard plugin.
  std::unique_ptr<ServiceRoot> openAccountWithFeed(const QString& title, const QString& source,
                                                   const QVariantHash& setup) {
    static QPluginLoader loader(QString::fromUtf8(TEST_STANDARD_PLUGIN));
    auto* plugin = qobject_cast<ServiceEntryPoint*>(loader.instance());

    if (plugin == nullptr) {
      return nullptr;
    }

    SeedAccount seed;
    seed.setTitle(title);
    Feed seed_feed(&seed);
    seed_feed.setCustomId(title);
    seed_feed.setTitle(title);
    seed_feed.setSource(source);
    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::createOverwriteAccount(db, &seed);
      DatabaseQueries::createOverwriteFeed(db, &seed_feed, seed.accountId(), NO_PARENT_CATEGORY);
    });

    std::unique_ptr<ServiceRoot> account;

    for (auto* root : plugin->initializeSubtree()) {
      if (root->accountId() == seed.accountId()) {
        account.reset(root);
      }
      else {
        delete root;
      }
    }

    if (!account) {
      return nullptr;
    }

    account->start(false);
    account->setNetworkProxy(QNetworkProxy::NoProxy);

    if (account->getSubTreeFeeds().size() != 1) {
      return nullptr;
    }

    Feed* feed = account->getSubTreeFeeds().first();
    auto config = feed->customDatabaseData();

    config[QSL("type")] = int(StandardFeed::Type::Rss2X);
    config[QSL("use_account_proxy")] = true;
    config[QSL("encoding")] = QSL("UTF-8");

    for (auto it = setup.cbegin(); it != setup.cend(); ++it) {
      config[it.key()] = it.value();
    }

    feed->setCustomDatabaseData(config);
    return account;
  }

  // Serves the given feed data and remembers the ETag which each request came with.
  void serveFeed(QTcpServer& server, const QByteArray& body, const QByteArray& etag, QList<QByteArray>& requests) {
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
      QTcpSocket* socket = server.nextPendingConnection();
      QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
      QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, request = QByteArray()]() mutable {
        request += socket->readAll();

        if (!request.contains("\r\n\r\n")) {
          return;
        }

        QByteArray validator;

        for (const QByteArray& line : request.split('\n')) {
          if (line.toLower().startsWith("if-none-match:")) {
            validator = line.mid(line.indexOf(':') + 1).trimmed();
          }
        }

        requests.append(validator);

        if (!etag.isEmpty() && validator == etag) {
          socket->write("HTTP/1.1 304 Not Modified\r\nConnection: close\r\n\r\n");
        }
        else {
          const QByteArray header = etag.isEmpty() ? QByteArray() : "ETag: " + etag + "\r\n";
          socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/rss+xml\r\n" + header +
                        "Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        }

        socket->disconnectFromHost();
      });
    });
  }

  // Number of articles which a fetch of the feed gives for processing, -1 if the fetch fails.
  // Articles count as stored only if that is asked for.
  int fetchedArticles(ServiceRoot* account, Feed* feed, bool articles_get_stored) {
    try {
      const auto fetched = account->obtainNewMessagesForUpdate(feed, {}, {});

      if (articles_get_stored && fetched.afterMessagesStored) {
        fetched.afterMessagesStored();
      }

      return int(fetched.messages.size());
    }
    catch (const ApplicationException&) {
      return -1;
    }
  }
} // namespace

void TestFeedValidators::unchangedFeedDataAreNotProcessedAgain() {
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  QByteArray body = s_feedBody;
  QByteArray etag;
  QList<QByteArray> requests;
  serveFeed(server, body, etag, requests);

  auto account = openAccountWithFeed(QSL("Unchanged data account"),
                                     QSL("http://127.0.0.1:%1/feed").arg(server.serverPort()),
                                     {});
  QVERIFY(account);
  Feed* feed = account->getSubTreeFeeds().first();

  // Data which were downloaded but whose articles were not stored are processed again.
  QCOMPARE(fetchedArticles(account.get(), feed, false), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, false), 1);

  // Once the articles are stored, the same data give nothing to process. They are still downloaded.
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
  QCOMPARE(requests, QList<QByteArray>({{}, {}, {}, {}, {}}));

  // Changed data are processed, even when the change is a single character.
  body.replace("id-1", "id-2");
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
  body.replace("<title>Article</title>", "<title>article</title>");
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);

  // Data which fail to be processed do not replace what is remembered.
  const QByteArray stored_body = body;

  body = "<broken";
  QCOMPARE(fetchedArticles(account.get(), feed, true), -1);
  body = stored_body;
  body.replace("id-2", "id-3");
  QCOMPARE(fetchedArticles(account.get(), feed, false), 1);
  body = stored_body;
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);

  // Cleanup of the database can remove articles, so everything is processed again after it.
  account->onDatabaseCleanup();
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);

  // A reset which comes between download and storing of articles wins.
  body.replace("id-2", "id-4");

  const auto pending = account->obtainNewMessagesForUpdate(feed, {}, {});

  QCOMPARE(pending.messages.size(), 1);
  QVERIFY(pending.afterMessagesStored);
  account->onDatabaseCleanup();
  pending.afterMessagesStored();
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);

  // Article filters see every article of the feed, so a new or changed filter gets the same data again.
  MessageFilter filter(7);

  filter.setScript(QSL("function filterMessage() { return Msg.Accept; }"));
  feed->appendMessageFilter(&filter);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
  filter.setScript(QSL("function filterMessage() { return Msg.Ignore; }"));
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
  filter.setSortOrder(3);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
  filter.setEnabled(false);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);

  // A switched off filter does nothing, removing it changes nothing.
  feed->removeMessageFilter(&filter);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);

  // Comments are downloaded from other addresses and change on their own, such feeds are always processed.
  auto config = feed->customDatabaseData();

  config[QSL("fetch_comments")] = true;
  feed->setCustomDatabaseData(config);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  config[QSL("fetch_comments")] = false;
  feed->setCustomDatabaseData(config);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);

  // A server which starts sending ETag with the same data: nothing to process, and the ETag is used next time.
  requests.clear();
  etag = "\"one\"";
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
  QCOMPARE(requests, QList<QByteArray>({{}, etag}));

  // A server which changes ETag but sends the same data.
  etag = "\"two\"";
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
  QCOMPARE(requests.mid(2), QList<QByteArray>({"\"one\"", etag}));

  // HTTP/304 keeps what is remembered about the data, the server may stop sending ETag later.
  etag.clear();
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
  QCOMPARE(requests.mid(4), QList<QByteArray>({"\"two\"", {}}));
  body.replace("id-4", "id-5");
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
}

void TestFeedValidators::unchangedFeedDataAreNotStoredAgain() {
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  QByteArray body = s_feedBody;
  QByteArray etag;
  QList<QByteArray> requests;
  serveFeed(server, body, etag, requests);

  auto account = openAccountWithFeed(QSL("Unchanged storage account"),
                                     QSL("http://127.0.0.1:%1/feed").arg(server.serverPort()),
                                     {});
  QVERIFY(account);
  Feed* feed = account->getSubTreeFeeds().first();

  const auto refresh = [&]() {
    QSignalSpy finished(qApp->feedReader(), &FeedReader::feedUpdatesFinished);
    QSignalSpy unlocked(qApp->feedUpdateLock(), &Mutex::unlocked);
    qApp->feedReader()->updateFeeds({feed}, true);
    return (!finished.isEmpty() || finished.wait(10000)) && (!unlocked.isEmpty() || unlocked.wait(10000));
  };
  const auto run_sql = [&](const QString& sql) {
    return qApp->database()->worker()->read<int>([&](const QSqlDatabase& db) {
      SqlQuery query(db);
      query.exec(sql.arg(feed->id()));
      return query.next() ? query.value(0).toInt() : -1;
    });
  };
  const auto stored = [&]() {
    return run_sql(QSL("SELECT COUNT(*) FROM Messages WHERE feed = %1;"));
  };

  // Articles which fail to be stored are processed again with the same data.
  qApp->database()->worker()->write([](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.exec(QSL("CREATE TEMP TRIGGER reject_feed_item BEFORE INSERT ON Messages "
                   "BEGIN SELECT RAISE(ABORT, 'controlled write failure'); END;"));
  });
  QVERIFY(refresh());
  QCOMPARE(feed->status(), Feed::Status::SqlError);
  QCOMPARE(stored(), 0);
  qApp->database()->worker()->write([](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.exec(QSL("DROP TRIGGER reject_feed_item;"));
  });
  QVERIFY(refresh());
  QCOMPARE(feed->status(), Feed::Status::Normal);
  QCOMPARE(stored(), 1);

  // The same data are downloaded but not processed: an article removed behind the back of the application stays away.
  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.exec(QSL("DELETE FROM Messages WHERE feed = %1;").arg(feed->id()));
  });
  QVERIFY(refresh());
  QCOMPARE(feed->status(), Feed::Status::Normal);
  QCOMPARE(stored(), 0);
  QCOMPARE(requests.size(), 3);

  // A feed which had an error and sends the same data again is working again.
  const QByteArray stored_body = body;

  body = "<broken";
  QVERIFY(refresh());
  QCOMPARE(feed->status(), Feed::Status::ParsingError);
  body = stored_body;
  QVERIFY(refresh());
  QCOMPARE(feed->status(), Feed::Status::Normal);
  QCOMPARE(stored(), 0);

  // Changed data bring the articles in.
  body.replace("</item>", "</item><item><title>Second</title><guid>id-2</guid></item>");
  QVERIFY(refresh());
  QCOMPARE(stored(), 2);
  QVERIFY(refresh());
  QCOMPARE(stored(), 2);
}

void TestFeedValidators::changedProcessingSetupIsUsedForUnchangedFeed_data() {
  QTest::addColumn<QByteArray>("etag");
  QTest::addColumn<bool>("fetch_comments");

  QTest::newRow("no ETag") << QByteArray() << false;
  QTest::newRow("ETag") << QByteArray("\"one\"") << false;
  QTest::newRow("ETag and comments") << QByteArray("\"one\"") << true;
}

void TestFeedValidators::changedProcessingSetupIsUsedForUnchangedFeed() {
  QFETCH(QByteArray, etag);
  QFETCH(bool, fetch_comments);

  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  QByteArray body = s_feedBody;
  QList<QByteArray> requests;
  serveFeed(server, body, etag, requests);

  auto account = openAccountWithFeed(QSL("Changed setup account %1").arg(QString::fromUtf8(QTest::currentDataTag())),
                                     QSL("http://127.0.0.1:%1/feed").arg(server.serverPort()),
                                     {{QSL("fetch_comments"), fetch_comments}});
  QVERIFY(account);
  Feed* feed = account->getSubTreeFeeds().first();
  Settings* settings = qApp->settings();
  const QStringList keys = {Messages::AvoidOldArticles,
                            Messages::DateTimeToAvoidArticle,
                            Messages::HoursToAvoidArticle,
                            Messages::LimitCountOfArticles,
                            Messages::LimitDoNotRemoveStarred,
                            Messages::LimitDoNotRemoveUnread,
                            Messages::FixupFutureArticleDateTimes,
                            Messages::IgnoreContentsChanges};
  const auto restore_settings = qScopeGuard([&]() {
    for (const QString& key : keys) {
      settings->remove(GROUP(Messages), key);
    }
  });
  const auto set = [&](const QString& key, const QVariant& value) {
    return [settings, key, value]() {
      settings->setValue(GROUP(Messages), key, value);
    };
  };

  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);

  MessageFilter filter(7);

  filter.setScript(QSL("function filterMessage() { return Msg.Accept; }"));

  struct Change {
    const char* name;
    std::function<void()> apply;
    bool matters;
  };

  const QList<Change> changes = {
    {"filter added", [&]() {
        feed->appendMessageFilter(&filter);
      }, true},
    {"filter script", [&]() {
        filter.setScript(QSL("function filterMessage() { return Msg.Ignore; }"));
      }, true},
    {"filter order", [&]() {
        filter.setSortOrder(3);
      }, true},
    {"filter name", [&]() {
        filter.setName(QSL("Renamed"));
      }, false},
    {"filter disabled", [&]() {
        filter.setEnabled(false);
      }, true},
    {"disabled filter removed", [&]() {
        feed->removeMessageFilter(&filter);
      }, false},
    {"hours while old articles are allowed", set(Messages::HoursToAvoidArticle, 5), false},
    {"old articles avoided", set(Messages::AvoidOldArticles, true), true},
    {"hours", set(Messages::HoursToAvoidArticle, 6), true},
    {"date", set(Messages::DateTimeToAvoidArticle, QDateTime::fromSecsSinceEpoch(1000000000)), true},
    {"old articles allowed", set(Messages::AvoidOldArticles, false), true},
    {"starred while there is no limit", set(Messages::LimitDoNotRemoveStarred, false), false},
    {"limit", set(Messages::LimitCountOfArticles, 10), true},
    {"limit raised", set(Messages::LimitCountOfArticles, 20), true},
    {"limit and starred", set(Messages::LimitDoNotRemoveStarred, true), true},
    {"limit and unread", set(Messages::LimitDoNotRemoveUnread, false), true},
    {"future dates", set(Messages::FixupFutureArticleDateTimes, true), true},
    {"content changes", set(Messages::IgnoreContentsChanges, false), true},
  };

  for (const Change& change : changes) {
    requests.clear();
    change.apply();

    const int first = fetchedArticles(account.get(), feed, true);
    const int second = fetchedArticles(account.get(), feed, true);

    // The server must not be asked whether the feed changed when everything has to be processed again.
    QVERIFY2(first == (change.matters ? 1 : 0), change.name);
    QVERIFY2(second == 0, change.name);
    QVERIFY2(requests == QList<QByteArray>({change.matters ? QByteArray() : etag, etag}), change.name);
  }

  // Articles which were not stored are processed again, with the changed setup too.
  filter.setEnabled(true);
  feed->appendMessageFilter(&filter);
  QCOMPARE(fetchedArticles(account.get(), feed, false), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);

  // A change which comes during the fetch is used by the next one.
  filter.setSortOrder(4);

  const auto pending = account->obtainNewMessagesForUpdate(feed, {}, {});

  QCOMPARE(pending.messages.size(), 1);
  QVERIFY(pending.afterMessagesStored);
  filter.setSortOrder(5);
  pending.afterMessagesStored();
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
  feed->removeMessageFilter(&filter);
}

void TestFeedValidators::changedProcessingSetupChangesStoredArticles() {
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  QByteArray body = s_feedBody;
  QByteArray etag = "\"one\"";
  QList<QByteArray> requests;

  body.replace("</guid>", "</guid><pubDate>Sun, 09 Sep 2001 01:46:40 GMT</pubDate>");
  serveFeed(server, body, etag, requests);

  auto account = openAccountWithFeed(QSL("Changed setup storage account"),
                                     QSL("http://127.0.0.1:%1/feed").arg(server.serverPort()),
                                     {});
  QVERIFY(account);
  Feed* feed = account->getSubTreeFeeds().first();
  Settings* settings = qApp->settings();
  const auto restore_settings = qScopeGuard([&]() {
    settings->remove(GROUP(Messages), Messages::AvoidOldArticles);
    settings->remove(GROUP(Messages), Messages::DateTimeToAvoidArticle);
  });
  const auto refresh = [&]() {
    QSignalSpy finished(qApp->feedReader(), &FeedReader::feedUpdatesFinished);
    QSignalSpy unlocked(qApp->feedUpdateLock(), &Mutex::unlocked);
    qApp->feedReader()->updateFeeds({feed}, true);
    return (!finished.isEmpty() || finished.wait(10000)) && (!unlocked.isEmpty() || unlocked.wait(10000)) &&
           feed->status() == Feed::Status::Normal;
  };
  const auto stored = [&]() {
    return qApp->database()->worker()->read<int>([&](const QSqlDatabase& db) {
      SqlQuery query(db);
      query.exec(QSL("SELECT COUNT(*) FROM Messages WHERE feed = %1;").arg(feed->id()));
      return query.next() ? query.value(0).toInt() : -1;
    });
  };

  // The article is too old, and then a filter does not want it.
  settings->setValue(GROUP(Messages), Messages::AvoidOldArticles, true);
  settings->setValue(GROUP(Messages),
                     Messages::DateTimeToAvoidArticle,
                     QDateTime::fromSecsSinceEpoch(1500000000, Qt::TimeSpec::UTC));
  QVERIFY(refresh());
  QCOMPARE(stored(), 0);

  MessageFilter filter(7);

  filter.setScript(QSL("function filterMessage() { return Msg.Ignore; }"));
  feed->appendMessageFilter(&filter);
  settings->setValue(GROUP(Messages), Messages::AvoidOldArticles, false);
  QVERIFY(refresh());
  QCOMPARE(stored(), 0);

  // Nothing changed, the server says the same.
  QVERIFY(refresh());
  QCOMPARE(stored(), 0);
  QCOMPARE(requests, QList<QByteArray>({{}, {}, etag}));

  // The changed filter wants the article, even though the feed on the server is still the same.
  filter.setScript(QSL("function filterMessage() { return Msg.Accept; }"));
  QVERIFY(refresh());
  QCOMPARE(stored(), 1);
  QVERIFY(refresh());
  QCOMPARE(stored(), 1);
  QCOMPARE(requests.mid(3), QList<QByteArray>({{}, etag}));
  feed->removeMessageFilter(&filter);
}

void TestFeedValidators::unchangedLocalFileIsNotProcessedAgain() {
  QTemporaryFile file;
  QVERIFY(file.open());
  QCOMPARE(file.write(s_feedBody), qint64(s_feedBody.size()));
  file.close();

  auto account = openAccountWithFeed(QSL("Unchanged file account"),
                                     file.fileName(),
                                     {{QSL("source_type"), int(StandardFeed::SourceType::LocalFile)}});
  QVERIFY(account);
  Feed* feed = account->getSubTreeFeeds().first();

  QCOMPARE(fetchedArticles(account.get(), feed, false), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);

  QByteArray changed = s_feedBody;

  changed.replace("id-1", "id-2");
  QVERIFY(file.open());
  QVERIFY(file.resize(0));
  QCOMPARE(file.write(changed), qint64(changed.size()));
  file.close();
  QCOMPARE(fetchedArticles(account.get(), feed, true), 1);
  QCOMPARE(fetchedArticles(account.get(), feed, true), 0);
}

void TestFeedValidators::calendarEventsPopulateArticles_data() {
  QTest::addColumn<QByteArray>("line_ending");
  QTest::addColumn<bool>("filter_assigned");
  QTest::newRow("CRLF") << QByteArray("\r\n") << true;
  QTest::newRow("LF") << QByteArray("\n") << true;
  QTest::newRow("LF, no article filter") << QByteArray("\n") << false;
}

void TestFeedValidators::calendarEventsPopulateArticles() {
  QFETCH(QByteArray, line_ending);
  QFETCH(bool, filter_assigned);
  QByteArray calendar =
    "BEGIN:VCALENDAR\n"
    "VERSION:2.0\n"
    "BEGIN:VEVENT\n"
    "UID:planning-1\n"
    "SUMMARY:Planning meeting\n"
    "URL:https://example.test/planning\n"
    "ORGANIZER:mailto:organizer@example.test\n"
    "DTSTART;VALUE=DATE:20251105\n"
    "DTEND;VALUE=DATE:20251106\n"
    "LOCATION:Meeting room\n"
    "DESCRIPTION:Review plans and\n"
    "  prepare the agenda\\nBudget\n"
    "\t planning\n"
    "END:VEVENT\n"
    "END:VCALENDAR\n";
  calendar.replace("\n", line_ending);
  QTemporaryFile file;
  QVERIFY(file.open());
  QCOMPARE(file.write(calendar), qint64(calendar.size()));
  file.close();

  QPluginLoader loader(QString::fromUtf8(TEST_STANDARD_PLUGIN));
  auto* plugin = qobject_cast<ServiceEntryPoint*>(loader.instance());
  QVERIFY2(plugin, qPrintable(loader.errorString()));
  SeedAccount seed;
  seed.setTitle(QSL("Calendar account"));
  Feed seed_feed(&seed);
  seed_feed.setCustomId(QSL("calendar-feed"));
  seed_feed.setTitle(QSL("Calendar feed"));
  seed_feed.setSource(file.fileName());
  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::createOverwriteAccount(db, &seed);
    DatabaseQueries::createOverwriteFeed(db, &seed_feed, seed.accountId(), NO_PARENT_CATEGORY);
  });

  std::unique_ptr<ServiceRoot> account;
  const auto roots = plugin->initializeSubtree();

  for (auto* root : roots) {
    if (root->accountId() == seed.accountId()) {
      account.reset(root);
    }
    else {
      delete root;
    }
  }

  QVERIFY(account);
  account->start(false);
  const auto feeds = account->getSubTreeFeeds();
  QCOMPARE(feeds.size(), 1);
  auto* feed = feeds.first();
  auto config = feed->customDatabaseData();
  config[QSL("source_type")] = int(StandardFeed::SourceType::LocalFile);
  config[QSL("type")] = int(StandardFeed::Type::iCalendar);
  config[QSL("encoding")] = QSL("UTF-8");
  feed->setCustomDatabaseData(config);

  // Raw contents of articles are only produced for article filters.
  MessageFilter filter;

  if (filter_assigned) {
    feed->appendMessageFilter(&filter);
  }

  QList<Message> messages;
  try {
    messages = account->obtainNewMessagesForUpdate(feed, {}, {}).messages;
  }
  catch (const ApplicationException& ex) {
    QFAIL(qPrintable(ex.message()));
  }
  QCOMPARE(messages.size(), 1);
  const auto& article = messages.first();
  QCOMPARE(article.m_customId, QSL("planning-1"));
  QCOMPARE(article.m_title, QSL("Planning meeting"));
  QCOMPARE(article.m_url, QSL("https://example.test/planning"));
  QCOMPARE(article.m_author, QSL("mailto:organizer@example.test"));
  QVERIFY(article.m_createdFromFeed);
  QCOMPARE(article.m_created.toLocalTime().date(), QDate(2025, 11, 5));
  QVERIFY(article.m_contents.contains(QSL("Meeting room")));
  QVERIFY(article.m_contents.contains(QSL("Review plans and prepare the agenda<br/>Budget planning")));
  QCOMPARE(article.m_rawContents.contains(QSL("DTSTART;VALUE=DATE")), filter_assigned);
  QCOMPARE(article.m_rawContents.isEmpty(), !filter_assigned);
}

void TestFeedValidators::calendarPropertiesWithParameters() {
  const QByteArray calendar =
    "BEGIN:VCALENDAR\r\n"
    "VERSION:2.0\r\n"
    "PRODID:Microsoft Exchange Server 2010\r\n"
    "BEGIN:VTIMEZONE\r\n"
    "TZID:W. Europe Standard Time\r\n"
    "BEGIN:STANDARD\r\n"
    "DTSTART:16010101T030000\r\n"
    "TZOFFSETFROM:+0200\r\n"
    "TZOFFSETTO:+0100\r\n"
    "END:STANDARD\r\n"
    "END:VTIMEZONE\r\n"
    "BEGIN:VTIMEZONE\r\n"
    "TZID:America/New_York\r\n"
    "END:VTIMEZONE\r\n"
    "BEGIN:VTIMEZONE\r\n"
    "TZID:Customized Time Zone\r\n"
    "END:VTIMEZONE\r\n"
    // Outlook, name of the time zone contains spaces.
    "BEGIN:VEVENT\r\n"
    "UID:outlook-1\r\n"
    "SUMMARY:Weekly meeting\r\n"
    "DTSTART;TZID=W. Europe Standard Time:20260702T140000\r\n"
    "DTEND;TZID=W. Europe Standard Time:20260702T150000\r\n"
    "LOCATION:Room 1\r\n"
    "END:VEVENT\r\n"
    // Google, more parameters and a line folded inside of them.
    "BEGIN:VEVENT\r\n"
    "DTSTART;VALUE=DATE-TIME;TZID=America/New_York:20260115T090000\r\n"
    "ORGANIZER;CN=\"Team: planning\":mailto:team@example.test\r\n"
    "UID:google-1\r\n"
    "ATTENDEE;CUTYPE=INDIVIDUAL;ROLE=REQ-PARTICIPANT;PARTSTAT=ACCEPTED;CN=Some One\r\n"
    " ;X-NUM-GUESTS=0:mailto:someone@example.test\r\n"
    "SUMMARY:Planning\r\n"
    "END:VEVENT\r\n"
    // Time zone which is not known, clock time is used as local time.
    "BEGIN:VEVENT\r\n"
    "UID;X-SOURCE=import:custom-1\r\n"
    "SUMMARY:Custom time zone\r\n"
    "DTSTART;TZID=\"Customized Time Zone\":20260702T140000\r\n"
    "END:VEVENT\r\n"
    "END:VCALENDAR\r\n";
  QTemporaryFile file;
  QVERIFY(file.open());
  QCOMPARE(file.write(calendar), qint64(calendar.size()));
  file.close();

  auto account = openAccountWithFeed(QSL("Calendar parameters account"),
                                     file.fileName(),
                                     {{QSL("source_type"), int(StandardFeed::SourceType::LocalFile)},
                                       {QSL("type"), int(StandardFeed::Type::iCalendar)}});
  QVERIFY(account);

  QList<Message> messages;
  try {
    messages = account->obtainNewMessagesForUpdate(account->getSubTreeFeeds().first(), {}, {}).messages;
  }
  catch (const ApplicationException& ex) {
    QFAIL(qPrintable(ex.message()));
  }
  QCOMPARE(messages.size(), 3);

  const auto& outlook = messages.at(0);
  QCOMPARE(outlook.m_customId, QSL("outlook-1"));
  QCOMPARE(outlook.m_title, QSL("Weekly meeting"));
  QVERIFY(outlook.m_createdFromFeed);
  QCOMPARE(outlook.m_created.toUTC().toString(Qt::DateFormat::ISODate), QSL("2026-07-02T12:00:00Z"));
  QVERIFY(outlook.m_contents.contains(QSL("Location: Room 1<br/>")));

  const auto& google = messages.at(1);
  QCOMPARE(google.m_customId, QSL("google-1"));
  QCOMPARE(google.m_title, QSL("Planning"));
  QCOMPARE(google.m_author, QSL("mailto:team@example.test"));
  QCOMPARE(google.m_created.toUTC().toString(Qt::DateFormat::ISODate), QSL("2026-01-15T14:00:00Z"));

  const auto& custom = messages.at(2);
  QCOMPARE(custom.m_customId, QSL("custom-1"));
  QCOMPARE(custom.m_title, QSL("Custom time zone"));
  QVERIFY(custom.m_createdFromFeed);
  QCOMPARE(custom.m_created.toLocalTime().toString(Qt::DateFormat::ISODate), QSL("2026-07-02T14:00:00"));
}

void TestFeedValidators::hostSpacingKeepsFetchThreadsFree() {
  const QByteArray body = "<rss version=\"2.0\"><channel><title>Test</title><item>"
    "<title>Article</title><guid>id-1</guid></item></channel></rss>";
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  QElapsedTimer clock;
  QList<qint64> requests;
  clock.start();
  connect(&server, &QTcpServer::newConnection, this, [&]() {
    QTcpSocket* socket = server.nextPendingConnection();
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    connect(socket, &QTcpSocket::readyRead, socket, [&, socket, request = QByteArray()]() mutable {
      request += socket->readAll();

      if (!request.contains("\r\n\r\n")) {
        return;
      }

      requests.append(clock.elapsed());
      socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/rss+xml\r\nContent-Length: " +
                    QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
      socket->disconnectFromHost();
    });
  });

  QTemporaryFile file;
  QVERIFY(file.open());
  QCOMPARE(file.write(body), qint64(body.size()));
  file.close();

  QPluginLoader loader(QString::fromUtf8(TEST_STANDARD_PLUGIN));
  auto* plugin = qobject_cast<ServiceEntryPoint*>(loader.instance());
  QVERIFY2(plugin, qPrintable(loader.errorString()));
  SeedAccount seed;
  seed.setTitle(QSL("Spacing account"));
  const QStringList sources = {QSL("http://127.0.0.1:%1/first").arg(server.serverPort()),
                               QSL("http://127.0.0.1:%1/second").arg(server.serverPort()),
                               file.fileName()};
  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::createOverwriteAccount(db, &seed);

    for (const QString& source : sources) {
      Feed seed_feed(&seed);
      seed_feed.setCustomId(source);
      seed_feed.setTitle(source);
      seed_feed.setSource(source);
      DatabaseQueries::createOverwriteFeed(db, &seed_feed, seed.accountId(), NO_PARENT_CATEGORY);
    }
  });

  std::unique_ptr<ServiceRoot> account;
  const auto roots = plugin->initializeSubtree();

  for (auto* root : roots) {
    if (root->accountId() == seed.accountId()) {
      account.reset(root);
    }
    else {
      delete root;
    }
  }

  QVERIFY(account);
  account->start(false);
  account->setNetworkProxy(QNetworkProxy::NoProxy);

  auto account_config = account->customDatabaseData();
  account_config[QSL("requests_spacing")] = 1;
  account->setCustomDatabaseData(account_config);

  QList<Feed*> web_feeds;
  Feed* file_feed = nullptr;
  const auto feeds = account->getSubTreeFeeds();
  QCOMPARE(feeds.size(), 3);

  for (Feed* feed : feeds) {
    const bool is_file = feed->source() == file.fileName();
    auto config = feed->customDatabaseData();
    config[QSL("source_type")] = int(is_file ? StandardFeed::SourceType::LocalFile : StandardFeed::SourceType::Url);
    config[QSL("type")] = int(StandardFeed::Type::Rss2X);
    config[QSL("use_account_proxy")] = true;
    config[QSL("encoding")] = QSL("UTF-8");
    feed->setCustomDatabaseData(config);

    if (is_file) {
      file_feed = feed;
    }
    else {
      web_feeds.append(feed);
    }
  }

  QVERIFY(file_feed);
  QCOMPARE(web_feeds.size(), 2);

  // The host slot is taken once, another feed of the host is told how long to wait.
  QCOMPARE(account->acquireFeedFetchSlot(web_feeds.at(0)), qint64(0));
  const qint64 wait = account->acquireFeedFetchSlot(web_feeds.at(1));
  QVERIFY2(wait > 0 && wait <= 1000, qPrintable(QString::number(wait)));
  QVERIFY(account->acquireFeedFetchSlot(web_feeds.at(0)) > 0);

  // Feeds which are not downloaded from a host never wait.
  QCOMPARE(account->acquireFeedFetchSlot(file_feed), qint64(0));
  QCOMPARE(account->acquireFeedFetchSlot(file_feed), qint64(0));
  QVERIFY(requests.isEmpty());

  // With one fetch thread, a feed sleeping for its host would hold the local feed back.
#if QT_VERSION_MAJOR > 5
  QThreadPool* pool = qApp->workHorsePool();
#else
  QThreadPool* pool = QThreadPool::globalInstance();
#endif
  const int previous_threads = pool->maxThreadCount();
  const auto restore_threads = qScopeGuard([&]() {
    pool->setMaxThreadCount(previous_threads);
  });
  pool->setMaxThreadCount(1);

  QList<const Feed*> finished_feeds;
  QList<qint64> finished_times;
  const auto progress = connect(qApp->feedReader(), &FeedReader::feedUpdatesProgress, this, [&](const Feed* feed) {
    finished_feeds.append(feed);
    finished_times.append(clock.elapsed());
  });
  const auto disconnect_progress = qScopeGuard([&]() {
    disconnect(progress);
  });
  QSignalSpy finished(qApp->feedReader(), &FeedReader::feedUpdatesFinished);
  QSignalSpy unlocked(qApp->feedUpdateLock(), &Mutex::unlocked);
  qApp->feedReader()->updateFeeds(feeds, true);
  QVERIFY(!finished.isEmpty() || finished.wait(15000));
  QVERIFY(!unlocked.isEmpty() || unlocked.wait(10000));

  for (Feed* feed : feeds) {
    QVERIFY2(feed->status() == Feed::Status::Normal, qPrintable(feed->statusString()));
  }

  // Requests to the host keep their distance, counted from the slot taken above.
  QCOMPARE(requests.size(), 2);
  QVERIFY2(requests.at(1) - requests.at(0) >= 950, qPrintable(QString::number(requests.at(1) - requests.at(0))));

  // The local feed did not wait for the host: it finished before the first request was even allowed.
  QCOMPARE(finished_feeds.size(), 3);
  QCOMPARE(finished_feeds.first(), file_feed);
  QVERIFY2(finished_times.first() < requests.at(0),
           qPrintable(QSL("%1 vs %2").arg(finished_times.first()).arg(requests.at(0))));
}

void TestFeedValidators::cancelledMetadataFetchDoesNotWaitForHost() {
  const QByteArray body = "<rss version=\"2.0\"><channel><title>Test</title><item>"
    "<title>Article</title><guid>id-1</guid></item></channel></rss>";
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  QSet<QByteArray> requested_feeds;
  connect(&server, &QTcpServer::newConnection, this, [&]() {
    QTcpSocket* socket = server.nextPendingConnection();
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    connect(socket, &QTcpSocket::readyRead, socket, [&, socket, request = QByteArray()]() mutable {
      request += socket->readAll();

      if (!request.contains("\r\n\r\n")) {
        return;
      }

      const QByteArray path = request.split(' ').value(1);

      if (path.startsWith("/feed-")) {
        requested_feeds.insert(path);
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/rss+xml\r\nContent-Length: " +
                      QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
      }
      else {
        // Icons and the like.
        socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
      }

      socket->disconnectFromHost();
    });
  });

  QPluginLoader loader(QString::fromUtf8(TEST_STANDARD_PLUGIN));
  auto* plugin = qobject_cast<ServiceEntryPoint*>(loader.instance());
  QVERIFY2(plugin, qPrintable(loader.errorString()));
  SeedAccount seed;
  seed.setTitle(QSL("Metadata spacing account"));
  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::createOverwriteAccount(db, &seed);

    for (int i = 0; i < 3; ++i) {
      Feed seed_feed(&seed);
      seed_feed.setCustomId(QSL("metadata-%1").arg(i));
      seed_feed.setTitle(seed_feed.customId());
      seed_feed.setSource(QSL("http://127.0.0.1:%1/feed-%2").arg(server.serverPort()).arg(i));
      DatabaseQueries::createOverwriteFeed(db, &seed_feed, seed.accountId(), NO_PARENT_CATEGORY);
    }
  });

  std::unique_ptr<ServiceRoot> account;
  const auto roots = plugin->initializeSubtree();

  for (auto* root : roots) {
    if (root->accountId() == seed.accountId()) {
      account.reset(root);
    }
    else {
      delete root;
    }
  }

  QVERIFY(account);
  account->start(false);
  account->setNetworkProxy(QNetworkProxy::NoProxy);

  // Far longer than the test may run.
  const qint64 spacing = 60;
  auto account_config = account->customDatabaseData();
  account_config[QSL("requests_spacing")] = spacing;
  account->setCustomDatabaseData(account_config);

  const auto feeds = account->getSubTreeFeeds();
  QList<RootItem*> selection;
  QCOMPARE(feeds.size(), 3);

  for (Feed* feed : feeds) {
    auto config = feed->customDatabaseData();
    config[QSL("type")] = int(StandardFeed::Type::Rss2X);
    config[QSL("use_account_proxy")] = true;
    config[QSL("encoding")] = QSL("UTF-8");
    feed->setCustomDatabaseData(config);
    selection.append(feed);
  }

  QObject action_owner;
  const auto actions = account->feedContextActions(selection, feeds.first(), action_owner);
  const QString metadata_title = QCoreApplication::translate("StandardServiceRoot", "Fetch metadata");
  const auto metadata = std::find_if(actions.cbegin(), actions.cend(), [&metadata_title](const QAction* action) {
    return action->text() == metadata_title;
  });
  QVERIFY(metadata != actions.cend());

  // One feed is fetched at once, the others wait for the host. Cancel the progress dialog then.
  bool cancel_clicked = false;
  QTimer cancel_timer;
  cancel_timer.setInterval(100);
  connect(&cancel_timer, &QTimer::timeout, this, [&]() {
    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());

    if (dialog == nullptr || requested_feeds.isEmpty()) {
      return;
    }

    for (auto* button : dialog->findChildren<QPushButton*>()) {
      if (button->isEnabled()) {
        cancel_timer.stop();
        cancel_clicked = true;
        button->click();
        return;
      }
    }
  });
  cancel_timer.start();

  QElapsedTimer clock;
  clock.start();
  (*metadata)->trigger();
  cancel_timer.stop();

  QVERIFY(cancel_clicked);
  QVERIFY2(clock.elapsed() < 10000, qPrintable(QString::number(clock.elapsed())));
  QCOMPARE(requested_feeds.size(), 1);

  // Cancelled feeds did not become errored.
  for (Feed* feed : feeds) {
    QVERIFY2(feed->status() != Feed::Status::OtherError, qPrintable(feed->statusString()));
  }

  // Slots of the cancelled feeds were given back and waiting works again.
  const qint64 wait = account->acquireFeedFetchSlot(feeds.first());
  QVERIFY2(wait > spacing * 1000 - 15000 && wait <= spacing * 1000, qPrintable(QString::number(wait)));
  QVERIFY(qApp->feedUpdateLock()->tryLock());
  qApp->feedUpdateLock()->unlock();
}

int main(int argc, char* argv[]) {
  QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
  QTemporaryDir directory;

  if (!directory.isValid()) {
    return 1;
  }

  const QString config = directory.path() + QDir::separator() + QSL(APP_CFG_PATH);
  QDir().mkpath(config);
  QSettings settings(config + QDir::separator() + QSL(APP_CFG_FILE), QSettings::IniFormat);
  settings.setValue(GROUP(General) + QSL("/") + General::ShowSplashScreen, false);
  settings.setValue(GROUP(General) + QSL("/") + General::UpdateOnStartup, false);
  settings.setValue(GROUP(Feeds) + QSL("/") + Feeds::FeedsUpdateOnStartup, false);
  settings.setValue(GROUP(GUI) + QSL("/") + GUI::UseToastNotifications, false);
  settings.sync();
  const QStringList arguments{QString::fromLocal8Bit(argv[0]), QSL("--data"), directory.path(),
                              QSL("--no-single-instance"), QSL("--force-text-browser")};
  Application application(QSL("rssguard-validator-test"), argc, argv, arguments);
  auto* reader = new FeedReader(&application);
  application.setFeedReader(reader);

  // A scheduled refresh consults the main window. This fixture drives every refresh explicitly.
  for (auto* timer : reader->findChildren<QTimer*>(QString(), Qt::FindDirectChildrenOnly)) {
    timer->stop();
  }

  QObject::disconnect(reader, nullptr, nullptr, nullptr); // No frontend notifications in this test.
  TestFeedValidators test;
  const int result = QTest::qExec(&test, argc, argv);
  reader->quit();
  return result;
}

#include "test_feedvalidators.moc"
