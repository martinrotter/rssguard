// For license of this file, see <project-root-folder>/LICENSE.md.

#include "src/parsers/icalparser.h"

#include "src/definitions.h"

#include <librssguard/definitions/definitions.h>
#include <librssguard/exceptions/applicationexception.h>
#include <librssguard/exceptions/feedrecognizedbutfailedexception.h>
#include <librssguard/miscellaneous/application.h>
#include <librssguard/miscellaneous/settings.h>
#include <librssguard/miscellaneous/textfactory.h>

namespace {
  // Finds time zone among parameters of a property, for example "VALUE=DATE-TIME;TZID=Europe/Prague".
  QString timeZoneId(const QString& parameters) {
    static const QRegularExpression tzid(QSL("(?:^|;)TZID=(?:\"([^\"]*)\"|([^;]*))"),
                                         QRegularExpression::PatternOption::CaseInsensitiveOption);
    const auto match = tzid.match(parameters);

    return match.captured(1) + match.captured(2);
  }
} // namespace

IcalParser::IcalParser(const QString& data)
  : FeedParser(data, DataType::Other), m_iCalendar(Icalendar(m_data.toUtf8())) {
}

IcalParser::~IcalParser() {
}

QList<GuessedFeedWithIcons> IcalParser::discoverFeeds(ServiceRoot* root,
                                                      const QUrl& url,
                                                      bool deep_discovery,
                                                      const QList<DocumentWithUrl>& documents) const {
  auto base_result = FeedParser::discoverFeeds(root, url, deep_discovery, documents);

  if (!base_result.isEmpty()) {
    return base_result;
  }

  Q_UNUSED(root)

  QList<GuessedFeedWithIcons> feeds;

  // Test direct URL for a feed.
  for (const DocumentWithUrl& document : documents) {
    const NetworkResult document_result = networkResultForDocument(document, url);

    try {
      // 1.
      auto guessed_feed = guessFeed(document.m_documentData, document_result);

      feeds.append(guessed_feed);
    }
    catch (...) {
      qDebugNN << LOGSEC_STANDARD << QUOTE_W_SPACE(document_result.m_url.toString())
               << "is not a direct ICAL feed file.";
    }
  }

  return feeds;
}

GuessedFeedWithIcons IcalParser::guessFeed(const QByteArray& content, const NetworkResult& network_res) const {
  if (network_res.m_contentType.contains(QSL("text/calendar")) || content.startsWith(QSL("BEGIN").toLocal8Bit())) {
    Icalendar calendar;

    try {
      calendar = Icalendar(content);
    }
    catch (const ApplicationException& ex) {
      throw FeedRecognizedButFailedException(QObject::tr("iCalendar error '%1'").arg(ex.message()));
    }

    auto* feed = new StandardFeed();
    QList<IconLocation> icon_possible_locations;

    feed->setEncoding(QSL(DEFAULT_FEED_ENCODING));
    feed->setType(StandardFeed::Type::iCalendar);
    feed->setTitle(calendar.title());
    feed->setSource(network_res.m_url.toString());

    return {feed, icon_possible_locations};
  }
  else {
    throw ApplicationException(QObject::tr("not an iCalendar"));
  }
}

QVariantList IcalParser::objMessageElements() {
  QVariantList lst;

  for (const auto& comp : m_iCalendar.m_components) {
    lst.append(QVariant::fromValue(comp));
  }

  return lst;
}

QString IcalParser::objMessageTitle(const QVariant& msg_element) const {
  const auto comp = msg_element.value<EventComponent>();

  return comp.title();
}

QString IcalParser::objMessageUrl(const QVariant& msg_element) const {
  const auto comp = msg_element.value<EventComponent>();
  return comp.url();
}

QString IcalParser::objMessageDescription(const QVariant& msg_element) {
  const auto comp = msg_element.value<EventComponent>();

  bool has_dt;
  auto son = comp.startsOn(m_iCalendar.m_tzs, &has_dt, &m_dateTimeFormat).toLocalTime();

  QString formaton = has_dt ? QLocale().dateTimeFormat(QLocale::FormatType::LongFormat)
                            : QLocale().dateFormat(QLocale::FormatType::LongFormat);

  auto soff = comp.endsOn(m_iCalendar.m_tzs, &has_dt, &m_dateTimeFormat).toLocalTime();
  QString formatoff = has_dt ? QLocale().dateTimeFormat(QLocale::FormatType::LongFormat)
                             : QLocale().dateFormat(QLocale::FormatType::LongFormat);

  QString body = QSL("Start date/time: %2<br/>"
                     "End date/time: %3<br/>"
                     "Location: %4<br/>"
                     "UID: %5<br/>"
                     "<br/>"
                     "%1")
    .arg(comp.description(),
         QLocale().toString(son, formaton),
         QLocale().toString(soff, formatoff),
         comp.location(),
         comp.uid());

  return body;
}

QString IcalParser::objMessageAuthor(const QVariant& msg_element) const {
  const auto comp = msg_element.value<EventComponent>();

  return comp.organizer();
}

QDateTime IcalParser::objMessageDateCreated(const QVariant& msg_element) {
  const auto comp = msg_element.value<EventComponent>();

  QDateTime dat = comp.startsOn(m_iCalendar.m_tzs, nullptr, &m_dateTimeFormat);

  return dat;
}

QString IcalParser::objMessageId(const QVariant& msg_element) const {
  const auto comp = msg_element.value<EventComponent>();

  return comp.uid();
}

QString IcalParser::objMessageRawContents(const QVariant& msg_element) const {
  const auto comp = msg_element.value<EventComponent>();

  return QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(comp.properties()))
                           .toJson(QJsonDocument::JsonFormat::Indented));
}

Icalendar::Icalendar(const QByteArray& data)
  : FeedParser(QString::fromUtf8(data), FeedParser::DataType::Other) {
  if (!data.isEmpty()) {
    processLines(m_data);
  }
}

QString Icalendar::title() const {
  return m_title;
}

void Icalendar::setTitle(const QString& title) {
  m_title = title;
}

void Icalendar::processLines(const QString& data) {
  static QRegularExpression regex("^BEGIN:(\\w+)\\r?$(.+?)(?=^BEGIN|^END)",
                                  QRegularExpression::PatternOption::MultilineOption |
                                  QRegularExpression::PatternOption::DotMatchesEverythingOption);

  auto all_matches = regex.globalMatch(data);

  if (!all_matches.hasNext()) {
    throw ApplicationException(QObject::tr("required iCal data are missing"));
  }

  while (all_matches.hasNext()) {
    auto match = all_matches.next();
    QString component = match.captured(1);
    QString body = match.captured(2);

    // Root calendar component.
    if (component == QSL("VCALENDAR")) {
      processComponentCalendar(body);
    }

    if (component == QSL("VTIMEZONE")) {
      processComponentTimezone(body);
    }

    // Event component.
    if (component == QSL("VEVENT")) {
      processComponentEvent(body);
    }
  }
}

void Icalendar::processComponentCalendar(const QString& body) {
  auto tokenized = tokenizeBody(body);

  setTitle(tokenized.value(QSL("X-WR-CALNAME")).toString());
}

void Icalendar::processComponentEvent(const QString& body) {
  auto tokenized = tokenizeBody(body);

  EventComponent event;

  event.setProperties(tokenized);

  m_components.append(event);
}

void Icalendar::processComponentTimezone(const QString& body) {
  auto tokenized = tokenizeBody(body);

  QString tz_id = tokenized.value(QSL("TZID")).toString();

  if (!tz_id.isEmpty()) {
    QTimeZone tz(tz_id.toUtf8());

    if (!tz.isValid()) {
      // Calendars from Microsoft products use Windows names, for example "W. Europe Standard Time".
      tz = QTimeZone(QTimeZone::windowsIdToDefaultIanaId(tz_id.toUtf8()));
    }

    if (tz.isValid()) {
      m_tzs.insert(tz_id, tz);
    }
  }
}

QVariantMap Icalendar::tokenizeBody(const QString& body) const {
  // Property name with any number of parameters, whose values can be quoted and contain spaces.
  static const QRegularExpression property_start(QSL("^([A-Z-]+(?:;[A-Z-]+=(?:\"[^\"\\r\\n]*\"|[^\":;\\r\\n])*)*):"),
                                                 QRegularExpression::PatternOption::MultilineOption |
                                                 QRegularExpression::PatternOption::CaseInsensitiveOption);
  static const QRegularExpression folded_line(QSL("\\r?\\n[ \\t]"));
  static const QRegularExpression line_break(QSL("\\r?\\n\\s?"));

  // Long lines can be folded anywhere, also in the middle of parameters.
  const QString unfolded_body = QString(body).remove(folded_line);
  auto all_matches = property_start.globalMatch(unfolded_body);
  QVariantMap res;

  while (all_matches.hasNext()) {
    const auto match = all_matches.next();
    const auto value_end = all_matches.hasNext() ? all_matches.peekNext().capturedStart() : unfolded_body.size();
    const QString property = match.captured(1).simplified();
    QString value = unfolded_body.mid(match.capturedEnd(), value_end - match.capturedEnd());

    value = value.replace(line_break, QString());
    value = value.replace(QSL("\\n"), QSL("<br/>"));
    value = value.replace(QSL("\\,"), QSL(","));
    value = value.replace(QSL("\\;"), QSL(";"));

    res.insert(property, value);
  }

  return res;
}

QString IcalendarComponent::uid() const {
  return getPropertyValue(QSL("UID")).toString();
}

QVariantMap IcalendarComponent::properties() const {
  return m_properties;
}

void IcalendarComponent::setProperties(const QVariantMap& properties) {
  m_properties = properties;
}

QVariant IcalendarComponent::getPropertyValue(const QString& property_name) const {
  QString modifier;

  return getPropertyValue(property_name, modifier);
}

QVariant IcalendarComponent::getPropertyValue(const QString& property_name, QString& property_modifier) const {
  const auto exact = m_properties.constFind(property_name);

  if (exact != m_properties.cend()) {
    return exact.value();
  }

  if (!property_name.contains(QL1C(';'))) {
    const QString prefix = property_name + QL1C(';');
    const auto modified = m_properties.lowerBound(prefix);

    if (modified != m_properties.cend() && modified.key().startsWith(prefix)) {
      property_modifier = modified.key().mid(prefix.size());
      return modified.value();
    }
  }

  return m_properties.value(QString());
}

QDateTime IcalendarComponent::dateTimeProperty(const QString& property_name,
                                               const QMap<QString, QTimeZone>& time_zones,
                                               bool* has_dt,
                                               QString* dt_format) const {
  QString modifiers;
  const QString value = getPropertyValue(property_name, modifiers).toString();
  const auto zone = time_zones.constFind(timeZoneId(modifiers));
  QString unused_format;

  if (dt_format == nullptr) {
    dt_format = &unused_format;
  }

  // Interpret the calendar's clock time directly in its declared zone.
  if (zone != time_zones.cend() && value.size() == 15 && value.at(8) == QL1C('T')) {
    const QDate date = QDate::fromString(value.left(8), QSL("yyyyMMdd"));
    const QTime time = QTime::fromString(value.mid(9), QSL("HHmmss"));

    if (date.isValid() && time.isValid()) {
      if (has_dt != nullptr) {
        *has_dt = true;
      }

      *dt_format = QSL("yyyyMMddThhmmss");
      return QDateTime(date, time, zone.value()).toUTC();
    }
  }

  QDateTime dat = TextFactory::parseDateTime(value, dt_format);
  const bool time_initialized = dt_format->contains(QL1C('T'));

  if (has_dt != nullptr) {
    *has_dt = time_initialized;
  }

  if (time_initialized && zone != time_zones.cend()) {
#if QT_VERSION < 0x060700 // Qt < 6.7.0
    dat.setTimeSpec(Qt::TimeSpec::TimeZone);
#endif

    dat.setTimeZone(zone.value());

    return dat.toUTC();
  }
  else {
    return dat;
  }
}

QDateTime EventComponent::startsOn(const QMap<QString, QTimeZone>& time_zones, bool* had_dt, QString* dt_format) const {
  return dateTimeProperty(QSL("DTSTART"), time_zones, had_dt, dt_format);
}

QDateTime EventComponent::endsOn(const QMap<QString, QTimeZone>& time_zones, bool* had_dt, QString* dt_format) const {
  return dateTimeProperty(QSL("DTEND"), time_zones, had_dt, dt_format);
}

QString EventComponent::title() const {
  return getPropertyValue(QSL("SUMMARY")).toString();
}

QString EventComponent::url() const {
  return getPropertyValue(QSL("URL")).toString();
}

QString EventComponent::organizer() const {
  return getPropertyValue(QSL("ORGANIZER")).toString();
}

QString EventComponent::location() const {
  return getPropertyValue(QSL("LOCATION")).toString();
}

QString EventComponent::description() const {
  return getPropertyValue(QSL("DESCRIPTION")).toString();
}
