// For license of this file, see <project-root-folder>/LICENSE.md.

#include "database/databasequeries.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/mutex.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "services/abstract/feed.h"
#include "services/abstract/serviceroot.h"

#include <memory>

#include <QDir>
#include <QElapsedTimer>
#include <QMutex>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

namespace {
  const int FETCH_THREADS = 2;

  // Account which spaces fetches of feeds from the same host, like the standard account does.
  class SpacedAccount : public ServiceRoot {
    public:
      QString code() const override {
        return QSL("fetch-spacing-test");
      }

      qint64 acquireFeedFetchSlot(Feed* feed) override {
        QMutexLocker lck(&m_mutex);
        const QString host = QUrl(feed->source()).host();
        const qint64 spacing = m_spacing.value(host);

        ++m_slotRequests;

        if (spacing <= 0) {
          return 0;
        }

        const qint64 now = m_clock.elapsed();
        const auto taken = m_slots.value(host);

        if (!taken.isEmpty() && now - taken.constLast() < spacing) {
          return spacing - (now - taken.constLast());
        }

        m_slots[host].append(now);
        return 0;
      }

      QList<Message> obtainNewMessages(Feed* feed,
                                       const QHash<BagOfMessages, QStringList>&,
                                       const QHash<QString, QStringList>&) override {
        const QString host = QUrl(feed->source()).host();

        {
          QMutexLocker lck(&m_mutex);

          m_fetched.append(feed->customId());
          m_maxRunning = qMax(m_maxRunning, ++m_running);
        }

        if (host == m_blockingHost) {
          m_blocked.acquire();
        }

        QMutexLocker lck(&m_mutex);

        --m_running;
        return {};
      }

      QStringList fetched() {
        QMutexLocker lck(&m_mutex);
        return m_fetched;
      }

      QList<qint64> slotTimes(const QString& host) {
        QMutexLocker lck(&m_mutex);
        return m_slots.value(host);
      }

      void reset() {
        QMutexLocker lck(&m_mutex);

        m_spacing.clear();
        m_slots.clear();
        m_fetched.clear();
        m_blockingHost.clear();
        m_running = m_maxRunning = m_slotRequests = 0;
        m_clock.start();
      }

      QHash<QString, qint64> m_spacing;
      QString m_blockingHost;
      QSemaphore m_blocked;
      int m_maxRunning = 0;
      int m_slotRequests = 0;

    private:
      QMutex m_mutex;
      QElapsedTimer m_clock;
      QHash<QString, QList<qint64> > m_slots;
      QStringList m_fetched;
      int m_running = 0;
  };

  QThreadPool* fetchPool() {
#if QT_VERSION_MAJOR > 5
    return qApp->workHorsePool();
#else
    return QThreadPool::globalInstance();
#endif
  }
} // namespace

class TestFeedFetchSpacing : public QObject {
  Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void cleanup();
    void cleanupTestCase();
    void plainBatchFetchesEveryFeedOnce();
    void spacedHostDoesNotStallOtherHosts();
    void stopDropsWaitingFeeds();
    void stopWaitsOnlyForRunningFeeds();
    void nextBatchWorksAfterStop();
    void quitDoesNotWaitForSpacedFeeds();

  private:
    Feed* addFeed(const QString& host);
    QList<Feed*> addFeeds(const QString& host, int count);

    std::unique_ptr<SpacedAccount> m_account;
    std::unique_ptr<FeedReader> m_reader;
    QList<Feed*> m_feeds;
    int m_previousThreads = 0;
};

void TestFeedFetchSpacing::initTestCase() {
  qRegisterMetaType<const Feed*>("const Feed*");

  m_previousThreads = fetchPool()->maxThreadCount();
  fetchPool()->setMaxThreadCount(FETCH_THREADS);

  m_account.reset(new SpacedAccount());
  m_account->setTitle(QSL("Spacing account"));
  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::createOverwriteAccount(db, m_account.get());
  });
}

void TestFeedFetchSpacing::init() {
  m_account->reset();
  m_reader.reset(new FeedReader(qApp));

  // Scheduled fetching would interfere, every batch here is started explicitly.
  for (auto* timer : m_reader->findChildren<QTimer*>(QString(), Qt::FindDirectChildrenOnly)) {
    timer->stop();
  }
}

void TestFeedFetchSpacing::cleanup() {
  // Unblock fetches of a failed test so that quitting cannot hang.
  m_account->m_blocked.release(100);
  m_reader->quit();
  m_reader.reset();
  m_account->m_blocked.tryAcquire(m_account->m_blocked.available());

  // A failed test must not leave the lock taken for the next one.
  QVERIFY(qApp->feedUpdateLock()->tryLock());
  qApp->feedUpdateLock()->unlock();
}

void TestFeedFetchSpacing::cleanupTestCase() {
  fetchPool()->setMaxThreadCount(m_previousThreads);
}

Feed* TestFeedFetchSpacing::addFeed(const QString& host) {
  auto* feed = new Feed(m_account.get());

  feed->setCustomId(QSL("%1-%2").arg(host).arg(m_feeds.size()));
  feed->setTitle(feed->customId());
  feed->setSource(QSL("https://%1/feed-%2.xml").arg(host).arg(m_feeds.size()));
  m_account->appendChild(feed);
  m_feeds.append(feed);
  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::createOverwriteFeed(db, feed, m_account->accountId(), NO_PARENT_CATEGORY);
  });

  return feed;
}

QList<Feed*> TestFeedFetchSpacing::addFeeds(const QString& host, int count) {
  QList<Feed*> feeds;

  for (int i = 0; i < count; ++i) {
    feeds.append(addFeed(host));
  }

  return feeds;
}

void TestFeedFetchSpacing::plainBatchFetchesEveryFeedOnce() {
  const QList<Feed*> feeds = addFeeds(QSL("a.test"), 20) + addFeeds(QSL("b.test"), 20) + addFeeds(QSL("c.test"), 1);
  QSignalSpy progress(m_reader.get(), &FeedReader::feedUpdatesProgress);
  QSignalSpy finished(m_reader.get(), &FeedReader::feedUpdatesFinished);
  QSet<const Feed*> reported;

  // Read the feed directly, QVariant cannot hold it without a declared metatype on Qt 5.
  connect(m_reader.get(), &FeedReader::feedUpdatesProgress, this, [&reported](const Feed* feed) {
    reported.insert(feed);
  });

  m_reader->updateFeeds(feeds);
  QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 20000);

  QStringList fetched = m_account->fetched();
  QStringList expected;

  for (Feed* feed : feeds) {
    expected.append(feed->customId());
    QCOMPARE(feed->status(), Feed::Status::Normal);
  }

  fetched.sort();
  expected.sort();
  QCOMPARE(fetched, expected);
  QVERIFY(m_account->m_maxRunning <= FETCH_THREADS);

  // Each feed is asked for its slot once, there is nothing to wait for.
  QCOMPARE(m_account->m_slotRequests, int(feeds.size()));
  QCOMPARE(progress.size(), int(feeds.size()));

  for (int i = 0; i < progress.size(); ++i) {
    QCOMPARE(progress.at(i).at(1).toInt(), i + 1);
    QCOMPARE(progress.at(i).at(2).toInt(), int(feeds.size()));
  }

  QCOMPARE(reported.size(), int(feeds.size()));
}

void TestFeedFetchSpacing::spacedHostDoesNotStallOtherHosts() {
  const qint64 spacing = 400;
  const QList<Feed*> slow = addFeeds(QSL("slow.test"), 4);
  const QList<Feed*> fast = addFeeds(QSL("fast.test"), 10);

  m_account->m_spacing.insert(QSL("slow.test"), spacing);

  QSignalSpy progress(m_reader.get(), &FeedReader::feedUpdatesProgress);
  QSignalSpy finished(m_reader.get(), &FeedReader::feedUpdatesFinished);
  QElapsedTimer timer;

  timer.start();

  // There are more spaced feeds than threads, so sleeping threads would stall the other host.
  m_reader->updateFeeds(slow + fast);
  QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 20000);

  const qint64 elapsed = timer.elapsed();
  const QStringList fetched = m_account->fetched();

  QCOMPARE(fetched.size(), 14);
  QCOMPARE(progress.size(), 14);
  QCOMPARE(progress.constLast().at(1).toInt(), 14);

  // Every feed of the other host is fetched before the second spaced feed gets its turn.
  int slow_seen = 0;
  int fast_seen_before_second_slow = 0;

  for (const QString& id : fetched) {
    if (id.startsWith(QSL("slow.test"))) {
      ++slow_seen;
    }
    else if (slow_seen < 2) {
      ++fast_seen_before_second_slow;
    }
  }

  QCOMPARE(slow_seen, 4);
  QCOMPARE(fast_seen_before_second_slow, 10);

  // The spacing itself is still honored.
  const QList<qint64> taken = m_account->slotTimes(QSL("slow.test"));

  QCOMPARE(taken.size(), 4);

  for (int i = 1; i < taken.size(); ++i) {
    QVERIFY2(taken.at(i) - taken.at(i - 1) >= spacing,
             qPrintable(QSL("slots %1 and %2").arg(taken.at(i - 1)).arg(taken.at(i))));

    // And waiting feeds are picked up soon after their slot comes.
    QVERIFY2(taken.at(i) - taken.at(i - 1) < spacing + 1000,
             qPrintable(QSL("slots %1 and %2").arg(taken.at(i - 1)).arg(taken.at(i))));
  }

  QVERIFY(elapsed >= 3 * spacing);
  QVERIFY(m_account->m_maxRunning <= FETCH_THREADS);

  for (Feed* feed : slow + fast) {
    QCOMPARE(feed->status(), Feed::Status::Normal);
  }
}

void TestFeedFetchSpacing::stopDropsWaitingFeeds() {
  const QList<Feed*> slow = addFeeds(QSL("slow.test"), 5);

  // Far longer than the test may run.
  m_account->m_spacing.insert(QSL("slow.test"), 120000);

  QSignalSpy progress(m_reader.get(), &FeedReader::feedUpdatesProgress);
  QSignalSpy finished(m_reader.get(), &FeedReader::feedUpdatesFinished);

  m_reader->updateFeeds(slow);
  QTRY_COMPARE_WITH_TIMEOUT(progress.size(), 1, 10000);
  QTest::qWait(300);
  QCOMPARE(m_account->fetched().size(), 1);
  QVERIFY(finished.isEmpty());
  QVERIFY(m_reader->isFeedUpdateRunning());

  QElapsedTimer timer;

  timer.start();
  m_reader->stopRunningFeedUpdate();
  QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);
  QVERIFY2(timer.elapsed() < 3000, qPrintable(QString::number(timer.elapsed())));

  // Waiting feeds were given up and nothing fetches them later.
  QTest::qWait(300);
  QCOMPARE(m_account->fetched().size(), 1);
  QCOMPARE(progress.size(), 5);
  QCOMPARE(progress.constLast().at(1).toInt(), 5);
  QVERIFY(!m_reader->isFeedUpdateRunning());
  QVERIFY(qApp->feedUpdateLock()->tryLock());
  qApp->feedUpdateLock()->unlock();
}

void TestFeedFetchSpacing::stopWaitsOnlyForRunningFeeds() {
  const QList<Feed*> blocking = addFeeds(QSL("blocking.test"), 1);
  const QList<Feed*> slow = addFeeds(QSL("slow.test"), 4);

  m_account->m_blockingHost = QSL("blocking.test");
  m_account->m_spacing.insert(QSL("slow.test"), 120000);

  QSignalSpy finished(m_reader.get(), &FeedReader::feedUpdatesFinished);

  m_reader->updateFeeds(blocking + slow);

  // One feed hangs in its download, one spaced feed went through, three wait.
  QTRY_COMPARE_WITH_TIMEOUT(m_account->fetched().size(), 2, 10000);
  m_reader->stopRunningFeedUpdate();
  QTest::qWait(500);
  QVERIFY(finished.isEmpty());

  m_account->m_blocked.release();
  QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);
  QCOMPARE(m_account->fetched().size(), 2);
}

void TestFeedFetchSpacing::nextBatchWorksAfterStop() {
  const QList<Feed*> slow = addFeeds(QSL("slow.test"), 3);

  m_account->m_spacing.insert(QSL("slow.test"), 120000);

  QSignalSpy finished(m_reader.get(), &FeedReader::feedUpdatesFinished);

  m_reader->updateFeeds(slow);
  QTRY_COMPARE_WITH_TIMEOUT(m_account->fetched().size(), 1, 10000);
  m_reader->stopRunningFeedUpdate();
  QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 5000);

  // The stopped batch leaves no state behind.
  m_account->reset();

  QSignalSpy progress(m_reader.get(), &FeedReader::feedUpdatesProgress);

  m_reader->updateFeeds(slow);
  QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 10000);
  QCOMPARE(m_account->fetched().size(), 3);
  QCOMPARE(progress.size(), 3);
  QCOMPARE(progress.constLast().at(1).toInt(), 3);
  QCOMPARE(progress.constLast().at(2).toInt(), 3);
}

void TestFeedFetchSpacing::quitDoesNotWaitForSpacedFeeds() {
  const QList<Feed*> slow = addFeeds(QSL("slow.test"), 6);

  m_account->m_spacing.insert(QSL("slow.test"), 120000);
  m_reader->updateFeeds(slow);
  QTRY_COMPARE_WITH_TIMEOUT(m_account->fetched().size(), 1, 10000);

  QElapsedTimer timer;

  timer.start();
  m_reader->quit();
  QVERIFY2(timer.elapsed() < 3000, qPrintable(QString::number(timer.elapsed())));
  QCOMPARE(m_account->fetched().size(), 1);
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

  const QStringList arguments{QString::fromLocal8Bit(argv[0]),
                              QSL("--data"),
                              directory.path(),
                              QSL("--no-single-instance"),
                              QSL("--force-text-browser")};
  Application application(QSL("rssguard-fetch-spacing-test"), argc, argv, arguments);

  application.setQuitOnLastWindowClosed(false);

  TestFeedFetchSpacing tests;

  return QTest::qExec(&tests, argc, argv);
}

#include "test_feedfetchspacing.moc"
