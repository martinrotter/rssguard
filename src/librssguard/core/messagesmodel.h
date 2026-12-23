// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef MESSAGESMODEL_H
#define MESSAGESMODEL_H

#include "core/message.h"
#include "core/messagesmodelsqllayer.h"
#include "services/abstract/label.h"
#include "services/abstract/rootitem.h"

#include <QAbstractTableModel>
#include <QFont>
#include <QIcon>

#define BATCH_SIZE 10000

class MessagesView;

class MessagesModel : public QAbstractTableModel, public MessagesModelSqlLayer {
  Q_OBJECT

  public:
    enum class MessageHighlighter {
      NoHighlighting = 1,
      HighlightUnread = 2,
      HighlightImportant = 4
    };

    enum class MessageUnreadIcon {
      Dot = 1,
      Envelope = 2,
      FeedIcon = 3
    };

    Q_ENUM(MessageUnreadIcon)

    // Constructors and destructors.
    explicit MessagesModel(QObject* parent = nullptr);
    virtual ~MessagesModel();

    // Fetches available data to the model.
    // NOTE: This activates the SQL query and populates the model with new data.
    // Not all data are necessarily fetched, some might be lazy-fetched later.
    void fetchInitialArticles(int batch_size = BATCH_SIZE);

    // Puts articles into the current sort order. Loaded articles are only reordered
    // when that is possible, otherwise they are loaded from the database again.
    void sortArticles();
    void fetchMoreArticles(int batch_size = BATCH_SIZE);

    void fetchFullArticleContents(const QModelIndexList& articles);

    // Model implementation.
    virtual int rowCount(const QModelIndex& parent = QModelIndex()) const;
    virtual int columnCount(const QModelIndex& parent = QModelIndex()) const;
    virtual bool setData(const QModelIndex& idx, const QVariant& value, int role = Qt::ItemDataRole::EditRole);
    virtual QVariant data(const QModelIndex& idx, int role = Qt::ItemDataRole::EditRole) const;
    virtual QVariant headerData(int section, Qt::Orientation orientation, int role) const;
    virtual Qt::ItemFlags flags(const QModelIndex& index) const;

    QList<Message>& messages();
    const Message& messageForRow(int row) const;
    Message& messageForRow(int row);
    int rowForMessage(int message_id) const;
    QModelIndex indexForMessage(int message_id) const;

    QList<Message> messagesAt(const QList<int>& row_indices) const;

    QString formattedDataOfArticles(const QString& line_pattern,
                                    bool escape_csv,
                                    const QModelIndexList& selection) const;

    QVariant data(int row, int column, int role = Qt::ItemDataRole::EditRole) const;

    int messageId(int row_index) const;
    RootItem::Importance messageImportance(int row_index) const;

    RootItem* loadedItem() const;
    Feed* feedById(int id) const;

    void editFeedOfMessage(const Message& msg);

    // Loads messages of given feeds.
    void loadMessages(RootItem* item, bool keep_additional_article_id = false);

    void setupIcons();
    void setupFonts();
    bool hasUniformFontHeights() const;
    void updateDateFormat();
    void updateFeedIconsDisplay();
    void reloadLazyLoading();
    void reloadWholeLayout();
    void reloadChangedLayout(const QModelIndexList& indices, bool reload_full_row = false);

    // SINGLE message manipulators.
    void switchMessageImportance(int row_index);
    void switchMessageReadUnread(int row_index);
    void setMessageRead(int row_index, RootItem::ReadStatus read);
    bool canDeleteMessage(const QModelIndex& message) const;
    bool canRestoreMessage(const QModelIndex& message) const;

    // BATCH messages manipulators.
    void switchBatchMessageImportance(const QModelIndexList& messages);
    bool setBatchMessagesDeleted(const QModelIndexList& messages);
    void switchBatchMessagesRead(const QModelIndexList& messages);
    void setBatchMessagesRead(const QModelIndexList& messages, RootItem::ReadStatus read);
    bool setBatchMessagesRestored(const QModelIndexList& messages);

    // DATA only manipulators.
    // NOTE: These only edit model data and do not make any DB writes.
    void markArticleDataReadUnread(bool read);

    // Highlights messages.
    void highlightMessages(MessageHighlighter highlighter);

    // NOTE: Additional article ID, which should NOT be filtered out
    // when sorting/filtering with proxy model.
    //
    // This is usually selected article etc.
    int additionalArticleId() const;
    void setAdditionalArticleId(int additional_article_id);

    MessagesView* view() const;
    void setView(MessagesView* new_view);

    static QIcon generateIconForScore(double score);
    static QIcon generateUnreadIcon();
    static QString descriptionOfUnreadIcon(MessagesModel::MessageUnreadIcon type);
    static QString contentsKindLabel(Message::ContentsKind kind);

    bool lazyLoading() const;

  signals:
    void messageDeletionStateChanged();

  public slots:
    void fetchAllArticles();

    bool setMessageImportantById(int article_id, RootItem::Importance important);
    bool setMessageReadById(int article_id, RootItem::ReadStatus read);
    bool setMessageLabelsById(const QList<Message>& msgs);

    void updateSourceArticle(const Message& msg);

  private:
    QString formatLabels(const QList<Label*>& labels) const;

    void fillComputedMessageData(Message* msg);

    // Reorders loaded articles according to the current sort order,
    // returns false if they have to be loaded again instead.
    bool reorderLoadedArticles();
    void setupHeaderData();
    void showQueryError(const QString& error);

  private:
    QList<Message> m_messages;
    bool m_canFetchMoreArticles;
    MessagesView* m_view;
    MessageHighlighter m_messageHighlighter;
    QString m_customDateFormat;
    QString m_customTimeFormat;
    QString m_customFormatForDatesOnly;
    int m_newerArticlesRelativeTime;
    RootItem* m_selectedItem;
    QHash<int, Feed*> m_hashedFeeds;
    QHash<QString, Label*> m_hashedLabels;
    QList<QString> m_headerData;
    QList<QString> m_tooltipData;
    QFont m_normalFont;
    QFont m_unreadFont;
    QFont m_normalStrikedFont;
    QFont m_unreadStrikedFont;
    QIcon m_favoriteIcon;
    QIcon m_readIcon;
    QIcon m_unreadIcon;
    QIcon m_enclosuresIcon;
    QList<QIcon> m_scoreIcons;
    MessageUnreadIcon m_unreadIconType;
    int m_additionalArticleId;
    int m_pagedAdditionalArticleId = 0;
    bool m_lazyLoading;
    bool m_showFeedIconInFeedColumn;
};

Q_DECLARE_METATYPE(MessagesModel::MessageHighlighter)
Q_DECLARE_METATYPE(MessagesModel::MessageUnreadIcon)

#endif // MESSAGESMODEL_H
