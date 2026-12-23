// For license of this file, see <project-root-folder>/LICENSE.md.

#include "src/standardfeed.h"

#include "src/definitions.h"
#include "src/gui/formstandardfeeddetails.h"
#include "src/parsers/atomparser.h"
#include "src/parsers/gemlogparser.h"
#include "src/parsers/icalparser.h"
#include "src/parsers/jsonparser.h"
#include "src/parsers/mediawikiparser.h"
#include "src/parsers/rdfparser.h"
#include "src/parsers/rssparser.h"
#include "src/parsers/sitemapparser.h"
#include "src/parsers/wordpressjsonparser.h"
#include "src/standardserviceroot.h"

#include <librssguard/database/databasefactory.h>
#include <librssguard/database/databasequeries.h>
#include <librssguard/definitions/definitions.h>
#include <librssguard/exceptions/applicationexception.h>
#include <librssguard/exceptions/feedrecognizedbutfailedexception.h>
#include <librssguard/exceptions/networkexception.h>
#include <librssguard/exceptions/scriptexception.h>
#include <librssguard/miscellaneous/iofactory.h>
#include <librssguard/miscellaneous/settings.h>
#include <librssguard/miscellaneous/settingskeys.h>
#include <librssguard/miscellaneous/textfactory.h>

#if defined(ENABLE_COMPRESSED_SITEMAP)
#include "src/3rd-party/qcompressor/qcompressor.h"
#endif

#include <QCommandLineParser>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPixmap>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScopedPointer>
#include <QStringLiteral>
#include <QVariant>
#include <QXmlStreamReader>
#include <QtGlobal>

StandardFeed::StandardFeed(RootItem* parent_item)
  : Feed(parent_item) {
  m_type = Type::Rss0X;
  m_sourceType = SourceType::Url;
  m_encoding = m_postProcessScript = QString();

  m_protection = NetworkFactory::NetworkAuthentication::NoAuthentication;
  m_username = QString();
  m_password = QString();
  m_httpHeaders = {};
  m_dontUseRawXmlSaving = false;
  m_http2Status = NetworkFactory::Http2Status::DontSet;
  m_ignoreCookies = false;
  m_fetchCommentsEnabled = false;
  m_reportAsBrokenIfEmpty = false;
  m_updateTimeout = 0;
  m_useAccountProxy = true;
  m_publishedInsteadOfUpdatedTime = ArticleDateTimeBehavior::Published;
}

StandardFeed::StandardFeed(const StandardFeed& other)
  : Feed(other) {
  m_customDatabaseData = other.m_customDatabaseData;
  m_type = other.type();
  m_postProcessScript = other.postProcessScript();
  m_sourceType = other.sourceType();
  m_encoding = other.encoding();
  m_protection = other.protection();
  m_username = other.username();
  m_password = other.password();
  m_dontUseRawXmlSaving = other.dontUseRawXmlSaving();
  m_fetchCommentsEnabled = other.fetchCommentsEnabled();
  m_reportAsBrokenIfEmpty = other.reportAsBrokenIfEmpty();
  m_updateTimeout = other.updateTimeout();
  m_httpHeaders = other.httpHeaders();
  m_http2Status = other.http2Status();
  m_ignoreCookies = other.ignoreCookies();
  m_proxy = other.networkProxy();
  m_useAccountProxy = other.useAccountProxy();
  m_contentFormat = other.contentFormat();
  m_articleDownloadTiming = other.articleDownloadTiming();
  m_publishedInsteadOfUpdatedTime = other.publishedInsteadOfUpdatedTime();
  m_proxyExtraDomains = other.proxyExtraDomains();
}

std::unique_ptr<StandardFeed> StandardFeed::cloneConfiguration() const {
  auto copy = std::make_unique<StandardFeed>();
  copy->setTitle(title());
  copy->setDescription(description());
  copy->setIcon(icon());
  copy->setSource(source());
  copy->setAutoUpdateType(autoUpdateType());
  copy->setAutoUpdateInterval(autoUpdateInterval());
  copy->setOpenArticlesDirectly(openArticlesDirectly());
  copy->setArticleIgnoreLimit(articleIgnoreLimit());
  copy->setRtlBehavior(rtlBehavior());
  copy->setIsSwitchedOff(isSwitchedOff());
  copy->setIsQuiet(isQuiet());
  copy->setExcludesFromGlobalUnreadCount(excludesFromGlobalUnreadCount());
  copy->setCustomDatabaseData(withSerializedSettings({}));
  return copy;
}

QString StandardFeed::additionalTooltip() const {
  const bool ignore_all_cookies =
    qApp->settings()->value(GROUP(Network), SETTING(Network::IgnoreAllCookies)).toBool();

  QString source_str = tr("Encoding: %1\n"
                          "Type: %2\n"
                          "Post-processing script: %3\n"
                          "Use raw XML saving: %4\n"
                          "Fetch article comments: %5\n"
                          "HTTP/2: %6\n"
                          "Ignore cookies: %7\n"
                          "Report empty feed as broken: %8\n"
                          "Feed timeout: %9\n"
                          "Content format: %10")
    .arg(encoding(),
         StandardFeed::typeToString(type()),
         m_postProcessScript.isEmpty() ? QSL("-") : m_postProcessScript,
         !dontUseRawXmlSaving() ? tr("yes") : tr("no"),
         fetchCommentsEnabled() ? tr("yes") : tr("no"),
         getHttpDescription(),
         ignore_all_cookies ? tr("yes (application setting)")
                                                 : (ignoreCookies() ? tr("yes") : tr("no")),
         reportAsBrokenIfEmpty() ? tr("yes") : tr("no"),
         updateTimeout() > 0 ? tr("%1 ms").arg(updateTimeout()) : tr("application default"),
         contentFormatLabel(contentFormat(), /*inline_label=*/ true));

  return source_str + QSL("\n\n") + Feed::additionalTooltip();
}

NetworkFactory::Http2Status StandardFeed::http2Status() const {
  return m_http2Status;
}

void StandardFeed::setHttp2Status(NetworkFactory::Http2Status status) {
  m_http2Status = status;
}

bool StandardFeed::ignoreCookies() const {
  return m_ignoreCookies;
}

void StandardFeed::setIgnoreCookies(bool ignore_cookies) {
  m_ignoreCookies = ignore_cookies;
}

bool StandardFeed::reportAsBrokenIfEmpty() const {
  return m_reportAsBrokenIfEmpty;
}

void StandardFeed::setReportAsBrokenIfEmpty(bool report) {
  m_reportAsBrokenIfEmpty = report;
}

int StandardFeed::updateTimeout() const {
  return m_updateTimeout;
}

void StandardFeed::setUpdateTimeout(int timeout) {
  m_updateTimeout = qMax(0, timeout);
}

bool StandardFeed::canBeDeleted() const {
  return true;
}

StandardServiceRoot* StandardFeed::serviceRoot() const {
  return qobject_cast<StandardServiceRoot*>(account());
}

void StandardFeed::deleteItem() {
  removeItself();
  serviceRoot()->requestItemRemoval(this, false);
}

NetworkFactory::NetworkAuthentication StandardFeed::protection() const {
  return m_protection;
}

void StandardFeed::setProtection(NetworkFactory::NetworkAuthentication protect) {
  m_protection = protect;
}

QString StandardFeed::username() const {
  return m_username;
}

void StandardFeed::setUsername(const QString& username) {
  m_username = username;
}

QString StandardFeed::password() const {
  return m_password;
}

void StandardFeed::setPassword(const QString& password) {
  m_password = password;
}

QVariantHash StandardFeed::customDatabaseData() const {
  return withSerializedSettings(m_customDatabaseData);
}

QVariantHash StandardFeed::withSerializedSettings(QVariantHash data) const {
  data[QSL("source_type")] = int(sourceType());
  data[QSL("type")] = int(type());
  data[QSL("encoding")] = encoding();
  data[QSL("post_process")] = postProcessScript();
  data[QSL("protected")] = int(protection());
  data[QSL("username")] = username();
  data[QSL("password")] = TextFactory::encrypt(password());
  data[QSL("fetch_comments")] = fetchCommentsEnabled();
  data[QSL("dont_use_raw_xml_saving")] = dontUseRawXmlSaving();
  data[QSL("http_headers")] = httpHeaders();
  data[QSL("http2_status")] = int(http2Status());
  data[QSL("ignore_cookies")] = ignoreCookies();
  data[QSL("report_as_broken_if_empty")] = reportAsBrokenIfEmpty();
  data[QSL("update_timeout")] = updateTimeout();
  data[QSL("use_account_proxy")] = useAccountProxy();

  data[QSL("content_format")] = int(contentFormat());
  data[QSL("article_download_timing")] = int(articleDownloadTiming());
  data.remove(QSL("fetch_full_articles_on_open"));
  data.remove(QSL("fetch_full_articles"));
  data.remove(QSL("fetch_full_articles_plain_text"));

  data[QSL("published_instead_of_updated")] = int(publishedInsteadOfUpdatedTime());

  data[QSL("proxy_type")] = int(networkProxy().type());
  data[QSL("proxy_host")] = networkProxy().hostName();
  data[QSL("proxy_port")] = networkProxy().port();
  data[QSL("proxy_username")] = networkProxy().user();
  data[QSL("proxy_password")] = TextFactory::encrypt(networkProxy().password());
  data[QSL("proxy_extra_domains")] = proxyExtraDomains();

  return data;
}

void StandardFeed::setCustomDatabaseData(const QVariantHash& data) {
  m_customDatabaseData = data;

  setSourceType(SourceType(data[QSL("source_type")].toInt()));
  setType(Type(data[QSL("type")].toInt()));
  setEncoding(data[QSL("encoding")].toString());
  setPostProcessScript(data[QSL("post_process")].toString());
  setProtection(NetworkFactory::NetworkAuthentication(data[QSL("protected")].toInt()));
  setUsername(data[QSL("username")].toString());
  setPassword(TextFactory::decrypt(data[QSL("password")].toString()));
  setFetchCommentsEnabled(data[QSL("fetch_comments")].toBool());
  setDontUseRawXmlSaving(data[QSL("dont_use_raw_xml_saving")].toBool());
  setHttpHeaders(data[QSL("http_headers")].toHash());
  setHttp2Status(NetworkFactory::Http2Status(data[QSL("http2_status")].toInt()));
  setIgnoreCookies(data[QSL("ignore_cookies")].toBool());
  setReportAsBrokenIfEmpty(data[QSL("report_as_broken_if_empty")].toBool());
  setUpdateTimeout(data[QSL("update_timeout")].toInt());

  const int format = data.value(QSL("content_format")).toInt();
  setContentFormat(format >= int(ContentFormat::Original) && format <= int(ContentFormat::PlainText)
                     ? ContentFormat(format)
                     : ContentFormat::Original);

  const int timing = data.value(QSL("article_download_timing")).toInt();
  setArticleDownloadTiming(timing == int(ArticleDownloadTiming::OnOpen) ? ArticleDownloadTiming::OnOpen
                                                                        : ArticleDownloadTiming::DuringRefresh);

  setPublishedInsteadOfUpdatedTime(static_cast<ArticleDateTimeBehavior>(data[QSL("published_instead_of_updated")]
                                                                        .toInt()));

  setUseAccountProxy(data[QSL("use_account_proxy")].toBool());

  QNetworkProxy proxy(static_cast<QNetworkProxy::ProxyType>(data[QSL("proxy_type")].toInt()),
                      data[QSL("proxy_host")].toString(),
                      data[QSL("proxy_port")].toInt(),
                      data[QSL("proxy_username")].toString(),
                      TextFactory::decrypt(data[QSL("proxy_password")].toString()));

  setNetworkProxy(proxy);
  setProxyExtraDomains(data[QSL("proxy_extra_domains")].toStringList());
}

QString StandardFeed::typeToString(StandardFeed::Type type) {
  switch (type) {
    case Type::Atom10:
      return QSL("ATOM 1.0");

    case Type::Rdf:
      return QSL("RDF (RSS 1.0)");

    case Type::Rss0X:
      return QSL("RSS 0.91/0.92/0.93");

    case Type::Json:
      return QSL("JSON 1.0/1.1");

    case Type::WordpressJson:
      return QSL("JSON Wordpress");

    case Type::MediaWiki:
      return QSL("MediaWiki");

    case Type::Sitemap:
      return QSL("Sitemap");

    case Type::iCalendar:
      return QSL("iCalendar");

    case Type::Gemlog:
      return QSL("Gemlog");

    case Type::Rss2X:
    default:
      return QSL("RSS 2.0/2.0.1");
  }
}

QString StandardFeed::sourceTypeToString(StandardFeed::SourceType type) {
  switch (type) {
    case StandardFeed::SourceType::Url:
      return QSL("URL");

    case StandardFeed::SourceType::Script:
      return tr("Script");

    case StandardFeed::SourceType::LocalFile:
      return tr("Local file");

    default:
      return tr("Unknown");
  }
}

FeedIconRequest StandardFeed::metadataRequest() const {
  FeedIconRequest request;
  request.m_sourceType = sourceType();
  request.m_source = source();
  request.m_postProcessScript = postProcessScript();
  request.m_protection = protection();
  request.m_username = username();
  request.m_password = password();
  request.m_headers = httpHeadersToList(httpHeaders());
  request.m_proxy = useAccountProxy() ? account()->networkProxy() : networkProxy();
  request.m_http2Status = http2Status();
  request.m_ignoreCookies = ignoreCookies();
  request.m_timeout = qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::UpdateTimeout)).toInt();
  return request;
}

StandardFeed::Metadata StandardFeed::fetchMetadata(const FeedIconRequest& request, StandardServiceRoot& account) {
  QList<IconLocation> candidates;
  const auto guessed = guessFeed(request.m_sourceType,
                                 request.m_source,
                                 request.m_postProcessScript,
                                 &account,
                                 request.m_protection,
                                 false,
                                 request.m_username,
                                 request.m_password,
                                 request.m_headers,
                                 request.m_proxy,
                                 request.m_http2Status,
                                 request.m_ignoreCookies,
                                 &candidates,
                                 request.m_timeout);
  const QScopedPointer<StandardFeed> parsed(guessed.first);
  QString source = parsed->source();

  if (source.isEmpty() && guessed.second.m_url.isValid()) {
    source = guessed.second.m_url.toString();
  }

  const QImage icon = FeedParser::fetchFeedIcon(candidates,
                                                request.m_sourceType,
                                                request.m_source,
                                                request.m_headers,
                                                request.m_proxy,
                                                nullptr,
                                                request.m_timeout,
                                                request.m_http2Status,
                                                request.m_ignoreCookies);
  return {parsed->title(), parsed->description(), parsed->type(), parsed->encoding(), source, icon};
}

void StandardFeed::applyMetadata(const Metadata& metadata) {
  const QString previous_source = source();
  const Type previous_type = type();
  const QString previous_encoding = encoding();
  setTitle(metadata.m_title);
  setDescription(metadata.m_description);
  setType(metadata.m_type);
  setEncoding(metadata.m_encoding);
  setIcon(metadata.m_icon.isNull() ? QIcon() : QIcon(QPixmap::fromImage(metadata.m_icon)));

  if (!metadata.m_source.isEmpty()) {
    setSource(metadata.m_source);
  }

  if (source() != previous_source || type() != previous_type || encoding() != previous_encoding) {
    setLastEtag({});
  }

  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::createOverwriteFeed(db, this, account()->accountId(), parent()->id());
  });
}

QString StandardFeed::postProcessScript() const {
  return m_postProcessScript;
}

void StandardFeed::setPostProcessScript(const QString& post_process_script) {
  m_postProcessScript = post_process_script;
}

StandardFeed::SourceType StandardFeed::sourceType() const {
  return m_sourceType;
}

void StandardFeed::setSourceType(SourceType source_type) {
  m_sourceType = source_type;
}

QPair<StandardFeed*, NetworkResult> StandardFeed::guessFeed(StandardFeed::SourceType source_type,
                                                            const QString& source,
                                                            const QString& post_process_script,
                                                            StandardServiceRoot* account,
                                                            NetworkFactory::NetworkFactory::NetworkAuthentication
                                                            protection,
                                                            bool fetch_icons,
                                                            const QString& username,
                                                            const QString& password,
                                                            const QList<QPair<QByteArray, QByteArray> >& http_headers,
                                                            const QNetworkProxy& custom_proxy,
                                                            NetworkFactory::Http2Status http2_status,
                                                            bool ignore_cookies,
                                                            QList<IconLocation>* icon_candidates,
                                                            int timeout) {
  if (timeout <= 0) {
    timeout = qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::UpdateTimeout)).toInt();
  }

  QByteArray feed_contents;
  NetworkResult network_result;

  if (source_type == StandardFeed::SourceType::Url) {
    QString host = QUrl(source).host();

    if (account != nullptr) {
      account->spaceHost(host, source);
    }

    QList<QPair<QByteArray, QByteArray> > headers = http_headers;
    headers << NetworkFactory::generateBasicAuthHeader(protection, username, password);

    network_result =
      NetworkFactory::performNetworkOperation(source,
                                              timeout,
                                              QByteArray(),
                                              feed_contents,
                                              QNetworkAccessManager::Operation::GetOperation,
                                              headers,
                                              false,
                                              {},
                                              {},
                                              custom_proxy,
                                              http2_status,
                                              ignore_cookies ? NetworkFactory::CookiePolicy::IgnoreCookies
                                                             : NetworkFactory::CookiePolicy::UseSharedCookieJar);

    // account->resetHostSpacing(host);

    if (network_result.m_networkError != QNetworkReply::NetworkError::NoError) {
      throw NetworkException(network_result.m_networkError);
    }
  }
  else if (source_type == StandardFeed::SourceType::LocalFile) {
    feed_contents = IOFactory::readFile(source);
  }
  else {
    qDebugNN << LOGSEC_STANDARD << "Running custom script for guessing" << QUOTE_W_SPACE(source)
             << "to obtain feed data.";

    // Use script to generate feed file.
    feed_contents = generateFeedFileWithScript(source, timeout);
  }

  // Sitemap parser supports gzip-encoded data too.
  // We need to decode it here before encoding
  // stuff kicks in.
  if (SitemapParser::isGzip(feed_contents)) {
#if defined(ENABLE_COMPRESSED_SITEMAP)
    qWarningNN << LOGSEC_STANDARD << "Decompressing gzipped feed data.";

    QByteArray uncompressed_feed_contents;

    if (!QCompressor::gzipDecompress(feed_contents, uncompressed_feed_contents)) {
      throw ApplicationException("gzip decompression failed");
    }

    feed_contents = uncompressed_feed_contents;
#else
    qWarningNN << LOGSEC_STANDARD << "This feed is gzipped.";
#endif
  }

  if (!post_process_script.simplified().isEmpty()) {
    qDebugNN << LOGSEC_STANDARD << "Post-processing obtained feed data with custom script for guessing"
             << QUOTE_W_SPACE_DOT(post_process_script);
    feed_contents = postProcessFeedFileWithScript(post_process_script, feed_contents, timeout);
  }

  StandardFeed* feed = nullptr;
  QList<IconLocation> icon_possible_locations;
  QList<QSharedPointer<FeedParser> > parsers;

  parsers.append(QSharedPointer<FeedParser>(new AtomParser({})));
  parsers.append(QSharedPointer<FeedParser>(new RssParser({})));
  parsers.append(QSharedPointer<FeedParser>(new RdfParser({})));
  parsers.append(QSharedPointer<FeedParser>(new IcalParser({})));
  parsers.append(QSharedPointer<FeedParser>(new GemlogParser({})));
  QSharedPointer<FeedParser> mediawiki_parser(new MediaWikiParser({}));
  mediawiki_parser->setResourceHandler([ = ](const QUrl& url) {
    QByteArray data;
    QList<QPair<QByteArray, QByteArray> > headers = http_headers;
    headers << NetworkFactory::generateBasicAuthHeader(protection, username, password);
    const NetworkResult result =
      NetworkFactory::performNetworkOperation(url.toString(),
                                              timeout,
                                              {},
                                              data,
                                              QNetworkAccessManager::Operation::GetOperation,
                                              headers,
                                              false,
                                              {},
                                              {},
                                              custom_proxy,
                                              http2_status,
                                              ignore_cookies ? NetworkFactory::CookiePolicy::IgnoreCookies
                                                             : NetworkFactory::CookiePolicy::UseSharedCookieJar);
    const QUrl final_url = result.m_url;
    const int default_port = url.scheme() == QSL("https") ? 443 : 80;

    if (result.m_networkError != QNetworkReply::NetworkError::NoError || final_url.scheme() != url.scheme() ||
        final_url.host().compare(url.host(), Qt::CaseInsensitive) != 0 ||
        final_url.port(default_port) != url.port(default_port)) {
      return QByteArray();
    }

    return data;
  });
  parsers.append(mediawiki_parser);
  parsers.append(QSharedPointer<FeedParser>(new JsonParser({})));
  parsers.append(QSharedPointer<FeedParser>(new WordpressJsonParser({})));
  parsers.append(QSharedPointer<FeedParser>(new SitemapParser({})));

  for (const QSharedPointer<FeedParser>& parser : parsers) {
    try {
      GuessedFeedWithIcons res = parser->guessFeed(feed_contents, network_result);

      feed = res.m_feed;
      icon_possible_locations = res.m_icons;
      break;
    }
    catch (const FeedRecognizedButFailedException& format_ex) {
      // Parser reports that it is right parser for this feed
      // but its support is not enabled or available or it is broken.
      // In this case abort.
      throw format_ex;
    }
    catch (const ApplicationException& ex) {
      qWarningNN << LOGSEC_STANDARD << "Feed guessing error:" << QUOTE_W_SPACE_DOT(ex.message());
    }
  }

  if (feed == nullptr) {
    throw ApplicationException(tr("feed format not recognized"));
  }

  if (icon_candidates != nullptr) {
    *icon_candidates = icon_possible_locations;
  }

  if (fetch_icons) {
    const QImage icon_data = FeedParser::fetchFeedIcon(icon_possible_locations,
                                                       source_type,
                                                       source,
                                                       http_headers,
                                                       custom_proxy,
                                                       nullptr,
                                                       timeout,
                                                       http2_status,
                                                       ignore_cookies);

    if (!icon_data.isNull()) {
      feed->setIcon(QPixmap::fromImage(icon_data));
    }
  }

  return {feed, network_result};
}

Qt::ItemFlags StandardFeed::additionalFlags(int column) const {
  if (column == FDS_MODEL_TITLE_INDEX) {
    return Feed::additionalFlags(column) | Qt::ItemFlag::ItemIsDragEnabled | Qt::ItemFlag::ItemIsEditable;
  }
  else {
    return Feed::additionalFlags(column) | Qt::ItemFlag::ItemIsDragEnabled;
  }
}

bool StandardFeed::performDragDropChange(RootItem* target_item) {
  try {
    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::createOverwriteFeed(db, this, account()->accountId(), target_item->id());
    });

    serviceRoot()->requestItemReassignment(this, target_item);
    return true;
  }
  catch (const ApplicationException& ex) {
    qCriticalNN << LOGSEC_DB << "Cannot overwrite feed:" << QUOTE_W_SPACE_DOT(ex.message());

    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot move feed"),
                          tr("Cannot move feed, detailed "
                             "information was logged via "
                             "debug log."),
                          QSystemTrayIcon::MessageIcon::Critical},
                         {},
                         {{tr("Open application log"), qApp, [error = ex.message()]() {
          qApp->displayLogMessage(tr("Cannot move feed: %1").arg(error));
        }
                         }});
    return false;
  }
}

QJsonObject StandardFeed::articleExtractorSettings() {
  QJsonObject obj = Feed::articleExtractorSettings();

  if (!m_httpHeaders.isEmpty()) {
    QJsonObject headers = obj.value(QSL("headers")).toObject();

    for (auto i = m_httpHeaders.cbegin(), end = m_httpHeaders.cend(); i != end; ++i) {
      headers.insert(i.key(), i.value().toString());
    }

    obj.remove(QSL("headers"));
    obj.insert(QSL("headers"), headers);
  }

  return obj;
}

QStringList StandardFeed::proxyExtraDomains() const {
  return m_proxyExtraDomains;
}

void StandardFeed::setProxyExtraDomains(const QStringList& domains) {
  m_proxyExtraDomains.clear();

  for (const QString& domain : domains) {
    const QString normalized_domain = domain.trimmed();

    if (!normalized_domain.isEmpty()) {
      m_proxyExtraDomains << normalized_domain;
    }
  }

  m_proxyExtraDomains.removeDuplicates();
}

void StandardFeed::removeItself() {
  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::deleteFeed(db, this, account()->accountId());
  });
}

QString StandardFeed::getHttpDescription() const {
  switch (m_http2Status) {
    case NetworkFactory::Http2Status::DontSet:
      return tr("uses application setting");

    case NetworkFactory::Http2Status::Enabled:
      return tr("enabled");

    case NetworkFactory::Http2Status::Disabled:
      return tr("disabled");

    default:
      return tr("unknown state");
  }
}

StandardFeed::ArticleDateTimeBehavior StandardFeed::publishedInsteadOfUpdatedTime() const {
  return m_publishedInsteadOfUpdatedTime;
}

void StandardFeed::setPublishedInsteadOfUpdatedTime(ArticleDateTimeBehavior published) {
  m_publishedInsteadOfUpdatedTime = published;
}

StandardFeed::ContentFormat StandardFeed::contentFormat() const {
  return m_contentFormat;
}

void StandardFeed::setContentFormat(ContentFormat format) {
  m_contentFormat = format;
}

StandardFeed::ArticleDownloadTiming StandardFeed::articleDownloadTiming() const {
  return m_articleDownloadTiming;
}

void StandardFeed::setArticleDownloadTiming(ArticleDownloadTiming timing) {
  m_articleDownloadTiming = timing;
}

QString StandardFeed::contentFormatLabel(ContentFormat format, bool inline_label) {
  switch (format) {
    case ContentFormat::ReadableHtml:
      return inline_label ? tr("readable HTML") : tr("Readable HTML");

    case ContentFormat::FullPageHtml:
      return inline_label ? tr("full page HTML") : tr("Full page HTML");

    case ContentFormat::PlainText:
      return inline_label ? tr("plain text") : tr("Plain text");

    case ContentFormat::Original:
    default:
      return inline_label ? tr("original") : tr("Original");
  }
}

std::optional<ArticleFetchFormat> StandardFeed::articleFetchFormat() const {
  switch (contentFormat()) {
    case ContentFormat::ReadableHtml:
      return ArticleFetchFormat::ReadableHtml;

    case ContentFormat::FullPageHtml:
      return ArticleFetchFormat::FullPageHtml;

    case ContentFormat::PlainText:
      return ArticleFetchFormat::PlainText;

    case ContentFormat::Original:
    default:
      return std::nullopt;
  }
}

QNetworkProxy StandardFeed::networkProxy() const {
  return m_proxy;
}

void StandardFeed::setNetworkProxy(const QNetworkProxy& new_proxy) {
  m_proxy = new_proxy;
}

bool StandardFeed::useAccountProxy() const {
  return m_useAccountProxy;
}

void StandardFeed::setUseAccountProxy(bool use) {
  m_useAccountProxy = use;
}

bool StandardFeed::fetchCommentsEnabled() const {
  return m_fetchCommentsEnabled;
}

void StandardFeed::setFetchCommentsEnabled(bool enabled) {
  m_fetchCommentsEnabled = enabled;
}

QVariantHash StandardFeed::httpHeaders() const {
  return m_httpHeaders;
}

void StandardFeed::setHttpHeaders(const QVariantHash& http_headers) {
  m_httpHeaders = http_headers;
}

bool StandardFeed::dontUseRawXmlSaving() const {
  return m_dontUseRawXmlSaving;
}

void StandardFeed::setDontUseRawXmlSaving(bool no_raw_xml_saving) {
  m_dontUseRawXmlSaving = no_raw_xml_saving;
}

QString StandardFeed::dateTimeFormat() const {
  return m_dateTimeFormat;
}

void StandardFeed::setDateTimeFormat(const QString& dt_format) {
  m_dateTimeFormat = dt_format;
}

StandardFeed::HttpValidator StandardFeed::httpValidator() const {
  QMutexLocker lock(&m_validatorMutex);
  return m_validator;
}

void StandardFeed::setHttpValidator(const QString& etag,
                                    const QByteArray& content_hash,
                                    std::optional<quint64> expected_revision) {
  QMutexLocker lock(&m_validatorMutex);

  if (!expected_revision || *expected_revision == m_validator.revision) {
    // A purge or edit must invalidate a pending first fetch even when the old ETag was empty.
    ++m_validator.revision;
    m_validator.value = etag;
    m_validator.contentHash = content_hash;
  }
}

void StandardFeed::setLastEtag(const QString& etag, std::optional<quint64> expected_revision) {
  setHttpValidator(etag, {}, expected_revision);
}

StandardFeed::Type StandardFeed::type() const {
  return m_type;
}

void StandardFeed::setType(StandardFeed::Type type) {
  m_type = type;
}

QString StandardFeed::encoding() const {
  return m_encoding;
}

void StandardFeed::setEncoding(const QString& encoding) {
  m_encoding = encoding;
}

QStringList StandardFeed::prepareExecutionLine(const QString& execution_line) {
  auto args = TextFactory::tokenizeProcessArguments(execution_line);

  return qApp->replaceUserDataFolderPlaceholder(args);
}

QByteArray StandardFeed::runScriptProcess(const QStringList& cmd_args,
                                          const QString& working_directory,
                                          int run_timeout,
                                          bool provide_input,
                                          const QString& input) {
  QProcess process;

  if (provide_input) {
    process.setInputChannelMode(QProcess::InputChannelMode::ManagedInputChannel);
  }

  process.setProcessEnvironment(QProcessEnvironment::systemEnvironment());
  process.setProcessChannelMode(QProcess::ProcessChannelMode::SeparateChannels);
  process.setWorkingDirectory(working_directory);
  process.setProgram(cmd_args.at(0));

  if (cmd_args.size() > 1) {
    process.setArguments(cmd_args.mid(1));
  }

  process.open();

  switch (process.error()) {
    case QProcess::ProcessError::FailedToStart:
      throw ScriptException(ScriptException::Reason::InterpreterNotFound);

    default:
      break;
  }

  if (provide_input) {
    process.write(input.toUtf8());
    process.closeWriteChannel();
  }

  if (process.waitForFinished(run_timeout) && process.exitStatus() == QProcess::ExitStatus::NormalExit &&
      process.exitCode() == EXIT_SUCCESS) {
    auto raw_output = process.readAllStandardOutput();
    auto raw_error = process.readAllStandardError();

    if (!raw_error.simplified().isEmpty()) {
      qWarningNN << LOGSEC_STANDARD
                 << "Received error output from "
        "custom script even if it "
        "reported that it exited "
        "normally:"
                 << QUOTE_W_SPACE_DOT(raw_error);
    }

    return raw_output;
  }
  else {
    auto raw_error = process.readAllStandardError().simplified();

    if (raw_error.isEmpty()) {
      raw_error = process.readAllStandardOutput().simplified();
    }

    switch (process.error()) {
      case QProcess::ProcessError::Timedout:
        throw ScriptException(ScriptException::Reason::InterpreterTimeout);

      default:
        throw ScriptException(ScriptException::Reason::InterpreterError, raw_error);
    }
  }
}

QString StandardFeed::idealHttpAcceptForFeedType(Type type) {
  switch (type) {
    case Type::Rss0X:
    case Type::Rss2X:
      // NOTE: Some RSS sources are very old and do not respond well to specific "Accept" headers. Use generic one.
      return QSL("*/*"); /*QSL("application/rss+xml, application/xml;q=0.9, text/xml;q=0.8")*/

    case Type::Rdf:
      return QSL("application/rdf+xml, application/xml;q=0.9, text/xml;q=0.8, */*;q=0.1");

    case Type::Atom10:
      return QSL("application/atom+xml, application/xml;q=0.9, text/xml;q=0.8, */*;q=0.1");

    case Type::Json:
    case Type::WordpressJson:
      return QSL("application/feed+json, application/json;q=0.9, */*;q=0.1");

    case Type::MediaWiki:
      return QSL("application/json, */*;q=0.5");

    case Type::Sitemap:
      return QSL("application/xml, text/xml;q=0.9, */*;q=0.1");

    case Type::iCalendar:
      return QSL("text/calendar, application/ics;q=0.9, */*;q=0.1");

    default:
      return QSL("*/*");
  }
}

QList<QPair<QByteArray, QByteArray> > StandardFeed::httpHeadersToList(const QVariantHash& headers) {
  QList<QPair<QByteArray, QByteArray> > hdrs_list;

  for (auto i = headers.cbegin(), end = headers.cend(); i != end; i++) {
    hdrs_list.append({i.key().toLocal8Bit(), i.value().toString().toLocal8Bit()});
  }

  return hdrs_list;
}

QByteArray StandardFeed::generateFeedFileWithScript(const QString& execution_line, int run_timeout) {
  auto prepared_query = prepareExecutionLine(execution_line);

  if (prepared_query.isEmpty()) {
    throw ScriptException(ScriptException::Reason::ExecutionLineInvalid);
  }

  return runScriptProcess(prepared_query, qApp->userDataFolder(), run_timeout, false);
}

QByteArray StandardFeed::postProcessFeedFileWithScript(const QString& execution_line,
                                                       const QString& raw_feed_data,
                                                       int run_timeout) {
  auto prepared_query = prepareExecutionLine(execution_line);

  if (prepared_query.isEmpty()) {
    throw ScriptException(ScriptException::Reason::ExecutionLineInvalid);
  }

  return runScriptProcess(prepared_query, qApp->userDataFolder(), run_timeout, true, raw_feed_data);
}
