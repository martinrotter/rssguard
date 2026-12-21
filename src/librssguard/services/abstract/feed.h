// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef FEED_H
#define FEED_H

#include "core/message.h"
#include "filtering/messagefilter.h"
#include "services/abstract/feedrtlbehavior.h"
#include "services/abstract/rootitem.h"

#include <QPointer>
#include <QVariant>

// Base class for "feed" nodes.
class RSSGUARD_DLLSPEC Feed : public RootItem {
  Q_OBJECT

  public:
    struct ArticleIgnoreLimit {
      // Ignoring articles.
      bool m_avoidOldArticles = false;
      bool m_addAnyArticlesToDb = false;
      QDateTime m_dtToAvoid = QDateTime();
      int m_hoursToAvoid = 0;

      // Limitting articles.
      bool m_customizeLimitting = false;
      int m_keepCountOfArticles = 0;
      bool m_doNotRemoveStarred = true;
      bool m_doNotRemoveUnread = true;
      bool m_moveToBinDontPurge = false;

      static ArticleIgnoreLimit fromSettings();
    };

    // Specifies the auto-download strategy for the feed.
    enum class AutoUpdateType {
      DontAutoUpdate = 0,
      DefaultAutoUpdate = 1,
      SpecificAutoUpdate = 2
    };

    // Result of the last fetch of the feed, or a fetch in progress.
    // Whether the feed has new articles is tracked separately, see hasNewArticles().
    enum class Status {
      Normal = 0,
      // Value 1 was "new articles", now hasNewArticles().
      NetworkError = 2,
      AuthError = 3,
      ParsingError = 4,
      OtherError = 5,
      Fetching = 6,
      SqlError = 7,
      ContainsNoArticles = 8,
      FilteringError = 9
    };

    Q_ENUM(Status)

    explicit Feed(RootItem* parent = nullptr);
    explicit Feed(const Feed& other);
    explicit Feed(const QString& title, const QString& custom_id, const QIcon& icon, RootItem* parent = nullptr);

    virtual QString additionalTooltip() const;
    virtual Qt::ItemFlags additionalFlags(int column) const;
    virtual void markAsReadUnread(ReadStatus status);
    virtual void cleanMessages(bool clean_read_only);
    virtual int countOfAllMessages() const;
    virtual int countOfUnreadMessages() const;
    virtual int countOfUnreadMessagesForGlobalDisplay() const;
    virtual QVariantHash customDatabaseData() const;
    virtual void setCustomDatabaseData(const QVariantHash& data);
    virtual bool canBeEdited() const;
    virtual bool isFetching() const;
    virtual QVariant data(int column, int role) const;
    virtual QJsonObject articleExtractorSettings();
    virtual QStringList proxyExtraDomains() const;
    virtual void setProxyExtraDomains(const QStringList& domains);

    void setCountOfAllMessages(int count_all_messages);
    void setCountOfUnreadMessages(int count_unread_messages);

    int autoUpdateInterval() const;
    void setAutoUpdateInterval(int auto_update_interval);

    AutoUpdateType autoUpdateType() const;
    void setAutoUpdateType(AutoUpdateType auto_update_type);

    Status status() const;
    QString statusString() const;
    void setStatus(Feed::Status status, const QString& status_text = {});

    // Unread articles arrived since the user last opened the feed.
    bool hasNewArticles() const;
    void setHasNewArticles(bool has_new_articles);

    QString source() const;
    void setSource(const QString& source);

    bool openArticlesDirectly() const;
    void setOpenArticlesDirectly(bool open);

    bool isSwitchedOff() const;
    void setIsSwitchedOff(bool switched_off);

    bool isQuiet() const;
    void setIsQuiet(bool quiet);

    bool excludesFromGlobalUnreadCount() const;
    void setExcludesFromGlobalUnreadCount(bool exclude);

    void appendMessageFilter(MessageFilter* filter);
    const QList<QPointer<MessageFilter> >& messageFilters() const;
    void setMessageFilters(const QList<QPointer<MessageFilter> >& messageFilters);
    void removeMessageFilter(MessageFilter* filter);

    QDateTime lastUpdated() const;
    void setLastUpdated(const QDateTime& last_updated);

    RtlBehavior rtlBehavior() const;
    void setRtlBehavior(RtlBehavior rtl);

    QList<int> removeUnwantedArticles();

    ArticleIgnoreLimit& articleIgnoreLimit();
    const ArticleIgnoreLimit& articleIgnoreLimit() const;
    void setArticleIgnoreLimit(const ArticleIgnoreLimit& ignore_limit);

    static bool isErrorStatus(Feed::Status status);

  public slots:
    virtual void updateCounts();

  protected:
    QString getAutoUpdateStatusDescription() const;
    QString getStatusDescription() const;

  private:
    QString m_source;
    Status m_status;
    QString m_statusString;
    bool m_hasNewArticles{};
    AutoUpdateType m_autoUpdateType;
    int m_autoUpdateInterval{}; // In seconds.
    QDateTime m_lastUpdated;
    bool m_isSwitchedOff;
    bool m_isQuiet;
    bool m_excludesFromGlobalUnreadCount{};
    bool m_openArticlesDirectly;
    RtlBehavior m_rtlBehavior;

    // NOTE: These are used to filter out older articles
    // than needed. Either absolute value is given (date/time)
    // or relative value given in minutes.
    // Amount
    ArticleIgnoreLimit m_articleIgnoreLimit;

    int m_totalCount{};
    int m_unreadCount{};
    QList<QPointer<MessageFilter> > m_messageFilters;
};

Q_DECLARE_METATYPE(Feed::AutoUpdateType)
Q_DECLARE_METATYPE(Feed::Status)
Q_DECLARE_METATYPE(Feed::ArticleIgnoreLimit)

#endif // FEED_H
