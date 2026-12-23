// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef MESSAGESMODELSQLLAYER_H
#define MESSAGESMODELSQLLAYER_H

#include "core/message.h"

#include <QList>
#include <QMap>
#include <QPair>

struct SortColumnsAndOrders {
  QList<int> m_columns;
  QList<Qt::SortOrder> m_orders;
};

class MessagesModelSqlLayer {
  public:
    explicit MessagesModelSqlLayer();

    void addSortState(int column, Qt::SortOrder order, bool ignore_multicolumn_sorting);
    void clearSortStates();

    SortColumnsAndOrders sortColumnAndOrders() const;

    // Sets SQL WHERE clause, without "WHERE" keyword.
    void setFilter(const QString& filter);

  protected:
    QList<Message> fetchMessages(const QHash<QString, Label*>& labels,
                                 int limit,
                                 int offset,
                                 int additional_article_id = -1) const;

    // Returns IDs of all articles matching the filter, in the current sort order.
    QList<int> fetchMessageIds(int additional_article_id = -1) const;

  private:
    QString selectStatement(int limit, int offset, int additional_article_id = -1) const;
    QString filterClause(int additional_article_id) const;
    QString orderByClause() const;
    QString limitOffset(int limit, int offset) const;
    QString formatFields() const;
    int mapColumnToDatabase(int column) const;

    QString m_filter;
    QStringList m_fieldNames;
    QStringList m_orderByNames;
    QList<int> m_sortColumns;
    QList<Qt::SortOrder> m_sortOrders;
};

#endif // MESSAGESMODELSQLLAYER_H
