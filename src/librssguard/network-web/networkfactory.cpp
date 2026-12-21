// For license of this file, see <project-root-folder>/LICENSE.md.

#include "network-web/networkfactory.h"

#include "definitions/globals.h"
#include "miscellaneous/application.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "network-web/downloader.h"

#include <QEventLoop>
#include <QIcon>
#include <QNetworkInterface>
#include <QPixmap>
#include <QRegularExpression>
#include <QTextDocument>
#include <QTimer>

#if QT_VERSION_MAJOR >= 6
#include <QNetworkInformation>
#else
#include <QNetworkConfigurationManager>
#endif

#define SECS_WHEN_RETRYAFTER_MISSING 120

namespace {
  NetworkFactory::CookiePolicy effectiveCookiePolicy(NetworkFactory::CookiePolicy cookie_policy) {
    if (cookie_policy == NetworkFactory::CookiePolicy::IgnoreCookies ||
        qApp->settings()->value(GROUP(Network), SETTING(Network::IgnoreAllCookies)).toBool()) {
      return NetworkFactory::CookiePolicy::IgnoreCookies;
    }

    return NetworkFactory::CookiePolicy::UseSharedCookieJar;
  }

  template <typename Start>
  void waitForDownload(Downloader& downloader, Start start) {
    QEventLoop loop;
    bool completed = false;
    QObject::connect(&downloader, &Downloader::completed, &loop, [&]() {
      completed = true;
      loop.quit();
    });
    start();

    if (!completed) {
      loop.exec();
    }
  }
} // namespace

QDateTime NetworkFactory::extractRetryAfter(const QString& retry_after_value) {
  if (retry_after_value.simplified().isEmpty()) {
    return QDateTime::currentDateTimeUtc().addSecs(SECS_WHEN_RETRYAFTER_MISSING);
  }

  bool is_int = false;
  int seconds = retry_after_value.toInt(&is_int, 10);

  if (is_int) {
    // Some websites (Reddit) somehow return "0" Retry-After header value.
    // In that case make it at least two minutes to wait.
    return QDateTime::currentDateTimeUtc().addSecs(seconds <= 0 ? SECS_WHEN_RETRYAFTER_MISSING : seconds);
  }

  auto value = retry_after_value.simplified();

  if (value.endsWith(QL1S(" GMT"))) {
    // Some Qt versions require a numeric offset when parsing RFC 2822 dates.
    value.chop(3);
    value += QL1S("+0000");
  }

  return QDateTime::fromString(value, Qt::RFC2822Date).toUTC();
}

QStringList NetworkFactory::extractFeedLinksFromHtmlPage(const QUrl& url, const QString& html) {
  QStringList feeds;
  QRegularExpression rx(QSL(FEED_REGEX_MATCHER), QRegularExpression::PatternOption::CaseInsensitiveOption);
  QRegularExpression rx_href(QSL(FEED_HREF_REGEX_MATCHER), QRegularExpression::PatternOption::CaseInsensitiveOption);

  rx_href.optimize();

  QRegularExpressionMatchIterator it_rx = rx.globalMatch(html);

  while (it_rx.hasNext()) {
    QRegularExpressionMatch mat_tx = it_rx.next();
    QString link_tag = mat_tx.captured();
    QString feed_link = rx_href.match(link_tag).captured(1);

    if (feed_link.startsWith(QL1S("//"))) {
      feed_link = QSL(URI_SCHEME_HTTP) + feed_link.mid(2);
    }
    else if (feed_link.startsWith(QL1C('/'))) {
      feed_link = url.toString(QUrl::UrlFormattingOption::RemovePath | QUrl::UrlFormattingOption::RemoveQuery |
                               QUrl::UrlFormattingOption::StripTrailingSlash) +
        feed_link;
    }

    feeds.append(feed_link);
  }

  return feeds;
}

QPair<QByteArray, QByteArray> NetworkFactory::generateBasicAuthHeader(NetworkAuthentication protection,
                                                                      const QString& username,
                                                                      const QString& password) {
  switch (protection) {
    case NetworkFactory::NetworkAuthentication::Basic: {
      if (username.isEmpty()) {
        return {};
      }
      else {
        QString basic_value = username + QSL(":") + password;
        QString header_value = QSL("Basic ") + QString(basic_value.toUtf8().toBase64());

        return QPair<QByteArray, QByteArray>(HTTP_HEADERS_AUTHORIZATION, header_value.toLocal8Bit());
      }
    }

    case NetworkFactory::NetworkAuthentication::Token: {
      QString header_value = QSL("Bearer ") + username;

      return QPair<QByteArray, QByteArray>(HTTP_HEADERS_AUTHORIZATION, header_value.toLocal8Bit());
    }

    case NetworkFactory::NetworkAuthentication::NoAuthentication:
    default:
      return {};
  }
}

QString NetworkFactory::networkErrorText(QNetworkReply::NetworkError error_code) {
  switch (error_code) {
    case QNetworkReply::ProtocolUnknownError:
    case QNetworkReply::ProtocolInvalidOperationError:
    case QNetworkReply::ProtocolFailure:

      //: Network status.
      return tr("protocol error");

    case QNetworkReply::ContentAccessDenied:
      return tr("access to content was denied");

    case QNetworkReply::HostNotFoundError:

      //: Network status.
      return tr("host not found");

    case QNetworkReply::OperationCanceledError:
    case QNetworkReply::TimeoutError:
      return tr("connection timed out or was cancelled");

    case QNetworkReply::RemoteHostClosedError:
    case QNetworkReply::ConnectionRefusedError:

      //: Network status.
      return tr("connection refused");

    case QNetworkReply::ProxyTimeoutError:

      //: Network status.
      return tr("connection timed out");

    case QNetworkReply::SslHandshakeFailedError:

      //: Network status.
      return tr("SSL handshake failed");

    case QNetworkReply::ProxyConnectionClosedError:
    case QNetworkReply::ProxyConnectionRefusedError:

      //: Network status.
      return tr("proxy server connection refused");

    case QNetworkReply::TemporaryNetworkFailureError:

      //: Network status.
      return tr("temporary failure");

    case QNetworkReply::AuthenticationRequiredError:

      //: Network status.
      return tr("authentication failed");

    case QNetworkReply::ProxyAuthenticationRequiredError:

      //: Network status.
      return tr("proxy authentication required");

    case QNetworkReply::ProxyNotFoundError:

      //: Network status.
      return tr("proxy server not found");

    case QNetworkReply::NoError:

      //: Network status.
      return tr("no errors");

    case QNetworkReply::UnknownContentError:

      //: Network status.
      return tr("unknown content");

    case QNetworkReply::ContentNotFoundError:

      //: Network status.
      return tr("content not found");

    default:
      return enumToString(error_code);
  }
}

bool NetworkFactory::isNetworkConnectionActive() {
#if QT_VERSION_MAJOR >= 6

  if (QNetworkInformation::loadDefaultBackend()) {
    switch (QNetworkInformation::instance()->reachability()) {
      case QNetworkInformation::Reachability::Disconnected:
        return false;

      case QNetworkInformation::Reachability::Local:
      case QNetworkInformation::Reachability::Site:
      case QNetworkInformation::Reachability::Online:
        return true;

      case QNetworkInformation::Reachability::Unknown:
        break;
    }
  }

#else
  QNetworkConfigurationManager manager;

  if (manager.isOnline()) {
    return true;
  }

#endif

  const auto interfaces = QNetworkInterface::allInterfaces();

  for (const auto& interface : interfaces) {
    const auto flags = interface.flags();
    const bool is_active = flags.testFlag(QNetworkInterface::InterfaceFlag::IsUp) &&
      flags.testFlag(QNetworkInterface::InterfaceFlag::IsRunning);
    const bool is_loopback = flags.testFlag(QNetworkInterface::InterfaceFlag::IsLoopBack);

    if (is_active && !is_loopback && !interface.addressEntries().isEmpty()) {
      return true;
    }
  }

  return false;
}

QString NetworkFactory::sanitizeUrl(const QString& url) {
  static QRegularExpression reg_non_url(QSL("[^\\w\\-.~:\\/?#\\[\\]@!$&'()*+,;=% \\|]"),
                                        QRegularExpression::PatternOption::UseUnicodePropertiesOption);

  return QString(url).replace(reg_non_url, {});
}

QNetworkReply::NetworkError NetworkFactory::downloadIcon(const QList<IconLocation>& urls,
                                                         int timeout,
                                                         QPixmap& output,
                                                         const QList<QPair<QByteArray,
                                                                           QByteArray> >& additional_headers,
                                                         const QNetworkProxy& custom_proxy,
                                                         Http2Status http2_status) {
  QImage image;
  const auto result = downloadIcon(urls, timeout, image, additional_headers, custom_proxy, http2_status);
  output = QPixmap::fromImage(image);
  return result;
}

QNetworkReply::NetworkError NetworkFactory::downloadIcon(const QList<IconLocation>& urls,
                                                         int timeout,
                                                         QImage& output,
                                                         const QList<QPair<QByteArray,
                                                                           QByteArray> >& additional_headers,
                                                         const QNetworkProxy& custom_proxy,
                                                         Http2Status http2_status,
                                                         CookiePolicy cookie_policy) {
  output = {};
  QNetworkReply::NetworkError network_result = QNetworkReply::NetworkError::UnknownNetworkError;

  for (const auto& url : urls) {
    if (url.m_url.isEmpty()) {
      continue;
    }

    QString working_url = url.m_url;

    if (working_url.endsWith(QL1C('/'))) {
      working_url.chop(1);
    }

    QByteArray icon_data;

    if (url.m_isDirect) {
      // Download directly.
      network_result = performNetworkOperation(working_url,
                                               timeout,
                                               {},
                                               icon_data,
                                               QNetworkAccessManager::Operation::GetOperation,
                                               additional_headers,
                                               false,
                                               {},
                                               {},
                                               custom_proxy,
                                               http2_status,
                                               cookie_policy)
        .m_networkError;

      if (network_result == QNetworkReply::NetworkError::NoError) {
        QImage icon_image;

        icon_image.loadFromData(icon_data);
        output = icon_image;

        if (!output.isNull()) {
          if (output.width() > 64) {
            output = output.scaled(QSize(64, 64),
                                   Qt::AspectRatioMode::KeepAspectRatio,
                                   Qt::TransformationMode::SmoothTransformation);
          }

          return network_result;
        }
      }
    }
    else {
      // Duck Duck Go.
      QUrl url_full = QUrl::fromUserInput(working_url);
      QString host = url_full.host();

      if (host.startsWith(QSL("www."))) {
        host = host.mid(4);
      }

      const QString ddg_icon_service = QSL("https://external-content.duckduckgo.com/ip3/%1.ico").arg(host);

      // Google S2.
      host = url_full.scheme() + QSL("://") + url_full.host();

      const QString gs2_icon_service = QSL("https://t2.gstatic.com/faviconV2?"
                                           "client=SOCIAL&type=FAVICON&fallback_opts=TYPE,SIZE,URL&"
                                           "url=%1")
        .arg(host);

      for (const QString& service : {ddg_icon_service, gs2_icon_service}) {
        network_result = performNetworkOperation(service,
                                                 timeout,
                                                 QByteArray(),
                                                 icon_data,
                                                 QNetworkAccessManager::Operation::GetOperation,
                                                 {},
                                                 false,
                                                 {},
                                                 {},
                                                 custom_proxy,
                                                 http2_status,
                                                 cookie_policy)
          .m_networkError;

        if (network_result == QNetworkReply::NetworkError::NoError) {
          QImage icon_image;

          icon_image.loadFromData(icon_data);
          output = icon_image;

          if (!output.isNull()) {
            if (output.width() > 64) {
              output = output.scaled(QSize(64, 64),
                                     Qt::AspectRatioMode::KeepAspectRatio,
                                     Qt::TransformationMode::SmoothTransformation);
            }

            return network_result;
          }
        }
      }
    }
  }

  return network_result;
}

NetworkResult NetworkFactory::performNetworkOperation(const QString& url,
                                                      int timeout,
                                                      const QByteArray& input_data,
                                                      QByteArray& output,
                                                      QNetworkAccessManager::Operation operation,
                                                      const QList<QPair<QByteArray, QByteArray> >& additional_headers,
                                                      bool protected_contents,
                                                      const QString& username,
                                                      const QString& password,
                                                      const QNetworkProxy& custom_proxy,
                                                      Http2Status http2_status,
                                                      CookiePolicy cookie_policy) {
  return performNetworkOperation(url,
                                 timeout,
                                 input_data,
                                 output,
                                 operation,
                                 additional_headers,
                                 protected_contents,
                                 username,
                                 password,
                                 custom_proxy,
                                 http2_status,
                                 cookie_policy,
                                 {});
}

NetworkResult NetworkFactory::performNetworkOperation(const QString& url,
                                                      int timeout,
                                                      const QByteArray& input_data,
                                                      QByteArray& output,
                                                      QNetworkAccessManager::Operation operation,
                                                      const QList<QPair<QByteArray, QByteArray> >& additional_headers,
                                                      bool protected_contents,
                                                      const QString& username,
                                                      const QString& password,
                                                      const QNetworkProxy& custom_proxy,
                                                      Http2Status http2_status,
                                                      CookiePolicy cookie_policy,
                                                      const HttpRequestOptions& options) {
  Downloader downloader(nullptr, effectiveCookiePolicy(cookie_policy));
  NetworkResult result;

  for (const auto& header : additional_headers) {
    if (!header.first.isEmpty()) {
      downloader.appendRawHeader(header.first, header.second);
    }
  }

  if (custom_proxy.type() != QNetworkProxy::ProxyType::DefaultProxy) {
    downloader.setProxy(custom_proxy);
  }

  downloader.setHttp2Status(http2_status);
  waitForDownload(downloader, [&]() {
    downloader.manipulateData(url, operation, input_data, timeout, protected_contents, username, password, options);
  });

  output = downloader.lastOutputData();

  result.m_networkError = downloader.lastOutputError();
  result.m_contentType = downloader.lastContentType();
  result.m_cookies = downloader.lastCookies();
  result.m_httpCode = downloader.lastHttpStatusCode();
  result.m_headers = downloader.lastHeaders();
  result.m_url = downloader.lastUrl();
  result.m_bodySkipped = downloader.lastBodySkipped();

  qDebugNN << LOGSEC_NETWORK << "URLS\nRequest: " << url << "\nResponse: " << result.m_url.toString();

  return result;
}

NetworkResult NetworkFactory::performNetworkOperation(const QString& url,
                                                      int timeout,
                                                      QHttpMultiPart* input_data,
                                                      QList<HttpResponse>& output,
                                                      QNetworkAccessManager::Operation operation,
                                                      const QList<QPair<QByteArray, QByteArray> >& additional_headers,
                                                      bool protected_contents,
                                                      const QString& username,
                                                      const QString& password,
                                                      const QNetworkProxy& custom_proxy,
                                                      Http2Status http2_status,
                                                      CookiePolicy cookie_policy) {
  Downloader downloader(nullptr, effectiveCookiePolicy(cookie_policy));
  NetworkResult result;

  for (const auto& header : additional_headers) {
    if (!header.first.isEmpty()) {
      downloader.appendRawHeader(header.first, header.second);
    }
  }

  if (custom_proxy.type() != QNetworkProxy::ProxyType::DefaultProxy) {
    downloader.setProxy(custom_proxy);
  }

  downloader.setHttp2Status(http2_status);
  waitForDownload(downloader, [&]() {
    downloader.manipulateData(url, operation, input_data, timeout, protected_contents, username, password);
  });

  output = downloader.lastOutputMultipartData();

  result.m_networkError = downloader.lastOutputError();
  result.m_contentType = downloader.lastContentType();
  result.m_cookies = downloader.lastCookies();
  result.m_httpCode = downloader.lastHttpStatusCode();
  result.m_headers = downloader.lastHeaders();
  result.m_url = downloader.lastUrl();

  qDebugNN << LOGSEC_NETWORK << "URLS\nRequest: " << url << "\nResponse: " << result.m_url.toString();

  return result;
}

NetworkResult::NetworkResult()
  : m_networkError(QNetworkReply::NetworkError::NoError), m_httpCode(0), m_contentType(QString()), m_cookies({}),
  m_headers({}), m_url(QUrl()) {
}

NetworkResult::NetworkResult(QNetworkReply::NetworkError err,
                             int http_code,
                             const QString& ct,
                             const QList<QNetworkCookie>& cook)
  : m_networkError(err), m_httpCode(http_code), m_contentType(ct), m_cookies(cook), m_url(QUrl()) {
}
