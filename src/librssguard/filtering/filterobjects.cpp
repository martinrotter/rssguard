// For license of this file, see <project-root-folder>/LICENSE.md.

#include "filtering/filterobjects.h"

#include "database/databasefactory.h"
#include "database/databasequeries.h"
#include "definitions/definitions.h"
#include "definitions/globals.h"
#include "exceptions/applicationexception.h"
#include "filtering/filteringsystem.h"
#include "miscellaneous/application.h"
#include "miscellaneous/applicationpaths.h"
#include "miscellaneous/domdocument.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/guinotificationcoordinator.h"
#include "miscellaneous/iconfactory.h"
#include "miscellaneous/iofactory.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "miscellaneous/textfactory.h"
#include "network-web/networkfactory.h"
#include "qtlinq/qtlinq.h"
#include "services/abstract/labelsnode.h"
#include "services/abstract/serviceroot.h"

#include <QElapsedTimer>
#include <QHostInfo>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

#if QT_VERSION_MAJOR < 6
#include <QQmlEngine>
#endif

FilterMechanism::FilterMechanism(QObject* parent)
  : QObject(parent) {
}

void FilterMechanism::setSystem(FilteringSystem* system) {
  m_system = system;
}

FilteringSystem* FilterMechanism::system() const {
  return m_system;
}

FilterMessage::FilterMessage(QObject* parent)
  : FilterMechanism(parent), m_message(nullptr) {
}

FilterMessage::FilterMessage(const Message& message, QObject* parent)
  : FilterMechanism(parent), m_ownedMessage(message), m_message(&m_ownedMessage.value()) {
}

void FilterMessage::setMessage(Message* message) {
  m_ownedMessage.reset();
  m_message = message;
}

bool FilterMessage::assignLabel(const QString& label_custom_id) const {
  auto lbl = qlinq::from(system()->availableLabels()).firstOrDefault([label_custom_id](Label* lbl) {
    return lbl->customId() == label_custom_id;
  });

  if (lbl.has_value()) {
    if (!m_message->m_assignedLabels.contains(lbl.value())) {
      m_message->m_assignedLabels.append(lbl.value());
    }

    return true;
  }
  else {
    return false;
  }
}

bool FilterMessage::deassignLabel(const QString& label_custom_id) const {
  auto lbl = qlinq::from(m_message->m_assignedLabels).firstOrDefault([label_custom_id](Label* lbl) {
    return lbl->customId() == label_custom_id;
  });

  if (lbl.has_value()) {
    m_message->m_assignedLabels.removeAll(lbl.value());
    return true;
  }
  else {
    return false;
  }
}

void FilterMessage::deassignAllLabels() const {
  m_message->m_assignedLabels.clear();
}

void FilterMessage::exportCategoriesToLabels(bool assign_to_message) const {
  if (system()->mode() == FilteringSystem::FiteringUseCase::ExistingArticles) {
    return;
  }

  for (QSharedPointer<MessageCategory>& cate : m_message->m_categories) {
    auto lbl = system()->filterAccount().createLabel(cate->title());

    if (assign_to_message) {
      assignLabel(lbl);
    }
  }
}

void FilterMessage::addEnclosure(const QString& url, const QString& mime_type) const {
  m_message->m_enclosures.append(QSharedPointer<MessageEnclosure>(new MessageEnclosure(url, mime_type)));
}

bool FilterMessage::removeEnclosure(int index) const {
  if (index < 0 || index >= m_message->m_enclosures.size()) {
    return false;
  }

  m_message->m_enclosures.removeAt(index);

  return true;
}

void FilterMessage::removeAllEnclosures() const {
  m_message->m_enclosures.clear();
}

QString FilterMessage::title() const {
  return m_message->m_title;
}

void FilterMessage::setTitle(const QString& title) {
  m_message->m_title = title;
}

QString FilterMessage::url() const {
  return m_message->m_url;
}

void FilterMessage::setUrl(const QString& url) {
  if (m_message->m_url != url && m_message->m_contentsKind >= Message::ContentsKind::FetchedHtml) {
    m_message->m_contentsKind = Message::ContentsKind::Adjusted;
  }

  m_message->m_url = url;
}

QString FilterMessage::author() const {
  return m_message->m_author;
}

void FilterMessage::setAuthor(const QString& author) {
  m_message->m_author = author;
}

QString FilterMessage::contents() const {
  return m_message->m_contents;
}

void FilterMessage::setContents(const QString& contents) {
  if (m_message->m_contents != contents) {
    m_message->m_contentsKind = Message::ContentsKind::Adjusted;
  }

  m_message->m_contents = contents;
}

QString FilterMessage::rawContents() const {
  return m_message->m_rawContents;
}

void FilterMessage::setRawContents(const QString& raw_contents) {
  m_message->m_rawContents = raw_contents;
}

QDateTime FilterMessage::created() const {
  return m_message->m_created;
}

void FilterMessage::setCreated(const QDateTime& created) {
  m_message->m_created = created;
}

QDateTime FilterMessage::retrieved() const {
  return m_message->m_retrieved;
}

void FilterMessage::setRetrieved(const QDateTime& retrieved) {
  m_message->m_retrieved = retrieved;
}

bool FilterMessage::createdIsMadeup() const {
  return !m_message->m_createdFromFeed;
}

void FilterMessage::setCreatedIsMadeup(bool madeup) {
  m_message->m_createdFromFeed = !madeup;
}

bool FilterMessage::isRead() const {
  return m_message->m_isRead;
}

void FilterMessage::setIsRead(bool is_read) {
  m_message->m_isRead = is_read;
}

bool FilterMessage::isImportant() const {
  return m_message->m_isImportant;
}

void FilterMessage::setIsImportant(bool is_important) {
  m_message->m_isImportant = is_important;
}

bool FilterMessage::isDeleted() const {
  return m_message->m_isDeleted;
}

void FilterMessage::setIsDeleted(bool is_deleted) {
  m_message->m_isDeleted = is_deleted;
  m_message->m_filterSetDeleted = true;
}

bool FilterMessage::overwrite() const {
  return m_message->m_overwrite;
}

void FilterMessage::setOverwrite(bool overwrite) {
  m_message->m_overwrite = overwrite;
}

double FilterMessage::score() const {
  return m_message->m_score;
}

void FilterMessage::setScore(double score) {
  m_message->m_score = std::min(MSG_SCORE_MAX, std::max(MSG_SCORE_MIN, score));
}

int FilterMessage::feedId() const {
  if (system()->feed() == nullptr || system()->feed()->customId() == QString::number(NO_PARENT_CATEGORY)) {
    return m_message->m_feedId;
  }
  else {
    return system()->feed()->id();
  }
}

QString FilterMessage::customData() const {
  return m_message->m_customData;
}

void FilterMessage::setCustomData(const QString& data) {
  m_message->m_customData = data;
  m_message->m_customDataChanged = true;
}

QJSValue FilterMessage::jsonData() const {
  auto& engine = system()->engine();
  try {
    return engine.toScriptValue(m_message->jsonData());
  }
  catch (const ApplicationException& error) {
    engine.throwError(QJSValue::TypeError, error.message());
    return {};
  }
}

void FilterMessage::setJsonData(const QJSValue& value) {
  auto& engine = system()->engine();
  const auto json = engine.globalObject().property(QSL("JSON"));
  const auto encoded = json.property(QSL("stringify")).call({value});

  if (encoded.isError()) {
    engine.throwError(QJSValue::TypeError, encoded.property(QSL("message")).toString());
    return;
  }

  const auto document = encoded.isString() ? QJsonDocument::fromJson(encoded.toString().toUtf8()) : QJsonDocument();

  if (!document.isObject()) {
    engine.throwError(QJSValue::TypeError, tr("Expected a JSON object for article JSON data."));
    return;
  }

  m_message->setJsonData(document.object());
}

QString FilterMessage::customId() const {
  return m_message->m_customId;
}

void FilterMessage::setCustomId(const QString& custom_id) {
  m_message->m_customId = custom_id;
}

int FilterMessage::id() const {
  return m_message->m_id;
}

bool jaro_winkler_can_have_distance_at_most(const QString& str1, const QString& str2, double threshold) {
  const qsizetype longer_length = std::max(str1.size(), str2.size());
  const qsizetype shorter_length = std::min(str1.size(), str2.size());

  if (longer_length == 0) {
    return threshold >= 0.0;
  }

  // Even with every character matching and the largest possible prefix bonus,
  // strings with this length ratio cannot reach the requested similarity.
  const double maximum_jaro = (double(shorter_length) / double(longer_length) + 2.0) / 3.0;
  const double maximum_prefix_bonus = std::min(qsizetype(4), shorter_length) * 0.1;
  const double minimum_distance = 1.0 - (maximum_jaro + maximum_prefix_bonus * (1.0 - maximum_jaro));

  return minimum_distance <= threshold;
}

struct JaroWinklerWorkspace {
  std::vector<bool> m_matchedCharacters;
  std::vector<QChar> m_matchingCharacters;

#ifndef QT_NO_DEBUG
  qsizetype m_callCount{0};
  qsizetype m_windowCharacterChecks{0};
#endif
};

double jaro_winkler_distance(const QString& first, const QString& second, JaroWinklerWorkspace& workspace) {
#ifndef QT_NO_DEBUG
  ++workspace.m_callCount;
#endif

  if (first == second) {
    return 0.0;
  }

  const QString* str1 = &first;
  const QString* str2 = &second;
  qsizetype len1 = str1->size();
  qsizetype len2 = str2->size();

  if (len1 < len2) {
    std::swap(str1, str2);
    std::swap(len1, len2);
  }

  if (len2 == 0) {
    return len1 == 0 ? 0.0 : 1.0;
  }

  qsizetype delta = std::max(qsizetype(1), len1 / 2) - 1;
  std::vector<bool>& flag = workspace.m_matchedCharacters;
  std::vector<QChar>& ch1_match = workspace.m_matchingCharacters;

  flag.assign(len2, false);
  ch1_match.clear();
  ch1_match.reserve(len1);

  for (qsizetype idx1 = 0; idx1 < len1; ++idx1) {
    QChar ch1 = str1->at(idx1);
    const qsizetype window_start = std::max(qsizetype(0), idx1 - delta);
    const qsizetype window_end = std::min(len2, idx1 + delta + 1);

    for (qsizetype idx2 = window_start; idx2 < window_end; ++idx2) {
#ifndef QT_NO_DEBUG
      ++workspace.m_windowCharacterChecks;
#endif

      QChar ch2 = str2->at(idx2);

      if (ch1 == ch2 && !flag[idx2]) {
        flag[idx2] = true;
        ch1_match.push_back(ch1);
        break;
      }
    }
  }

  size_t matches = ch1_match.size();

  if (matches == 0) {
    return 1.0;
  }

  size_t transpositions = 0;

  for (qsizetype idx1 = 0, idx2 = 0; idx2 < len2; ++idx2) {
    if (flag[idx2]) {
      if (str2->at(idx2) != ch1_match[idx1]) {
        ++transpositions;
      }

      ++idx1;
    }
  }

  double m = matches;
  double jaro = (m / len1 + m / len2 + (m - transpositions / 2.0) / m) / 3.0;
  qsizetype common_prefix = 0;
  const qsizetype prefix_limit = std::min(qsizetype(4), len2);

  while (common_prefix < prefix_limit && str1->at(common_prefix) == str2->at(common_prefix)) {
    ++common_prefix;
  }

  return 1.0 - (jaro + common_prefix * 0.1 * (1.0 - jaro));
}

#define JARO_WINKLER_DECIDE(attr_check, dupl_check, thres, my_msg_prop, other_msg_prop) \
        if (Globals::hasFlag(attr_check, dupl_check)) {                                       \
          double dst = jaro_winkler_distance(my_msg_prop, other_msg_prop, workspace);         \
          if (dst > thres) {                                                                  \
            continue;                                                                         \
          }                                                                                   \
        }

int FilterMessage::winklerDuplicateId(DuplicityCheck criteria, double threshold) const {
  try {
#ifndef QT_NO_DEBUG
    QElapsedTimer check_timer;
    qsizetype candidates_checked{0};
    qsizetype skipped_by_length{0};

    check_timer.start();
#endif

    const QList<FilteringSystem::DuplicateCandidate>& candidates = system()->duplicateCandidates(criteria);
    const QString message_title = title();
    JaroWinklerWorkspace workspace;

#ifndef QT_NO_DEBUG
    const auto log_check = [&](int duplicate_id) {
      qDebugNN << LOGSEC_ARTICLEFILTER << "Jaro-Winkler duplicate check for" << QUOTE_W_SPACE(message_title)
               << "examined" << NONQUOTE_W_SPACE(candidates_checked) << "of" << NONQUOTE_W_SPACE(candidates.size())
               << "candidates," << NONQUOTE_W_SPACE(skipped_by_length) << "skipped by title length,"
               << NONQUOTE_W_SPACE(workspace.m_callCount) << "Jaro comparisons and"
               << NONQUOTE_W_SPACE(workspace.m_windowCharacterChecks) << "window character checks in"
               << NONQUOTE_W_SPACE(check_timer.elapsed())
               << "milliseconds; duplicate found:" << (duplicate_id > 0 ? "yes." : "no.");
    };
#endif

    for (const FilteringSystem::DuplicateCandidate& candidate : candidates) {
#ifndef QT_NO_DEBUG
      ++candidates_checked;
#endif

      // We check similarity of each article.
      if (system()->mode() == FilteringSystem::FiteringUseCase::ExistingArticles && id() > 0 &&
          candidate.m_id == id()) {
        // NOTE: We skip this message because it is the same one.
        continue;
      }

      if (Globals::hasFlag(criteria, DuplicityCheck::SameTitle) &&
          !jaro_winkler_can_have_distance_at_most(message_title, candidate.m_title, threshold)) {
#ifndef QT_NO_DEBUG
        ++skipped_by_length;
#endif
        continue;
      }

      JARO_WINKLER_DECIDE(criteria, DuplicityCheck::SameTitle, threshold, message_title, candidate.m_title)
      JARO_WINKLER_DECIDE(criteria, DuplicityCheck::SameUrl, threshold, url(), candidate.m_url)
      JARO_WINKLER_DECIDE(criteria, DuplicityCheck::SameAuthor, threshold, author(), candidate.m_author)
      JARO_WINKLER_DECIDE(criteria,
                          DuplicityCheck::SameDateCreated,
                          threshold,
                          created().toString(),
                          candidate.m_created.toString())
      JARO_WINKLER_DECIDE(criteria, DuplicityCheck::SameCustomId, threshold, customId(), candidate.m_customId)

#ifndef QT_NO_DEBUG
      log_check(candidate.m_id);
#endif

      return candidate.m_id;
    }

#ifndef QT_NO_DEBUG
    log_check(0);
#endif
  }
  catch (const ApplicationException& ex) {
    qCriticalNN << LOGSEC_ARTICLEFILTER << "Query for undeleted articles failed:" << QUOTE_W_SPACE_DOT(ex.message());
  }

  return 0;
}

bool FilterMessage::isAlreadyInDatabaseWinkler(DuplicityCheck criteria, double threshold) const {
  return winklerDuplicateId(criteria, threshold) > 0;
}

QString FilterMessage::duplicateWhereClause(DuplicityCheck criteria, DuplicateBindValues& bind_values) const {
  QStringList where_clauses;

  // Now we construct the query according to parameter.
  if (Globals::hasFlag(criteria, DuplicityCheck::SameTitle)) {
    where_clauses.append(QSL("title = :title"));
    bind_values.append({QSL(":title"), title()});
  }

  if (Globals::hasFlag(criteria, DuplicityCheck::SameUrl)) {
    where_clauses.append(QSL("url = :url"));
    bind_values.append({QSL(":url"), url()});
  }

  if (Globals::hasFlag(criteria, DuplicityCheck::SameAuthor)) {
    where_clauses.append(QSL("author = :author"));
    bind_values.append({QSL(":author"), author()});
  }

  if (Globals::hasFlag(criteria, DuplicityCheck::SameDateCreated)) {
    where_clauses.append(QSL("date_created = :date_created"));
    bind_values.append({QSL(":date_created"), created().toMSecsSinceEpoch()});
  }

  if (Globals::hasFlag(criteria, DuplicityCheck::SameCustomId)) {
    where_clauses.append(QSL("custom_id = :custom_id"));
    bind_values.append({QSL(":custom_id"), customId()});
  }

  where_clauses.append(QSL("account_id = :account_id"));
  bind_values.append({QSL(":account_id"), system()->filterAccount().id()});

  // If we have already message stored in DB, then we also must
  // make sure that we do not match the message against itself.
  if (system()->mode() == FilteringSystem::FiteringUseCase::ExistingArticles && id() > 0) {
    where_clauses.append(QSL("id != :id"));
    bind_values.append({QSL(":id"), id()});
  }

  if (!Globals::hasFlag(criteria, DuplicityCheck::AllFeedsSameAccount)) {
    // Limit to current feed.
    where_clauses.append(QSL("feed = :feed"));
    bind_values.append({QSL(":feed"), feedId()});
  }

  return where_clauses.join(QSL(" AND "));
}

std::optional<Message> FilterMessage::databaseMessage(const QString& where_clause,
                                                      const DuplicateBindValues& bind_values) const {
  QHash<QString, Label*> labels;

  for (Label* label : std::as_const(system()->availableLabels())) {
    labels.insert(label->customId(), label);
  }

  return system()->database()->worker()->read<std::optional<Message> >([&](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.prepare(QSL("SELECT %1 FROM Messages WHERE %2 ORDER BY Messages.id DESC LIMIT 1;")
                  .arg(DatabaseQueries::messageTableAttributes().join(QSL(", ")), where_clause));

    for (const auto& bind : bind_values) {
      query.bindValue(bind.first, bind.second);
    }

    if (!query.exec(false)) {
      qWarningNN << LOGSEC_CORE << "Error when loading duplicate message via filtering system, error:"
                 << QUOTE_W_SPACE_DOT(query.lastError().text());
      return std::optional<Message>();
    }

    return query.next() ? std::optional<Message>(Message::fromSqlQuery(query, labels)) : std::optional<Message>();
  });
}

FilterMessage* FilterMessage::wrapDatabaseMessage(const Message& message) const {
  auto* wrapper = new FilterMessage(message);

  wrapper->setSystem(system());

#if QT_VERSION_MAJOR < 6
  QQmlEngine::setObjectOwnership(wrapper, QQmlEngine::JavaScriptOwnership);
#else
  QJSEngine::setObjectOwnership(wrapper, QJSEngine::JavaScriptOwnership);
#endif

  return wrapper;
}

QObject* FilterMessage::getArticleFromDatabaseWinkler(DuplicityCheck criteria, double threshold) const {
  const int duplicate_id = winklerDuplicateId(criteria, threshold);

  if (duplicate_id <= 0) {
    return nullptr;
  }

  const auto message = databaseMessage(QSL("Messages.id = :message_id"), {{QSL(":message_id"), duplicate_id}});

  return message.has_value() ? wrapDatabaseMessage(message.value()) : nullptr;
}

QObject* FilterMessage::getArticleFromDatabase(DuplicityCheck criteria) const {
  DuplicateBindValues bind_values;
  const auto message = databaseMessage(duplicateWhereClause(criteria, bind_values), bind_values);

  return message.has_value() ? wrapDatabaseMessage(message.value()) : nullptr;
}

bool FilterMessage::isAlreadyInDatabase(DuplicityCheck criteria) const {
  DuplicateBindValues bind_values;
  const QString where_clause = duplicateWhereClause(criteria, bind_values);
  const QString full_query = QSL("SELECT 1 FROM Messages WHERE ") + where_clause + QSL(" LIMIT 1;");
  bool res = system()->database()->worker()->read<bool>([&](const QSqlDatabase& db) {
    SqlQuery q(db);
    q.prepare(full_query);

    for (const auto& bind : std::as_const(bind_values)) {
      q.bindValue(bind.first, bind.second);
    }

    if (q.exec(false) && q.next()) {
      qDebugNN << LOGSEC_CORE << "Message" << QUOTE_W_SPACE(title())
               << "was identified as duplicate by filter script.";
      return true;
    }
    else if (q.lastError().isValid()) {
      qWarningNN << LOGSEC_CORE << "Error when checking for duplicate messages via filtering system, error:"
                 << QUOTE_W_SPACE_DOT(q.lastError().text());
    }

    return false;
  });

  return res;
}

bool FilterMessage::fetchFullContents(bool plain_text_only) {
  QUrl url = m_message->m_url;

  if (!url.isValid() || url.isEmpty()) {
    qWarningNN << LOGSEC_CORE << "Cannot call article extractor with empty or invalid URL.";
    return false;
  }

  try {
    const auto format = plain_text_only ? ArticleFetchFormat::PlainText : ArticleFetchFormat::ReadableHtml;
    m_message->setFetchedContents(FeedReader::getFullArticle(system()->feed(), url, format), format);
    return true;
  }
  catch (const ApplicationException& ex) {
    qWarningNN << LOGSEC_CORE << "Error" << QUOTE_W_SPACE(ex.message()) << "when calling article extractor for URL"
               << QUOTE_W_SPACE_DOT(m_message->m_url);
    return false;
  }
}

QList<Label*> FilterMessage::assignedLabels() const {
  return m_message->m_assignedLabels;
}

QList<MessageCategory*> FilterMessage::categories() const {
  auto cats = m_message->m_categories;
  auto categories = qlinq::from(cats)
    .select([](const QSharedPointer<MessageCategory>& cat) {
    return cat.data();
  })
    .toList();

  return categories;
}

QList<MessageEnclosure*> FilterMessage::enclosures() const {
  auto enc = m_message->m_enclosures;
  auto enclosures = qlinq::from(enc)
    .select([](const QSharedPointer<MessageEnclosure>& cat) {
    return cat.data();
  })
    .toList();

  return enclosures;
}

bool FilterMessage::hasEnclosures() const {
  return !m_message->m_enclosures.isEmpty();
}

FilterUtils::FilterUtils(QObject* parent)
  : FilterMechanism(parent) {
}

FilterUtils::~FilterUtils() {
  qDebugNN << "Destroying FilterUtils instance.";
}

QString FilterUtils::hostname() const {
  return QHostInfo::localHostName();
}

QString jsonEscapeString(const QString& s) {
  return QString(QJsonDocument(QJsonArray() << s).toJson(QJsonDocument::JsonFormat::Compact)).mid(2).chopped(2);
}

QString jsonProcessXmlElement(const QDomElement& elem) {
  QStringList attrs;

  for (int i = 0; i < elem.attributes().size(); i++) {
    attrs << QSL("\"%1\": \"%2\"")
      .arg(jsonEscapeString(elem.attributes().item(i).toAttr().name()),
           jsonEscapeString(elem.attributes().item(i).toAttr().value()));
  }

  QStringList elems;
  QString elem_text;

  for (int i = 0; i < elem.childNodes().size(); i++) {
    QDomNode el = elem.childNodes().at(i);

    if (el.isText()) {
      elem_text = jsonEscapeString(el.nodeValue());
    }

    if (!el.isElement()) {
      continue;
    }

    elems << QSL("\"%1\": %2").arg(el.toElement().tagName(), jsonProcessXmlElement(el.toElement()));
  }

  QString str;

  if (!elems.isEmpty() && !attrs.isEmpty()) {
    str =
      QSL("{%1, %2, %3}").arg(attrs.join(QSL(",\n")), elems.join(QSL(",\n")), QSL("\"__text\": \"%1\"").arg(elem_text));
  }
  else if (!elems.isEmpty()) {
    str = QSL("{%1, %2}").arg(elems.join(QSL(",\n")), QSL("\"__text\": \"%1\"").arg(elem_text));
  }
  else if (!attrs.isEmpty()) {
    str = QSL("{%1, %2}").arg(attrs.join(QSL(",\n")), QSL("\"__text\": \"%1\"").arg(elem_text));
  }
  else {
    str = QSL("{%1}").arg(QSL("\"__text\": \"%1\"").arg(elem_text));
  }

  return str;
}

QString FilterUtils::fromXmlToJson(const QString& xml) const {
  DomDocument xml_doc;

  if (!xml_doc.setContent(xml, true)) {
    return {};
  }

  QString json = QSL("%1").arg(jsonProcessXmlElement(xml_doc.documentElement()));

  return QSL("{\"%1\": %2}").arg(xml_doc.documentElement().tagName(), json);
}

QDateTime FilterUtils::parseDateTime(const QString& dat) const {
  return TextFactory::parseDateTime(dat);
}

QByteArray FilterUtils::readFile(const QString& filename) const {
  return IOFactory::readFile(filename);
}

void FilterUtils::writeFile(const QString& filename, const QByteArray& data) const {
  IOFactory::writeFile(filename, data);
}

QString FilterUtils::readTextFile(const QString& filename) const {
  return QString::fromUtf8(IOFactory::readFile(filename));
}

void FilterUtils::writeTextFile(const QString& filename, const QString& data) const {
  IOFactory::writeFile(filename, data.toUtf8());
}

QVariantMap FilterUtils::httpRequest(const QString& url,
                                     const QString& method,
                                     const QJSValue& body,
                                     const QVariantMap& headers,
                                     int timeout_ms) const {
  auto& engine = system()->engine();
  const QUrl target(url);

  if (url.trimmed().isEmpty() || !target.isValid() || target.host().isEmpty() ||
      (target.scheme() != QSL("http") && target.scheme() != QSL("https"))) {
    engine.throwError(QJSValue::URIError, tr("invalid URL '%1'").arg(url));
    return {};
  }

  QByteArray input_data;

  if (body.isString()) {
    input_data = body.toString().toUtf8();
  }
  else if (!body.isUndefined() && !body.isNull()) {
    const QVariant body_variant = body.toVariant();

    if (body_variant.userType() != QMetaType::Type::QByteArray) {
      engine.throwError(QJSValue::TypeError, tr("HTTP request body must be string or ArrayBuffer"));
      return {};
    }

    input_data = body_variant.toByteArray();
  }

  QList<QPair<QByteArray, QByteArray> > request_headers;

  for (auto it = headers.cbegin(); it != headers.cend(); ++it) {
    request_headers.append({it.key().toUtf8(), it.value().toString().toUtf8()});
  }

  const QByteArray verb = method.trimmed().isEmpty() ? QByteArrayLiteral("GET") : method.trimmed().toUpper().toUtf8();
  QNetworkAccessManager::Operation operation = QNetworkAccessManager::Operation::CustomOperation;
  NetworkFactory::HttpRequestOptions options;

  if (verb == "GET") {
    operation = QNetworkAccessManager::Operation::GetOperation;
  }
  else if (verb == "HEAD") {
    operation = QNetworkAccessManager::Operation::HeadOperation;
  }
  else if (verb == "POST") {
    operation = QNetworkAccessManager::Operation::PostOperation;
  }
  else if (verb == "PUT") {
    operation = QNetworkAccessManager::Operation::PutOperation;
  }
  else if (verb == "DELETE" && input_data.isEmpty()) {
    operation = QNetworkAccessManager::Operation::DeleteOperation;
  }
  else {
    // Also DELETE with body, which needs custom request to be sent.
    options.m_customMethod = verb;
  }

  const int timeout =
    timeout_ms > 0 ? timeout_ms : qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::UpdateTimeout)).toInt();
  const QNetworkProxy proxy = system()->account() != nullptr ? system()->account()->networkProxy()
                                                             : QNetworkProxy(QNetworkProxy::ProxyType::DefaultProxy);
  QByteArray output;
  const NetworkResult result = NetworkFactory::performNetworkOperation(url,
                                                                       timeout,
                                                                       input_data,
                                                                       output,
                                                                       operation,
                                                                       request_headers,
                                                                       false,
                                                                       {},
                                                                       {},
                                                                       proxy,
                                                                       NetworkFactory::Http2Status::DontSet,
                                                                       NetworkFactory::CookiePolicy::UseSharedCookieJar,
                                                                       options);

  // QNetworkReply errors below 200 are connection-level errors (refused connection,
  // timeout, too many redirects, ...), for those we have no usable HTTP response.
  // Errors 200 and above map HTTP statuses which script can inspect itself.
  if (result.m_httpCode <= 0 ||
      (result.m_networkError != QNetworkReply::NetworkError::NoError && int(result.m_networkError) < 200)) {
    const QString error = tr("%1 request to '%2' failed: %3")
      .arg(QString::fromLatin1(verb), url, NetworkFactory::networkErrorText(result.m_networkError));

    qWarningNN << LOGSEC_JS << error;
    engine.throwError(QJSValue::GenericError, error);
    return {};
  }

  QVariantMap response_headers;

  for (auto it = result.m_headers.cbegin(); it != result.m_headers.cend(); ++it) {
    response_headers.insert(it.key(), it.value());
  }

  return {{QSL("status"), result.m_httpCode},
    {QSL("url"), result.m_url.toString()},
    {QSL("contentType"), result.m_contentType},
    {QSL("headers"), response_headers},
    {QSL("data"), output}};
}

QString FilterUtils::fromUrlToJson(const QString& url, int timeout_ms) const {
  auto& engine = system()->engine();
  const QVariantMap response = httpRequest(url, QSL("GET"), QJSValue(), {}, timeout_ms);

  if (response.isEmpty()) {
    // Error was already thrown.
    return {};
  }

  const int status = response.value(QSL("status")).toInt();

  if (status < 200 || status > 299) {
    engine.throwError(QJSValue::GenericError,
                      tr("GET request to '%1' failed with HTTP status %2").arg(url).arg(status));
    return {};
  }

  const QString text =
    decodeText(response.value(QSL("data")).toByteArray(), response.value(QSL("contentType")).toString());
  QJsonParseError json_error;

  QJsonDocument::fromJson(text.toUtf8(), &json_error);

  if (json_error.error != QJsonParseError::ParseError::NoError) {
    engine.throwError(QJSValue::SyntaxError,
                      tr("response from '%1' is not valid JSON: %2").arg(url, json_error.errorString()));
    return {};
  }

  return text;
}

QString FilterUtils::effectiveCharset(const QString& charset) const {
  static const QRegularExpression charset_param(QSL("charset\\s*=\\s*\"?([^\";\\s]+)"),
                                                QRegularExpression::PatternOption::CaseInsensitiveOption);

  // Accept both plain charset name and whole Content-Type value.
  if (charset.contains(QL1C(';')) || charset.contains(QL1C('/'))) {
    const auto match = charset_param.match(charset);
    return match.hasMatch() ? match.captured(1) : QString();
  }

  return charset.trimmed();
}

QString FilterUtils::decodeText(const QByteArray& data, const QString& charset) const {
  const QString encoding = effectiveCharset(charset);

  if (data.isEmpty() || encoding.isEmpty() || encoding.compare(QSL("utf-8"),
                                                               Qt::CaseSensitivity::CaseInsensitive) == 0 ||
      encoding.compare(QSL("utf8"), Qt::CaseSensitivity::CaseInsensitive) == 0) {
    return QString::fromUtf8(data);
  }

  const QString decoded = TextFactory::fromEncoding(data, encoding);

  if (decoded.isEmpty()) {
    qWarningNN << LOGSEC_JS << "Cannot decode text with charset" << QUOTE_W_SPACE(encoding) << "falling back to UTF-8.";
    return QString::fromUtf8(data);
  }

  return decoded;
}

QByteArray FilterUtils::encodeText(const QString& text, const QString& charset) const {
  const QString encoding = effectiveCharset(charset);

  if (text.isEmpty() || encoding.isEmpty() || encoding.compare(QSL("utf-8"),
                                                               Qt::CaseSensitivity::CaseInsensitive) == 0 ||
      encoding.compare(QSL("utf8"), Qt::CaseSensitivity::CaseInsensitive) == 0) {
    return text.toUtf8();
  }

  const QByteArray encoded = TextFactory::toEncoding(text, encoding);

  if (encoded.isEmpty()) {
    qWarningNN << LOGSEC_JS << "Cannot encode text with charset" << QUOTE_W_SPACE(encoding) << "falling back to UTF-8.";
    return text.toUtf8();
  }

  return encoded;
}

QString FilterFs::runExecutableGetOutput(const QString& executable,
                                         const QStringList& arguments,
                                         const QString& stdin_data,
                                         const QString& working_directory) const {
  try {
    auto res =
      IOFactory::startProcessGetOutput(executable,
                                       arguments,
                                       stdin_data,
                                       working_directory.isEmpty() ? system()->applicationPaths()->userDataFolder()
                                                                   : working_directory);

    return res;
  }
  catch (const ApplicationException& ex) {
    return ex.message();
  }
}

void FilterFs::runExecutable(const QString& executable,
                             const QStringList& arguments,
                             const QString& stdin_data,
                             const QString& working_directory) const {
  try {
    IOFactory::startProcessDetached(executable,
                                    arguments,
                                    stdin_data,
                                    working_directory.isEmpty() ? system()->applicationPaths()->userDataFolder()
                                                                : working_directory);
  }
  catch (const ApplicationException& ex) {
    qCriticalNN << LOGSEC_JS << "Error when running executable:" << QUOTE_W_SPACE_DOT(ex.message());
  }
}

QString FilterAccount::findLabel(const QString& label_title) const {
  auto found_lbl = qlinq::from(system()->availableLabels()).firstOrDefault([label_title](Label* lbl) {
    return lbl->title().toLower() == label_title.toLower();
  });

  if (!found_lbl.has_value()) {
    qWarningNN << LOGSEC_CORE << "Label with title" << QUOTE_W_SPACE(label_title) << "not found.";
  }

  return found_lbl.has_value() ? found_lbl.value()->customId() : QString();
}

QString FilterAccount::createLabel(const QString& label_title, const QString& hex_color) {
  QString lbl_id = findLabel(label_title);

  if (!lbl_id.isEmpty()) {
    // Label exists.
    return lbl_id;
  }

  if (!Globals::hasFlag(system()->account()->supportedLabelOperations(), ServiceRoot::LabelOperation::Adding)) {
    qWarningNN << LOGSEC_CORE << "This account does not support creating labels.";
    return nullptr;
  }

  Label* new_lbl = nullptr;

  try {
    auto icon_color = IconFactory::fromColor(hex_color.isEmpty() ? TextFactory::generateRandomColor() : hex_color);

    new_lbl = new Label(label_title, icon_color);

    system()->database()->worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::createLabel(system()->icons(), db, new_lbl, system()->account()->accountId());
    });

    system()->account()->requestItemReassignment(new_lbl, system()->account()->labelsNode(), true);
    system()->availableLabels().append(new_lbl);

    return new_lbl->customId();
  }
  catch (const ApplicationException& ex) {
    qCriticalNN << LOGSEC_CORE << "Cannot create label:" << QUOTE_W_SPACE_DOT(ex.message());

    if (new_lbl != nullptr) {
      new_lbl->deleteLater();
    }
  }

  return {};
}

void FilterApp::showNotification(const QString& title, const QString& text) {
  system()->guiNotifications()->showGuiMessage(Notification::Event::GeneralEvent,
                                               GuiMessage(title, text),
                                               {},
                                               {},
                                               nullptr);
}

void FilterApp::log(const QString& message) {
  qWarningNN << LOGSEC_ARTICLEFILTER << message;
  emit logged(message);
}

QList<Label*> FilterAccount::availableLabels() const {
  return system()->availableLabels();
}

QString FilterFeed::title() const {
  return system()->feed() != nullptr ? system()->feed()->title() : QString();
}

QString FilterFeed::customId() const {
  return system()->feed() != nullptr ? system()->feed()->customId() : QString();
}

FilterRun::FilterRun(QObject* parent)
  : FilterMechanism(parent), m_indexOfCurrentFilter(0), m_totalCountOfFilters(0), m_numberOfAcceptedMessages(0) {
}

int FilterRun::numberOfAcceptedMessages() const {
  return m_numberOfAcceptedMessages;
}

void FilterRun::incrementNumberOfAcceptedMessages() {
  m_numberOfAcceptedMessages++;
}

int FilterRun::indexOfCurrentFilter() const {
  return m_indexOfCurrentFilter;
}

void FilterRun::setIndexOfCurrentFilter(int idx) {
  m_indexOfCurrentFilter = idx;
}

int FilterRun::totalCountOfFilters() const {
  return m_totalCountOfFilters;
}

void FilterRun::setTotalCountOfFilters(int total) {
  m_totalCountOfFilters = total;
}

QString FilterAccount::title() const {
  return system()->account()->title();
}

int FilterAccount::id() const {
  return system()->account() != nullptr ? system()->account()->accountId() : NO_PARENT_CATEGORY;
}
