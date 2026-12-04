// For license of this file, see <project-root-folder>/LICENSE.md.

#include "core/message.h"

#include "exceptions/applicationexception.h"
#include "miscellaneous/application.h"
#include "miscellaneous/textfactory.h"
#include "network-web/webfactory.h"
#include "services/abstract/feed.h"
#include "services/abstract/label.h"

#include <utility>

#include <QDebug>
#include <QFlags>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <QVariant>
#include <QVector>

MessageEnclosure::MessageEnclosure(QString url, QString mime, QObject* parent)
  : QObject(parent), m_url(std::move(url)), m_mimeType(std::move(mime)) {}

MessageEnclosure::MessageEnclosure(const MessageEnclosure& other) {
  setMimeType(other.mimeType());
  setUrl(other.url());
}

QString MessageEnclosure::url() const {
  return m_url;
}

void MessageEnclosure::setUrl(const QString& url) {
  m_url = url;
}

QString MessageEnclosure::mimeType() const {
  return m_mimeType;
}

void MessageEnclosure::setMimeType(const QString& mime) {
  m_mimeType = mime;
}

QString MessageEnclosure::displayName(int fallback_number, int name_length_limit) const {
  QString name = QUrl(m_url).fileName();

  if (name.isEmpty()) {
    name = tr("Attachment %1").arg(fallback_number);
  }

  if (name_length_limit > 0) {
    name = TextFactory::shorten(name, name_length_limit);
  }

  return m_mimeType.isEmpty() ? name : tr("%1 (%2)").arg(name, m_mimeType);
}

QList<QSharedPointer<MessageEnclosure>> Enclosures::decodeEnclosuresFromString(const QString& enclosures_data) {
  QJsonParseError enc_err;
  QJsonDocument enc_doc = QJsonDocument::fromJson(enclosures_data.toUtf8(), &enc_err);
  QList<QSharedPointer<MessageEnclosure>> enclosures;
  QJsonArray enc_arr = enc_doc.array();

  for (const auto& enc_val : std::as_const(enc_arr)) {
    const QJsonObject& enc_obj = enc_val.toObject();

    MessageEnclosure* enclosure = new MessageEnclosure();

    enclosure->setMimeType(enc_obj.value(QSL("mime")).toString());
    enclosure->setUrl(enc_obj.value(QSL("url")).toString());

    enclosures.append(QSharedPointer<MessageEnclosure>(enclosure));
  }

  return enclosures;
}

QString Enclosures::encodeEnclosuresToString(const QList<QSharedPointer<MessageEnclosure>>& enclosures) {
  QJsonArray enc_arr;

  for (const QSharedPointer<MessageEnclosure>& enc : enclosures) {
    QJsonObject enc_obj;

    enc_obj.insert(QSL("mime"), enc->mimeType());
    enc_obj.insert(QSL("url"), enc->url());

    enc_arr.append(enc_obj);
  }

  return QJsonDocument(enc_arr).toJson(QJsonDocument::JsonFormat::Compact);
}

Message::Message() {
  m_title = m_url = m_feedCustomId = m_author = m_contents = m_rawContents = m_feedTitle = m_customId = m_customData =
    QL1S("");
  m_accountId = m_id = m_feedId = 0;
  m_score = 0.0;
  m_isRead = m_isImportant = m_isDeleted = m_isPdeleted = false;
  m_rtlBehavior = RtlBehavior::NoRtl;
}

Message::Message(const Message& other) {
  m_title = other.m_title;
  m_url = other.m_url;
  m_author = other.m_author;
  m_contents = other.m_contents;
  m_contentsKind = other.m_contentsKind;
  m_rawContents = other.m_rawContents;
  m_feedId = other.m_feedId;
  m_feedCustomId = other.m_feedCustomId;
  m_feedTitle = other.m_feedTitle;
  m_customId = other.m_customId;
  m_customData = other.m_customData;
  m_customDataChanged = other.m_customDataChanged;
  m_jsonDataText = other.m_jsonDataText;
  m_jsonDataReplacement = other.m_jsonDataReplacement;
  m_created = other.m_created;
  m_retrieved = other.m_retrieved;
  m_createdFromFeed = other.m_createdFromFeed;
  m_overwrite = other.m_overwrite;
  m_filterSetDeleted = other.m_filterSetDeleted;
  m_insertedUpdated = other.m_insertedUpdated;

  m_enclosures = other.m_enclosures;
  m_categories = other.m_categories;

  m_accountId = other.m_accountId;
  m_id = other.m_id;
  m_score = other.m_score;
  m_isRead = other.m_isRead;
  m_isImportant = other.m_isImportant;
  m_isDeleted = other.m_isDeleted;
  m_isPdeleted = other.m_isPdeleted;
  m_rtlBehavior = other.m_rtlBehavior;
  m_assignedLabels = other.m_assignedLabels;
  m_assignedLabelsByFilter = other.m_assignedLabelsByFilter;
  m_deassignedLabelsByFilter = other.m_deassignedLabelsByFilter;
}

void Message::setFetchedContents(const QString& contents, ArticleFetchFormat format) {
  m_contents = contents;
  switch (format) {
    case ArticleFetchFormat::ReadableHtml:
      m_contentsKind = ContentsKind::FetchedHtml;
      break;
    case ArticleFetchFormat::PlainText:
      m_contentsKind = ContentsKind::FetchedText;
      break;
    case ArticleFetchFormat::FullPageHtml:
      m_contentsKind = ContentsKind::FetchedRaw;
      break;
  }
}

QJsonObject Message::jsonData() const {
  if (m_jsonDataReplacement.has_value()) {
    return *m_jsonDataReplacement;
  }
  if (m_jsonDataText.isEmpty()) {
    return {};
  }

  const auto document = QJsonDocument::fromJson(m_jsonDataText.toUtf8());
  if (!document.isObject()) {
    throw ApplicationException(QObject::tr("Article JSON data must be a valid JSON object."));
  }
  return document.object();
}

void Message::setJsonData(const QJsonObject& data) {
  m_jsonDataReplacement = data;
}

const std::optional<QJsonObject>& Message::jsonDataReplacement() const {
  return m_jsonDataReplacement;
}

void Message::sanitize(const Feed* feed, bool fix_future_datetimes) {
  static QRegularExpression reg_spaces(QString::fromUtf8(QByteArray("[\xE2\x80\xAF]")));
  static QRegularExpression reg_whites(QSL("[\\s]{2,}"));
  static QRegularExpression reg_nul(QSL("\\x00"));
  static QRegularExpression reg_news(QSL("([\\n\\r])|(^\\s)"));
  static QRegularExpression reg_breaks(QSL("<br ?\\/?>"));

  // Sanitize title.
  //
  // NOTE: This is just basic sanitization, it is expected
  // that titles come from plugins without HTML tags but with
  // escaped HTML entities. This could be changed in the future.
  m_title = WebFactory::unescapeHtml(m_title);

  m_title = m_title
              .trimmed()

              // Remove non-breaking spaces.
              .replace(reg_spaces, QSL(" "))

              // Shrink consecutive whitespaces.
              .replace(reg_whites, QSL(" "))

              // Remove HTML line breaks.
              .replace(reg_breaks, QSL(" "))

              // Remove all newlines and leading white space.
              .remove(reg_news)

              // Remove non-breaking zero-width spaces.
              .remove(QChar(65279));

  // Sanitize author.
  m_author = qApp->web()->stripTags(WebFactory::unescapeHtml(m_author)).trimmed();

  // Remove NUL (0) bytes.
  if (m_contents.contains(QL1C('\0'))) {
    m_contents.remove(reg_nul);
  }

  // Sanitize URL.
  m_url = m_url.trimmed();

  // Check if messages contain relative URLs and if they do, then replace them.
  if (m_url.startsWith(QL1S("//"))) {
    m_url = QSL(URI_SCHEME_HTTPS) + m_url.mid(2);
  }
  else if (feed != nullptr && !m_url.isEmpty() && QUrl(m_url).isRelative()) {
    QUrl feed_url(feed->source());

    if (feed_url.isValid()) {
      m_url = feed_url.resolved(m_url).toString();
    }
  }

  // Fix datetimes in future.
  if ((fix_future_datetimes && m_createdFromFeed && m_created.toUTC() > QDateTime::currentDateTimeUtc()) ||
      (m_createdFromFeed && (!m_created.isValid() || m_created.toSecsSinceEpoch() < 0))) {
    qWarningNN << LOGSEC_CORE << "Fixing date of article" << QUOTE_W_SPACE(m_title) << "from invalid date/time"
               << QUOTE_W_SPACE_DOT(m_created);
    m_createdFromFeed = false;
    m_created = QDateTime::currentDateTimeUtc();
  }
}

Message Message::fromSqlQuery(const SqlQuery& record, const QHash<QString, Label*>& labels) {
  Message message;

  message.m_id = record.value(MSG_DB_ID_INDEX).toInt();
  message.m_isRead = record.value(MSG_DB_READ_INDEX).toBool();
  message.m_isImportant = record.value(MSG_DB_IMPORTANT_INDEX).toBool();
  message.m_isDeleted = record.value(MSG_DB_DELETED_INDEX).toBool();
  message.m_isPdeleted = record.value(MSG_DB_PDELETED_INDEX).toBool();
  message.m_feedId = record.value(MSG_DB_FEED_ID_INDEX).toInt();
  message.m_title = record.value(MSG_DB_TITLE_INDEX).toString();
  message.m_url = record.value(MSG_DB_URL_INDEX).toString();
  message.m_author = record.value(MSG_DB_AUTHOR_INDEX).toString();
  message.m_created = TextFactory::parseDateTime(record.value(MSG_DB_DCREATED_INDEX).value<qint64>());
  message.m_retrieved = TextFactory::parseDateTime(record.value(MSG_DB_DRETRIEVED_INDEX).value<qint64>());
  message.m_contents = record.value(MSG_DB_CONTENTS_INDEX).toString();
  const int stored_kind = record.value(MSG_DB_CONTENTS_KIND_INDEX).toInt();
  if (stored_kind >= int(ContentsKind::Original) && stored_kind <= int(ContentsKind::FetchedRaw)) {
    message.m_contentsKind = static_cast<ContentsKind>(stored_kind);
  }
  message.m_enclosures = Enclosures::decodeEnclosuresFromString(record.value(MSG_DB_ENCLOSURES_INDEX).toString());
  message.m_score = record.value(MSG_DB_SCORE_INDEX).toDouble();
  message.m_accountId = record.value(MSG_DB_ACCOUNT_ID_INDEX).toInt();
  message.m_customId = record.value(MSG_DB_CUSTOM_ID_INDEX).toString();
  message.m_customData = record.value(MSG_DB_CUSTOM_DATA_INDEX).toString();
  message.m_jsonDataText = record.value(MSG_DB_JSON_DATA_INDEX).toString();
  message.m_assignedLabels =
    decodeLabelCustomIds(labels, record.value(MSG_DB_LABELS_IDS).toString().split(',', SPLIT_BEHAVIOR::SkipEmptyParts));

  return message;
}

QList<Label*> Message::decodeLabelCustomIds(const QHash<QString, Label*>& labels, const QStringList& custom_ids) {
  if (labels.isEmpty() || custom_ids.isEmpty()) {
    return {};
  }

  if (custom_ids.size() == 1) {
    auto* label = labels.value(custom_ids.constFirst());
    return label == nullptr ? QList<Label*>{} : QList<Label*>{label};
  }

  const auto capacity = qMin(labels.size(), custom_ids.size());
  QList<Label*> decoded;
  QSet<Label*> seen;
  decoded.reserve(capacity);
  seen.reserve(capacity);

  for (const QString& custom_id : custom_ids) {
    auto* label = labels.value(custom_id);
    if (label == nullptr || seen.contains(label)) {
      continue;
    }

    seen.insert(label);
    decoded.append(label);
  }

  return decoded;
}

QDataStream& operator<<(QDataStream& out, const Message& my_obj) {
  out << my_obj.m_accountId << my_obj.m_customData << my_obj.m_customId << my_obj.m_feedId << my_obj.m_feedCustomId
      << my_obj.m_id << my_obj.m_isImportant << my_obj.m_isRead << my_obj.m_isDeleted << my_obj.m_isPdeleted
      << my_obj.m_score << my_obj.m_rtlBehavior;

  return out;
}

QDataStream& operator>>(QDataStream& in, Message& my_obj) {
  int account_id;
  QString custom_data;
  QString custom_id;
  int feed_id;
  int id;
  bool is_important;
  bool is_read;
  bool is_deleted;
  bool is_pdeleted;
  RtlBehavior is_rtl;
  double score;
  QString feed_custom_id;

  in >> account_id >> custom_data >> custom_id >> feed_id >> feed_custom_id >> id >> is_important >> is_read >>
    is_deleted >> is_pdeleted >> score >> is_rtl;

  my_obj.m_accountId = account_id;
  my_obj.m_customData = custom_data;
  my_obj.m_customId = custom_id;
  my_obj.m_feedId = feed_id;
  my_obj.m_feedCustomId = feed_custom_id;
  my_obj.m_id = id;
  my_obj.m_isImportant = is_important;
  my_obj.m_isRead = is_read;
  my_obj.m_isDeleted = is_deleted;
  my_obj.m_isPdeleted = is_pdeleted;
  my_obj.m_score = score;
  my_obj.m_rtlBehavior = is_rtl;
  // Processing instructions must not survive persistent state-cache loading.
  my_obj.m_overwrite = false;
  my_obj.m_filterSetDeleted = false;
  my_obj.m_customDataChanged = false;

  return in;
}

uint qHash(const Message& key, uint seed) {
  Q_UNUSED(seed)
  return (uint(key.m_accountId) * 10000) + uint(key.m_id);
}

uint qHash(const Message& key) {
  return (uint(key.m_accountId) * 10000) + uint(key.m_id);
}

MessageCategory::MessageCategory(const QString& title, QObject* parent) : QObject(parent), m_title(title) {}

MessageCategory::MessageCategory(const MessageCategory& other) {
  m_title = other.m_title;
}

/*
MessageCategory::~MessageCategory() {
  qDebugNN << LOGSEC_CORE << "Destroying article category.";
}
*/

QString MessageCategory::title() const {
  return m_title;
}

MessageCategory& MessageCategory::operator=(const MessageCategory& other) {
  m_title = other.m_title;

  return *this;
}
