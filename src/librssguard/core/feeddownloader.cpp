// For license of this file, see <project-root-folder>/LICENSE.md.

#include "core/feeddownloader.h"

#include "database/databasefactory.h"
#include "database/databasequeries.h"
#include "definitions/definitions.h"
#include "exceptions/feedfetchexception.h"
#include "exceptions/filteringexception.h"
#include "exceptions/sqlexception.h"
#include "filtering/filteringsystem.h"
#include "filtering/messagefilter.h"
#include "miscellaneous/application.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "miscellaneous/thread.h"
#include "network-web/networkfactory.h"
#include "qtlinq/qtlinq.h"
#include "services/abstract/cacheforserviceroot.h"
#include "services/abstract/feed.h"
#include "services/abstract/labelsnode.h"

#include <algorithm>
#include <utility>

#include <QBitArray>
#include <QDebug>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QString>
#include <QThreadPool>
#include <QTimer>

FeedDownloader::FeedDownloader()
  : QObject(), m_isUpdateRunning(false), m_isCacheSynchronizationRunning(false), m_stopFetching(false),
  m_finishedFeeds(0), m_dispatchTimer(new QTimer(this)) {
  qRegisterMetaType<FeedDownloadResults>("FeedDownloadResults");

  m_dispatchTimer->setSingleShot(true);
  connect(m_dispatchTimer, &QTimer::timeout, this, &FeedDownloader::dispatchFeeds);
}

FeedDownloader::~FeedDownloader() {
  qDebugNN << LOGSEC_FEEDDOWNLOADER << "Destroying FeedDownloader instance.";
}

bool FeedDownloader::isUpdateRunning() const {
  return m_isUpdateRunning;
}

void FeedDownloader::synchronizeAccountCaches(const QList<CacheForServiceRoot*>& caches, bool emit_signals) {
  m_isCacheSynchronizationRunning = true;

  for (CacheForServiceRoot* cache : caches) {
    qDebugNN << LOGSEC_FEEDDOWNLOADER << "Synchronizing cache back to server on thread"
             << QUOTE_W_SPACE_DOT(getThreadID());
    cache->saveAllCachedData();

    if (m_stopFetching) {
      qWarningNN << LOGSEC_FEEDDOWNLOADER << "Aborting cache synchronization.";
      break;
    }
  }

  m_isCacheSynchronizationRunning = false;
  qDebugNN << LOGSEC_FEEDDOWNLOADER << "All caches synchronized.";

  if (emit_signals) {
    emit cachesSynchronized();
  }

  if (m_stopFetching && !m_isUpdateRunning) {
    emit stopRequestProcessed();
  }
}

void FeedDownloader::updateFeeds(const QList<Feed*>& feeds) {
  m_isUpdateRunning = !feeds.isEmpty();
  m_erroredAccounts.clear();
  {
    QMutexLocker lck(&m_mutexResults);
    // Refreshing the tree and counts for each feed is expensive in large batches.
    const bool update_feed_list =
      feeds.size() <= 25 &&
      qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::UpdateFeedListDuringFetching)).toBool();
    m_results.clear(update_feed_list);
  }
  m_feeds.clear();
  m_waitingFeeds.clear();
  m_runningFeeds = 0;
  m_finishedFeeds = 0;
  m_stopFetching = false;

  if (feeds.isEmpty()) {
    qWarningNN << LOGSEC_FEEDDOWNLOADER << "No feeds to update in worker thread, aborting update.";
    finalizeUpdate();
  }
  else {
    qDebugNN << LOGSEC_FEEDDOWNLOADER << "Starting feed updates from worker in thread"
             << QUOTE_W_SPACE_DOT(getThreadID());

    // Job starts now.
    emit updateStarted();
    QSet<CacheForServiceRoot*> caches;
    QMultiHash<ServiceRoot*, Feed*> feeds_per_root;

    for (auto* fd : feeds) {
      CacheForServiceRoot* fd_cache = fd->account()->toCache();

      if (fd_cache != nullptr) {
        caches.insert(fd_cache);
      }

      feeds_per_root.insert(fd->account(), fd);
    }

    synchronizeAccountCaches(caches.values(), false);

    auto roots = feeds_per_root.uniqueKeys();

    for (auto* rt : std::as_const(roots)) {
      auto fds = scrambleFeedsWithSameHost(feeds_per_root.values(rt));

      QHash<QString, QStringList> per_acc_tags;
      QHash<QString, QHash<ServiceRoot::BagOfMessages, QStringList> > per_acc_states;

      // Obtain lists of local IDs.
      if (rt->wantsBaggedIdsOfExistingMessages()) {
        // Tags per account.
        per_acc_tags = qApp->database()->worker()->read<QHash<QString, QStringList> >([&](const QSqlDatabase& db) {
          return DatabaseQueries::bagsOfMessages(db, rt->labelsNode()->labels());
        });

        // This account has activated intelligent downloading of messages.
        // Prepare bags.
        for (Feed* fd : std::as_const(fds)) {
          const auto per_feed_states =
            qApp->database()->worker()->read<QHash<ServiceRoot::BagOfMessages, QStringList> >(
              [&](const QSqlDatabase& db) {
            return DatabaseQueries::messageStateBags(db, fd);
          });

          per_acc_states.insert(fd->customId(), per_feed_states);

          FeedUpdateRequest fu;

          fu.account = rt;
          fu.feed = fd;
          fu.stated_messages = per_feed_states;
          fu.tagged_messages = per_acc_tags;

          m_feeds.append(fu);
        }
      }
      else {
        for (Feed* fd : std::as_const(fds)) {
          FeedUpdateRequest fu;

          fu.account = rt;
          fu.feed = fd;

          m_feeds.append(fu);
        }
      }

      try {
        rt->aboutToBeginFeedFetching(fds, per_acc_states, per_acc_tags);
      }
      catch (const ApplicationException&) {
        m_erroredAccounts.insert(rt, std::current_exception());
      }
    }

    m_waitingFeeds.reserve(m_feeds.size());

    for (int i = 0; i < m_feeds.size(); ++i) {
      m_waitingFeeds.append(i);
    }

    dispatchFeeds();
  }
}

QThreadPool* FeedDownloader::fetchPool() const {
#if QT_VERSION_MAJOR > 5
  return qApp->workHorsePool();
#else
  return QThreadPool::globalInstance();
#endif
}

void FeedDownloader::dispatchFeeds() {
  m_dispatchTimer->stop();

  if (!m_isUpdateRunning) {
    return;
  }

  QThreadPool* pool = fetchPool();
  const int max_running_feeds = qMax(1, pool->maxThreadCount());
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  qint64 next_retry = 0;
  QList<Feed*> skipped_feeds;

  for (auto waiting = m_waitingFeeds.begin(); waiting != m_waitingFeeds.end();) {
    FeedUpdateRequest* request = &m_feeds[*waiting];

    if (m_stopFetching) {
      // Feeds which did not start are not fetched at all.
      skipped_feeds.append(request->feed);
      waiting = m_waitingFeeds.erase(waiting);
      continue;
    }

    if (m_runningFeeds >= max_running_feeds) {
      // A finished feed dispatches again.
      next_retry = 0;
      break;
    }

    if (request->not_before <= now && !m_erroredAccounts.contains(request->account)) {
      qint64 msecs_to_wait = 0;

      try {
        msecs_to_wait = request->account->acquireFeedFetchSlot(request->feed);
      }
      catch (...) {
        qCriticalNN << LOGSEC_FEEDDOWNLOADER << "Account failed to decide when to fetch feed"
                    << QUOTE_W_SPACE_DOT(request->feed->customId());
      }

      request->not_before = msecs_to_wait > 0 ? now + msecs_to_wait : 0;
    }

    if (request->not_before > now) {
      // The feed has to wait, others can be fetched meanwhile.
      next_retry = next_retry == 0 ? request->not_before : qMin(next_retry, request->not_before);
      ++waiting;
      continue;
    }

    waiting = m_waitingFeeds.erase(waiting);
    ++m_runningFeeds;

    // Requests are not added or removed while the update runs, so the pointer stays valid.
    pool->start([this, request]() {
#if defined(Q_OS_LINUX)
      setThreadPriority(Priority::Lowest);
#endif

      try {
        updateThreadedFeed(*request);
      }
      catch (...) {
        qCriticalNN << LOGSEC_FEEDDOWNLOADER << "Unexpected error when fetching feed"
                    << QUOTE_W_SPACE_DOT(request->feed->customId());
      }

      Feed* feed = request->feed;

      QMetaObject::invokeMethod(
        this,
        [this, feed]() {
        --m_runningFeeds;
        onFeedFinished(feed);
        dispatchFeeds();
      },
        Qt::ConnectionType::QueuedConnection);
    });
  }

  for (Feed* feed : std::as_const(skipped_feeds)) {
    onFeedFinished(feed);
  }

  if (m_waitingFeeds.isEmpty() && m_runningFeeds == 0) {
    finalizeUpdate();
  }
  else if (next_retry > 0) {
    m_dispatchTimer->start(int(qBound(qint64(1), next_retry - now, qint64(60 * 60 * 1000))));
  }
}

void FeedDownloader::onFeedFinished(Feed* feed) {
  emit updateProgress(feed, ++m_finishedFeeds, int(m_feeds.size()));
}

bool FeedDownloader::checkIfFeedOverloaded(Feed* feed) {
  const QString hostname = QUrl(feed->source()).host();
  QMutexLocker lck(&m_mutexOverloadedHosts);
  const auto retry_after = m_overloadedHosts.find(hostname);

  if (retry_after == m_overloadedHosts.end()) {
    return false;
  }

  if (retry_after->isValid() && *retry_after > QDateTime::currentDateTimeUtc()) {
    return true;
  }

  m_overloadedHosts.erase(retry_after);
  return false;
}

void FeedDownloader::updateThreadedFeed(const FeedUpdateRequest& fd) {
  if (!m_stopFetching) {
    bool completed = true;

    if (const auto failure = m_erroredAccounts.value(fd.account)) {
      try {
        std::rethrow_exception(failure);
      }
      catch (const ApplicationException& ex) {
        skipFeedUpdateWithError(fd.account, fd.feed, ex);
        QMutexLocker lck_results(&m_mutexResults);
        m_results.appendErroredFeed(fd.feed, ex.message());
      }
    }
    else {
      completed = updateOneFeed(fd.account, fd.feed, fd.stated_messages, fd.tagged_messages);
    }

    if (completed) {
      fd.feed->setLastUpdated(QDateTime::currentDateTimeUtc());
    }
  }
}

void FeedDownloader::skipFeedUpdateWithError(ServiceRoot* acc, Feed* feed, const ApplicationException& ex) {
  const FeedFetchException* fetch_ex = dynamic_cast<const FeedFetchException*>(&ex);
  const bool update_feed_list = m_results.updatesFeedListDuringFetching();

  if (fetch_ex != nullptr) {
    feed->setStatus(fetch_ex->feedStatus(), fetch_ex->message());
  }
  else {
    feed->setStatus(Feed::Status::OtherError, ex.message());
  }

  if (acc != nullptr && update_feed_list) {
    acc->itemChanged({feed});
  }
}

void FeedDownloader::stopRunningUpdate() {
  m_stopFetching = true;

  if (m_isUpdateRunning) {
    // Drops feeds which wait for their turn, running ones finish on their own.
    dispatchFeeds();
  }
  else if (!m_isCacheSynchronizationRunning) {
    emit stopRequestProcessed();
  }
}

bool FeedDownloader::updateOneFeed(ServiceRoot* acc,
                                   Feed* feed,
                                   const QHash<ServiceRoot::BagOfMessages, QStringList>& stated_messages,
                                   const QHash<QString, QStringList>& tagged_messages) {
  const bool update_feed_list = m_results.updatesFeedListDuringFetching();

  if (checkIfFeedOverloaded(feed)) {
    qWarningNN << LOGSEC_CORE << "Feed with source" << QUOTE_W_SPACE(feed->source())
               << "was signalled temporarily being down. Returning no articles for now.";

    feed->setStatus(Feed::Status::NetworkError,
                    tr("feed is in network cooldown mode due to making too many network requests"));

    if (update_feed_list) {
      acc->itemChanged({feed});
    }

    return true;
  }

  const auto previous_status = feed->status();
  const auto previous_status_text = feed->statusString();
  const auto restore_status = qScopeGuard([&]() {
    if (feed->status() == Feed::Status::Fetching) {
      feed->setStatus(previous_status, previous_status_text);

      if (update_feed_list) {
        acc->itemChanged({feed});
      }
    }
  });
  feed->setStatus(Feed::Status::Fetching);

  if (update_feed_list) {
    acc->itemChanged({feed});
  }

  qlonglong thread_id = getThreadID();

  qDebugNN << LOGSEC_FEEDDOWNLOADER << "Downloading new messages for feed ID" << QUOTE_W_SPACE(feed->customId())
           << "URL:" << QUOTE_W_SPACE(feed->source()) << "title:" << QUOTE_W_SPACE(feed->title()) << "in thread "
           << QUOTE_W_SPACE_DOT(thread_id);

  int acc_id = acc->accountId();
  QElapsedTimer tmr;
  tmr.start();

  try {
    auto fetched = acc->obtainNewMessagesForUpdate(feed, stated_messages, tagged_messages);
    QList<Message>& msgs = fetched.messages;

    qDebugNN << LOGSEC_FEEDDOWNLOADER << "Downloaded" << NONQUOTE_W_SPACE(msgs.size()) << "messages for feed ID"
             << QUOTE_W_SPACE_COMMA(feed->customId()) << "operation took" << NONQUOTE_W_SPACE(tmr.nsecsElapsed() / 1000)
             << "microseconds.";

    if (m_stopFetching) {
      return false;
    }

    bool fix_future_datetimes =
      qApp->settings()->value(GROUP(Messages), SETTING(Messages::FixupFutureArticleDateTimes)).toBool();

    // Now, sanitize messages (tweak encoding etc.).
    for (auto& msg : msgs) {
      msg.m_accountId = acc_id;
      msg.m_feedId = feed->id();

      msg.sanitize(feed, fix_future_datetimes);
    }

    QMutexLocker lck(&m_mutexDb);

    if (m_stopFetching) {
      return false;
    }

    QList<QPointer<MessageFilter> > feed_filters = feed->messageFilters();
    auto feed_filters_enabled = qlinq::from(feed_filters)
      .where([](const QPointer<MessageFilter>& fltr) {
      return !fltr.isNull() && fltr->enabled();
    })
      .orderBy([](const QPointer<MessageFilter>& fltr) {
      return fltr->sortOrder();
    })
      .toList();

    if (!feed_filters_enabled.isEmpty()) {
      tmr.restart();

      // Perform per-message filtering.
      FilteringSystem filtering(FilteringSystem::FiteringUseCase::NewArticles,
                                feed,
                                acc,
                                qApp->applicationPaths(),
                                qApp->database(),
                                qApp->icons(),
                                qApp->localization(),
                                qApp->guiNotifications());
      filtering.filterRun().setTotalCountOfFilters(feed_filters_enabled.size());

      qDebugNN << LOGSEC_FEEDDOWNLOADER << "Setting up JS evaluation took " << tmr.nsecsElapsed() / 1000
               << " microseconds.";

      QList<Message> read_msgs, important_msgs;
      QElapsedTimer tmr_whole;
      QBitArray retained_messages(msgs.size(), true);

      tmr_whole.start();

      for (int i = 0; i < msgs.size(); i++) {
        if (m_stopFetching) {
          return false;
        }

        Message msg_original(msgs[i]);
        Message* msg_filtered = &msgs[i];

        // Attach live message object to wrapper.
        tmr.restart();
        filtering.setMessage(msg_filtered);

        bool remove_msg = false;

        for (int j = 0; j < feed_filters_enabled.size(); j++) {
          if (m_stopFetching) {
            return false;
          }

          QPointer<MessageFilter> filter = feed_filters_enabled.at(j);

          if (filter.isNull()) {
            qCriticalNN << LOGSEC_FEEDDOWNLOADER
                        << "Article filter was probably deleted, removing its pointer from list of filters.";
            feed_filters_enabled.removeAt(j--);
            continue;
          }

          MessageFilter* msg_filter = filter.data();

          tmr.restart();
          filtering.filterRun().setIndexOfCurrentFilter(j);

          FilterMessage::FilteringAction decision = filtering.filterMessage(*msg_filter);

          qDebugNN << LOGSEC_FEEDDOWNLOADER << "Running filter script, it took " << tmr.nsecsElapsed() / 1000
                   << " microseconds.";

          switch (decision) {
            case FilterMessage::FilteringAction::Accept:
              // Message is normally accepted, it could be tweaked by the filter.
              continue;

            case FilterMessage::FilteringAction::Ignore:
            case FilterMessage::FilteringAction::Purge:
            default:
              // Remove the message, we do not want it.
              remove_msg = true;
              break;
          }

          // If we reach this point, the message will be removed after filtering.
          break;
        }

        if (!remove_msg) {
          filtering.filterRun().incrementNumberOfAcceptedMessages();
        }

        filtering.compareAndWriteArticleStates(&msg_original, msg_filtered, read_msgs, important_msgs);

        if (remove_msg) {
          retained_messages.clearBit(i);
        }
      }

      filtering.setMessage(nullptr);

      int target_index = 0;

      for (int source_index = 0; source_index < msgs.size(); ++source_index) {
        if (retained_messages.testBit(source_index)) {
          if (target_index != source_index) {
            msgs[target_index] = msgs[source_index];
          }

          ++target_index;
        }
      }

      msgs.erase(msgs.begin() + target_index, msgs.end());

      qDebugNN << LOGSEC_CORE << "Filtering flow took" << NONQUOTE_W_SPACE(tmr_whole.elapsed()) << "miliseconds.";

      filtering.pushMessageStatesToServices(read_msgs, important_msgs, feed, acc);
    }

    removeDuplicateMessages(msgs);
    removeTooOldMessages(feed, msgs);

    if (m_stopFetching) {
      return false;
    }

    tmr.restart();
    auto updated_messages = acc->updateMessages(msgs, feed, update_feed_list);
    updated_messages.throwIfFailed();

    qDebugNN << LOGSEC_FEEDDOWNLOADER
             << "Article write outcomes:" << updated_messages.count(MessageWriteOutcome::Inserted) << "inserted,"
             << updated_messages.count(MessageWriteOutcome::Updated) << "updated,"
             << updated_messages.count(MessageWriteOutcome::Skipped) << "skipped.";

    // Persist progress only after article storage succeeds. All earlier cancellation
    // returns and exceptions discard the callback together with its proposed state.
    if (fetched.afterMessagesStored) {
      fetched.afterMessagesStored();
    }

    qDebugNN << LOGSEC_FEEDDOWNLOADER << "Updating messages in DB took" << NONQUOTE_W_SPACE(tmr.nsecsElapsed() / 1000)
             << "microseconds.";

    feed->setStatus(Feed::Status::Normal);

    // Only opening the feed or reading all its articles clears this, not a fetch.
    if (!updated_messages.m_newUnread.isEmpty()) {
      feed->setHasNewArticles(true);
    }

    qDebugNN << LOGSEC_FEEDDOWNLOADER << updated_messages.m_newUnread.size() << " new unread messages,"
             << NONQUOTE_W_SPACE(updated_messages.m_unread.size()) << "unread messages and"
             << NONQUOTE_W_SPACE(updated_messages.m_all.size()) << "total messages for feed"
             << QUOTE_W_SPACE(feed->customId()) << "stored in DB.";

    {
      QMutexLocker lck_results(&m_mutexResults);
      m_results.appendUpdatedFeed(feed, updated_messages.m_newUnread);
    }
  }
  catch (const FeedFetchException& feed_ex) {
    qCriticalNN << LOGSEC_NETWORK << "Error when fetching feed:" << QUOTE_W_SPACE(feed_ex.feedStatus())
                << "message:" << QUOTE_W_SPACE_DOT(feed_ex.message());

    {
      QMutexLocker lck_results(&m_mutexResults);
      m_results.appendErroredFeed(feed, feed_ex.message());
    }

    feed->setStatus(feed_ex.feedStatus(), feed_ex.message());

    if (feed_ex.feedStatus() == Feed::Status::NetworkError && !feed_ex.data().isNull()) {
      NetworkResult network_result = feed_ex.data().value<NetworkResult>();

      if (network_result.m_httpCode == HTTP_CODE_TOO_MANY_REQUESTS ||
          network_result.m_httpCode == HTTP_CODE_UNAVAILABLE) {
        QDateTime safe_dt = NetworkFactory::extractRetryAfter(network_result.m_headers.value(QSL("retry-after")));

        {
          QMutexLocker lck_hosts(&m_mutexOverloadedHosts);
          m_overloadedHosts.insert(QUrl(feed->source()).host(), safe_dt);
        }

        qDebugNN << LOGSEC_CORE << "Extracted Retry-After value is" << QUOTE_W_SPACE_DOT(safe_dt);
        qWarningNN << LOGSEC_CORE << "Feed" << QUOTE_W_SPACE_DOT(feed->source())
                   << "indicates that there is too many requests right now on the same host.";
      }
    }
  }
  catch (const SqlException& sql_ex) {
    qCriticalNN << LOGSEC_NETWORK << "SQL error when fetching feed:"
                << "message:" << QUOTE_W_SPACE_DOT(sql_ex.message());

    {
      QMutexLocker lck_results(&m_mutexResults);
      m_results.appendErroredFeed(feed, sql_ex.message());
    }
    feed->setStatus(Feed::Status::SqlError, sql_ex.message());
  }
  catch (const FilteringException& filter_ex) {
    qCriticalNN << LOGSEC_NETWORK << "Filtering error when fetching feed" << QUOTE_W_SPACE(feed->title())
                << "and the error is" << QUOTE_W_SPACE_DOT(filter_ex.message());

    {
      QMutexLocker lck_results(&m_mutexResults);
      m_results.appendErroredFeed(feed, filter_ex.message());
    }
    feed->setStatus(Feed::Status::FilteringError, filter_ex.message());
  }
  catch (const ApplicationException& app_ex) {
    qCriticalNN << LOGSEC_NETWORK << "Unknown error when fetching feed" << QUOTE_W_SPACE(feed->title())
                << "and the error is" << QUOTE_W_SPACE_DOT(app_ex.message());

    {
      QMutexLocker lck_results(&m_mutexResults);
      m_results.appendErroredFeed(feed, app_ex.message());
    }
    feed->setStatus(Feed::Status::OtherError, app_ex.message());
  }

  if (update_feed_list) {
    acc->itemChanged({feed});
  }

  qDebugNN << LOGSEC_FEEDDOWNLOADER << "Made progress in feed updates, total feeds count "
           << m_finishedFeeds + 1 << "/" << m_feeds.size() << " (id of feed is " << feed->id() << ").";
  return true;
}

void FeedDownloader::finalizeUpdate() {
  qDebugNN << LOGSEC_FEEDDOWNLOADER << "Finished feed updates in thread" << QUOTE_W_SPACE_DOT(getThreadID());

  FeedDownloadResults results;

  {
    QMutexLocker lck(&m_mutexResults);
    results = std::move(m_results);
  }

  m_feeds.clear();
  m_isUpdateRunning = false;

  // Update of feeds has finished.
  // NOTE: This means that now "update lock" can be unlocked
  // and feeds can be added/edited/deleted and application
  // can eventually quit.
  emit updateFinished(results);

  if (m_stopFetching && !m_isCacheSynchronizationRunning) {
    emit stopRequestProcessed();
  }
}

bool FeedDownloader::isCacheSynchronizationRunning() const {
  return m_isCacheSynchronizationRunning;
}

void FeedDownloader::removeDuplicateMessages(QList<Message>& messages) {
  if (messages.size() < 2) {
    return;
  }

  using AnonymousMessageKey = QPair<QString, QPair<QString, QString> >;

  int messages_with_id = 0;
  int messages_with_custom_id = 0;
  int anonymous_messages = 0;

  for (const Message& message : std::as_const(messages)) {
    if (message.m_id > 0) {
      ++messages_with_id;
    }
    else if (!message.m_customId.isEmpty()) {
      ++messages_with_custom_id;
    }
    else {
      ++anonymous_messages;
    }
  }

  QHash<int, int> winners_by_id;
  QHash<QString, int> winners_by_custom_id;
  QHash<AnonymousMessageKey, int> winners_by_attributes;

  winners_by_id.reserve(messages_with_id);
  winners_by_custom_id.reserve(messages_with_custom_id);
  winners_by_attributes.reserve(anonymous_messages);

  auto select_winner = [&messages](auto& winners, const auto& key, int candidate_index) {
    auto winner = winners.find(key);

    if (winner == winners.end()) {
      winners.insert(key, candidate_index);
    }
    else if (messages.at(winner.value()).m_created <= messages.at(candidate_index).m_created) {
      // Keep the latest message, or the last one if creation dates are identical.
      winner.value() = candidate_index;
    }
  };

  for (int i = 0; i < messages.size(); ++i) {
    const Message& message = messages.at(i);

    if (message.m_id > 0) {
      select_winner(winners_by_id, message.m_id, i);
    }
    else if (!message.m_customId.isEmpty()) {
      select_winner(winners_by_custom_id, message.m_customId, i);
    }
    else {
      select_winner(winners_by_attributes,
                    AnonymousMessageKey(message.m_title, qMakePair(message.m_url, message.m_author)),
                    i);
    }
  }

  QBitArray retained_messages(messages.size());
  auto mark_winners = [&retained_messages](const auto& winners) {
    for (auto winner = winners.cbegin(); winner != winners.cend(); ++winner) {
      retained_messages.setBit(winner.value());
    }
  };

  mark_winners(winners_by_id);
  mark_winners(winners_by_custom_id);
  mark_winners(winners_by_attributes);

  int target_index = 0;

  for (int source_index = 0; source_index < messages.size(); ++source_index) {
    if (retained_messages.testBit(source_index)) {
      if (target_index != source_index) {
        messages[target_index] = messages[source_index];
      }

      ++target_index;
    }
    else {
      qWarningNN << LOGSEC_CORE << "Removing article" << QUOTE_W_SPACE(messages.at(source_index).m_title)
                 << "before saving articles to DB, because it is duplicate.";
    }
  }

  messages.erase(messages.begin() + target_index, messages.end());
}

void FeedDownloader::removeTooOldMessages(Feed* feed, QList<Message>& msgs) {
  const Feed::ArticleIgnoreLimit art = feed->articleIgnoreLimit();

  if (!art.m_addAnyArticlesToDb) {
    QDateTime dt_to_avoid;

    if (art.m_dtToAvoid.isValid() && art.m_dtToAvoid.toMSecsSinceEpoch() > 0) {
      dt_to_avoid = art.m_dtToAvoid;
    }
    else if (art.m_hoursToAvoid > 0) {
      dt_to_avoid = QDateTime::currentDateTimeUtc().addSecs((art.m_hoursToAvoid * -3600));
    }
    else if (qApp->settings()->value(GROUP(Messages), SETTING(Messages::AvoidOldArticles)).toBool()) {
      QDateTime global_dt_to_avoid =
        qApp->settings()->value(GROUP(Messages), SETTING(Messages::DateTimeToAvoidArticle)).toDateTime();
      int global_hours_to_avoid =
        qApp->settings()->value(GROUP(Messages), SETTING(Messages::HoursToAvoidArticle)).toInt();

      if (global_dt_to_avoid.isValid() && global_dt_to_avoid.toMSecsSinceEpoch() > 0) {
        dt_to_avoid = global_dt_to_avoid;
      }
      else if (global_hours_to_avoid > 0) {
        dt_to_avoid = QDateTime::currentDateTimeUtc().addSecs(global_hours_to_avoid * -3600);
      }
    }

    if (dt_to_avoid.isValid()) {
      const auto first_removed = std::remove_if(msgs.begin(), msgs.end(), [&dt_to_avoid](const Message& msg) {
        const bool remove = msg.m_createdFromFeed && msg.m_created < dt_to_avoid;

        if (remove) {
          qDebugNN << LOGSEC_CORE << "Removing message" << QUOTE_W_SPACE(msg.m_title) << "for being too old.";
        }

        return remove;
      });

      msgs.erase(first_removed, msgs.end());
    }
  }
}

QList<Feed*> FeedDownloader::scrambleFeedsWithSameHost(const QList<Feed*>& feeds) const {
  if (feeds.size() <= 2) {
    return feeds;
  }

  // Group feeds by host.
  QHash<QString, QList<Feed*> > feeds_by_host;
  feeds_by_host.reserve(feeds.size() / 2); // Reasonable initial capacity.

  for (Feed* feed : feeds) {
    QString source = feed->source();

    // Extract host from URL quickly.
    QString host;
    int schemeEnd = source.indexOf(QSL("://"));

    if (schemeEnd != -1) {
      int host_start = schemeEnd + 3;
      int host_end = source.indexOf('/', host_start);
      host = (host_end != -1) ? source.mid(host_start, host_end - host_start) : source.mid(host_start);
    }
    else {
      // No scheme, treat entire source as host.
      int host_end = source.indexOf(QL1C('/'));
      host = (host_end != -1) ? source.left(host_end) : source;
    }

    feeds_by_host[host].append(feed);
  }

  // If all feeds are from the same host or all different hosts, return original.
  if (feeds_by_host.size() == 1 || feeds_by_host.size() == feeds.size()) {
    return feeds;
  }

  // Distribute feeds evenly using round-robin.
  QList<Feed*> result;
  result.reserve(feeds.size());

  QList<const QList<Feed*>*> active_hosts;
  active_hosts.reserve(feeds_by_host.size());

  for (auto it = feeds_by_host.constBegin(); it != feeds_by_host.constEnd(); ++it) {
    active_hosts.append(&it.value());
  }

  // Compact exhausted hosts out of each round without changing the order of the remaining hosts.
  for (qsizetype round = 0; !active_hosts.isEmpty(); ++round) {
    auto remaining = active_hosts.begin();

    for (const auto* host_feeds : std::as_const(active_hosts)) {
      result.append(host_feeds->at(round));

      if (round + 1 < host_feeds->size()) {
        *remaining++ = host_feeds;
      }
    }

    active_hosts.erase(remaining, active_hosts.end());
  }

  return result;
}

QString FeedDownloadResults::overview(int how_many_feeds) const {
  QStringList result;
  int visible_feeds = 0;

  for (auto it = m_updatedFeeds.cbegin(); it != m_updatedFeeds.cend(); ++it) {
    Feed* fd = it.key();
    const QList<Message>& msgs = it.value();

    if (fd->isQuiet()) {
      continue;
    }

    if (++visible_feeds > how_many_feeds) {
      continue;
    }

#if defined(Q_OS_LINUX)
    result.append(fd->title().toHtmlEscaped() + QSL(": ") + QString::number(msgs.size()));
#else
    result.append(fd->title() + QSL(": ") + QString::number(msgs.size()));
#endif
  }

  QString res_str = result.join(QSL("\n"));

  if (visible_feeds > how_many_feeds) {
    res_str += QObject::tr("\n\n+ %n other feeds.", nullptr, visible_feeds - how_many_feeds);
  }

  return res_str;
}

void FeedDownloadResults::appendUpdatedFeed(Feed* feed, const QList<Message>& updated_unread_msgs) {
  if (!updated_unread_msgs.isEmpty()) {
    m_updatedFeeds.insert(feed, updated_unread_msgs);
  }

  m_updatedAccounts.insert(feed->account());
}

void FeedDownloadResults::appendErroredFeed(Feed* feed, const QString& error) {
  m_erroredFeeds.insert(feed, error);
}

void FeedDownloadResults::clear(bool update_feed_list) {
  m_updatedFeeds.clear();
  m_erroredFeeds.clear();
  m_updatedAccounts.clear();
  m_updateFeedListDuringFetching = update_feed_list;
}

bool FeedDownloadResults::updatesFeedListDuringFetching() const {
  return m_updateFeedListDuringFetching;
}

const QSet<ServiceRoot*>& FeedDownloadResults::updatedAccounts() const {
  return m_updatedAccounts;
}

const QHash<Feed*, QString>& FeedDownloadResults::erroredFeeds() const {
  return m_erroredFeeds;
}

const QHash<Feed*, QList<Message> >& FeedDownloadResults::updatedFeeds() const {
  return m_updatedFeeds;
}
