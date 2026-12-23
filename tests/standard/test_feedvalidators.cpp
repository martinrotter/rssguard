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
    void calendarEventsPopulateArticles_data();
    void calendarEventsPopulateArticles();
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
