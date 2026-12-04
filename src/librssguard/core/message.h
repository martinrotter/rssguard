// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef MESSAGE_H
#define MESSAGE_H

// #include "definitions/definitions.h"

#include "database/sqlquery.h"
#include "services/abstract/feedrtlbehavior.h"

#include <QDataStream>
#include <QDateTime>
#include <QJsonObject>
#include <QSqlRecord>
#include <QStringList>

#include <optional>

class QSqlDatabase;
class Label;

// Represents single enclosure.
class RSSGUARD_DLLSPEC MessageEnclosure : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString url READ url WRITE setUrl)
    Q_PROPERTY(QString mimeType READ mimeType WRITE setMimeType)

  public:
    explicit MessageEnclosure(QString url = QString(), QString mime = QString(), QObject* parent = nullptr);
    MessageEnclosure(const MessageEnclosure& other);

    QString url() const;
    void setUrl(const QString& url);

    QString mimeType() const;
    void setMimeType(const QString& mime);

    QString displayName(int fallback_number, int name_length_limit = 25) const;

  private:
    QString m_url;
    QString m_mimeType;
};

// Represents single enclosure.
class RSSGUARD_DLLSPEC Enclosures {
  public:
    static QList<QSharedPointer<MessageEnclosure>> decodeEnclosuresFromString(const QString& enclosures_data);
    static QString encodeEnclosuresToString(const QList<QSharedPointer<MessageEnclosure>>& enclosures);
};

class Feed;

enum class ArticleFetchFormat {
  ReadableHtml,
  PlainText,
  FullPageHtml
};

// Represents RSS, JSON or ATOM category (or tag, label - depending on terminology of each entry.
class RSSGUARD_DLLSPEC MessageCategory : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString title READ title)

  public:
    explicit MessageCategory(const QString& title, QObject* parent = nullptr);
    MessageCategory(const MessageCategory& other);

    QString title() const;

    MessageCategory& operator=(const MessageCategory& other);

  private:
    QString m_title;
};

// Represents single message.
class RSSGUARD_DLLSPEC Message {
  public:
    enum class ContentsKind {
      Original = 0,
      Adjusted = 1,
      FetchedHtml = 2,
      FetchedText = 3,
      FetchedRaw = 4
    };

    explicit Message();
    Message(const Message& other);

    void setFetchedContents(const QString& contents, ArticleFetchFormat format);
    void sanitize(const Feed* feed, bool fix_future_datetimes);

    QJsonObject jsonData() const;
    void setJsonData(const QJsonObject& data);
    const std::optional<QJsonObject>& jsonDataReplacement() const;

    static Message fromSqlQuery(const SqlQuery& record, const QHash<QString, Label*>& labels);
    static QList<Label*> decodeLabelCustomIds(const QHash<QString, Label*>& labels, const QStringList& custom_ids);

  public:
    QString m_title;
    QString m_url;
    QString m_author;
    QString m_contents;
    ContentsKind m_contentsKind = ContentsKind::Original;
    QString m_rawContents;

    // This should be preferably in UTC and should be converted
    // to localtime when needed.
    QDateTime m_created;
    QDateTime m_retrieved;

    int m_feedId;
    QString m_feedCustomId;
    QString m_feedTitle;
    int m_accountId;
    int m_id;
    QString m_customId;
    QString m_customData;
    bool m_isRead;
    bool m_isImportant;
    bool m_isDeleted;
    bool m_isPdeleted;
    double m_score;
    RtlBehavior m_rtlBehavior;
    QList<QSharedPointer<MessageEnclosure>> m_enclosures;

    // List of assigned labels.
    // This field is only used when fetching entries of a feed.
    QList<QSharedPointer<MessageCategory>> m_categories;

    // List of labels assigned to this message.
    QList<Label*> m_assignedLabels;

    // These are here to allow to determine labels which were added or removed by filter.
    QList<Label*> m_assignedLabelsByFilter;
    QList<Label*> m_deassignedLabelsByFilter;

    // Is true if "created" date was obtained directly
    // from the feed, otherwise is false
    bool m_createdFromFeed = false;

    // Transient filtering instruction: force saving the complete writable article
    // and its incoming read/star states. Never overrides permanent deletion.
    bool m_overwrite = false;
    // Whether a filter explicitly assigned isDeleted during this pass.
    bool m_filterSetDeleted = false;

    // Notice if the article was actually inserted/updated into DB when feed was fetched.
    bool m_insertedUpdated = false;

    // Tracks an explicit assignment to the article's freeform data.
    bool m_customDataChanged = false;

  private:
    friend class DatabaseQueries;

    QString m_jsonDataText;
    std::optional<QJsonObject> m_jsonDataReplacement;
};

inline bool operator==(const Message& lhs, const Message& rhs) {
  return lhs.m_accountId == rhs.m_accountId &&
         ((lhs.m_id > 0 && rhs.m_id > 0 && lhs.m_id == rhs.m_id) ||
          (!lhs.m_customId.isEmpty() && !rhs.m_customId.isEmpty() && lhs.m_customId == rhs.m_customId));
}

inline bool operator!=(const Message& lhs, const Message& rhs) {
  return !(lhs == rhs);
}

// Serialize message state.
// NOTE: This is used for persistent caching of message state changes.
RSSGUARD_DLLSPEC QDataStream& operator<<(QDataStream& out, const Message& my_obj);
RSSGUARD_DLLSPEC QDataStream& operator>>(QDataStream& in, Message& my_obj);

uint qHash(const Message& key, uint seed);
uint qHash(const Message& key);

#endif // MESSAGE_H
