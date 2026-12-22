// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef FEEDDOWNLOADER_H
#define FEEDDOWNLOADER_H

#include "core/message.h"
#include "exceptions/applicationexception.h"
#include "services/abstract/cacheforserviceroot.h"
#include "services/abstract/feed.h"

#include <atomic>
#include <exception>

#include <QException>
#include <QHash>
#include <QMutex>
#include <QObject>
#include <QPair>

class MessageFilter;
class QThreadPool;
class QTimer;

struct FeedUpdateRequest {
  Feed* feed = nullptr;
  ServiceRoot* account = nullptr;
  QHash<ServiceRoot::BagOfMessages, QStringList> stated_messages;
  QHash<QString, QStringList> tagged_messages;

  // The account refused to fetch the feed sooner (milliseconds since epoch).
  qint64 not_before = 0;
};

// Represents results of batch feed updates.
class FeedDownloadResults {
  public:
    const QSet<ServiceRoot*>& updatedAccounts() const;
    const QHash<Feed*, QString>& erroredFeeds() const;
    const QHash<Feed*, QList<Message> >& updatedFeeds() const;
    QString overview(int how_many_feeds) const;

    void appendUpdatedFeed(Feed* feed, const QList<Message>& updated_unread_msgs);
    void appendErroredFeed(Feed* feed, const QString& error);
    void clear(bool update_feed_list);
    bool updatesFeedListDuringFetching() const;

  private:
    QHash<Feed*, QList<Message> > m_updatedFeeds;
    QHash<Feed*, QString> m_erroredFeeds;
    QSet<ServiceRoot*> m_updatedAccounts;
    bool m_updateFeedListDuringFetching = false;
};

// This class offers means to "update" feeds and "special" categories.
// NOTE: This class is used within separate thread.
class FeedDownloader : public QObject {
  Q_OBJECT

  public:
    explicit FeedDownloader();
    virtual ~FeedDownloader();

    bool isUpdateRunning() const;
    bool isCacheSynchronizationRunning() const;

  public slots:
    void synchronizeAccountCaches(const QList<CacheForServiceRoot*>& caches, bool emit_signals);
    void updateFeeds(const QList<Feed*>& feeds);
    void stopRunningUpdate();

  signals:
    void cachesSynchronized();
    void stopRequestProcessed();
    void updateStarted();
    void updateFinished(FeedDownloadResults updated_feeds);
    void updateProgress(const Feed* feed, int current, int total);

  private:
    bool checkIfFeedOverloaded(Feed* feed);

    void skipFeedUpdateWithError(ServiceRoot* acc, Feed* feed, const ApplicationException& ex);
    bool updateOneFeed(ServiceRoot* acc,
                       Feed* feed,
                       const QHash<ServiceRoot::BagOfMessages, QStringList>& stated_messages,
                       const QHash<QString, QStringList>& tagged_messages);
    void finalizeUpdate();
    void removeDuplicateMessages(QList<Message>& messages);
    void removeTooOldMessages(Feed* feed, QList<Message>& msgs);

    QList<Feed*> scrambleFeedsWithSameHost(const QList<Feed*>& feeds) const;
    void updateThreadedFeed(const FeedUpdateRequest& fd);

    // Starts every waiting feed which has a free thread and whose account allows it now.
    // Feeds which must wait keep no thread, they are retried later. Runs in downloader's thread.
    void dispatchFeeds();
    void onFeedFinished(Feed* feed);
    QThreadPool* fetchPool() const;

  private:
    std::atomic<bool> m_isUpdateRunning;
    std::atomic<bool> m_isCacheSynchronizationRunning;
    std::atomic<bool> m_stopFetching;
    QMutex m_mutexDb;
    QMutex m_mutexResults;
    QMutex m_mutexOverloadedHosts;
    QHash<ServiceRoot*, std::exception_ptr> m_erroredAccounts;
    QList<FeedUpdateRequest> m_feeds = {};

    // Indices into m_feeds which were not started yet, in fetch order.
    QList<int> m_waitingFeeds;
    int m_runningFeeds = 0;
    std::atomic<int> m_finishedFeeds;
    QTimer* m_dispatchTimer;
    FeedDownloadResults m_results;
    QHash<QString, QDateTime> m_overloadedHosts;
};

#endif // FEEDDOWNLOADER_H
