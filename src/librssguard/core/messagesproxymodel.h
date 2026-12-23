// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef MESSAGESPROXYMODEL_H
#define MESSAGESPROXYMODEL_H

#include "core/filteringproxymodel.h"

#include <QSortFilterProxyModel>

class MessagesModel;
class Message;

class MessagesProxyModel : public FilteringProxyModel {
  Q_OBJECT

  public:
    // Enum which describes basic filtering schemes
    // for messages.
    enum class MessageListFilter {
      NoFiltering = 1,
      ShowUnread = 2,
      ShowImportant = 4,
      ShowToday = 8,
      ShowYesterday = 16,
      ShowLast24Hours = 32,
      ShowLast48Hours = 64,
      ShowThisWeek = 128,
      ShowLastWeek = 256,
      ShowOnlyWithAttachments = 512,
      ShowOnlyWithScore = 1024,
      ShowRead = 2048,
      ShowOriginalContents = 4096,
      ShowAdjustedContents = 8192,
      ShowFetchedContents = 16384,
      ShowFetchedHtml = 32768,
      ShowFetchedText = 65536,
      ShowFetchedRaw = 131072
    };

    explicit MessagesProxyModel(MessagesModel* source_model, QObject* parent = nullptr);
    virtual ~MessagesProxyModel();

    QModelIndex nextUnreadIndex(int current_row, int excluded_article_id) const;

    // Maps list of indexes.
    QModelIndexList mapListToSource(const QModelIndexList& indexes) const;
    QModelIndexList mapListFromSource(const QModelIndexList& indexes, bool deep = false) const;

    void setMessageListFilter(MessageListFilter filter, FilterMatchMode mode);

    // Fix for matching indexes with respect to specifics of the message model.
    virtual QModelIndexList match(const QModelIndex& start,
                                  int role,
                                  const QVariant& entered_value,
                                  int hits,
                                  Qt::MatchFlags flags) const;

    virtual bool hasChildren(const QModelIndex& parent) const;

    // Performs sort of items.
    virtual void sort(int column, Qt::SortOrder order = Qt::AscendingOrder);

  private:
    // Limits of days and weeks for filters of the article list, in milliseconds since epoch.
    struct DateLimits {
      qint64 m_computedAt = -1;
      qint64 m_todayFrom = 0;
      qint64 m_todayTo = 0;
      qint64 m_yesterdayFrom = 0;
      qint64 m_yesterdayTo = 0;
      qint64 m_lastWeekFrom = 0;
      qint64 m_thisWeekFrom = 0;
      qint64 m_nextWeekFrom = 0;
    };

    void initializeFilters();

    // Limits valid for the current moment.
    //
    // NOTE: Finding out the local date and the times at which days start is slow,
    // so the filters must not do it again for every article.
    const DateLimits& dateLimits() const;

    // Says whether the article was created within the given time (both ends included).
    bool articleCreatedBetween(int msg_row_index, qint64 from, qint64 to) const;

    QModelIndex firstUnreadIndex(int first_row, int last_row, int excluded_article_id) const;

    bool filterAcceptsMessage(int msg_row_index) const;

    // Says whether the article matches the text searched for.
    bool searchAcceptsRow(int source_row, const QModelIndex& source_parent) const;

    // Says whether the searched text could be found in columns which hold numbers, flags and dates.
    bool searchCanMatchValueColumns(const QString& pattern) const;

    virtual bool lessThan(const QModelIndex& left, const QModelIndex& right) const;
    virtual bool filterAcceptsRow(int source_row, const QModelIndex& source_parent) const;

    // Source model pointer.
    MessagesModel* m_sourceModel;
    MessageListFilter m_filter;
    QMap<MessageListFilter, std::function<bool(int)> > m_filters;
    mutable DateLimits m_dateLimits;

    // Answer of searchCanMatchValueColumns() for the last pattern.
    mutable QString m_valueColumnsPattern;
    mutable bool m_valueColumnsCanMatch = true;
};

Q_DECLARE_METATYPE(MessagesProxyModel::MessageListFilter)

#endif // MESSAGESPROXYMODEL_H
