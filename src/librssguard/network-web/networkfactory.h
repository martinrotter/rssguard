// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef NETWORKFACTORY_H
#define NETWORKFACTORY_H

#include "definitions/typedefs.h"
#include "network-web/httpresponse.h"

#include <functional>

#include <QCoreApplication>
#include <QHttpPart>
#include <QImage>
#include <QNetworkCookie>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPair>
#include <QVariant>

struct RSSGUARD_DLLSPEC NetworkResult {
    QNetworkReply::NetworkError m_networkError;
    int m_httpCode;
    QString m_contentType;
    QList<QNetworkCookie> m_cookies;
    QMap<QString, QString> m_headers;
    QUrl m_url;
    bool m_bodySkipped = false;

    explicit NetworkResult();
    explicit NetworkResult(QNetworkReply::NetworkError err,
                           int http_code,
                           const QString& ct,
                           const QList<QNetworkCookie>& cook);
};

class RSSGUARD_DLLSPEC NetworkFactory {
    Q_DECLARE_TR_FUNCTIONS(NetworkFactory)

  private:
    explicit NetworkFactory() = default;

  public:
    enum class NetworkAuthentication {
      NoAuthentication = 0,
      Basic = 1,
      Token = 2
    };

    enum class Http2Status {
      DontSet = 0, // Use application-wide setting.
      Enabled = 1,
      Disabled = 2
    };

    enum class CookiePolicy {
      UseSharedCookieJar = 0,
      IgnoreCookies = 1
    };

    enum class RedirectPolicy {
      Follow,
      ReturnResponse // Return the original redirect response without following its Location.
    };

    // Options for requests with a byte-array body. The method is used with CustomOperation.
    struct HttpRequestOptions {
        QByteArray m_customMethod;
        RedirectPolicy m_redirectPolicy = RedirectPolicy::Follow;

        // For successful HTTP GET replies. May be called again when metadata changes.
        // Return true to keep the response metadata and finish without reading the body.
        std::function<bool(const QNetworkReply&)> m_skipResponseBody;
    };

    static QDateTime extractRetryAfter(const QString& retry_after_value);

    static QStringList extractFeedLinksFromHtmlPage(const QUrl& url, const QString& html);
    static QPair<QByteArray, QByteArray> generateBasicAuthHeader(NetworkAuthentication protection,
                                                                 const QString& username,
                                                                 const QString& password);

    // Returns human readable text for given network error.
    static QString networkErrorText(QNetworkReply::NetworkError error_code);

    static bool isNetworkConnectionActive();

    static QString sanitizeUrl(const QString& url);

    // Performs SYNCHRONOUS favicon download for the site,
    // given URL belongs to.
    static QNetworkReply::NetworkError downloadIcon(const QList<IconLocation>& urls,
                                                    int timeout,
                                                    QPixmap& output,
                                                    const QList<QPair<QByteArray, QByteArray>>& additional_headers,
                                                    const QNetworkProxy& custom_proxy =
                                                      QNetworkProxy::ProxyType::DefaultProxy,
                                                    Http2Status http2_status = Http2Status::DontSet);
    // Image-only variant for background workers.
    static QNetworkReply::NetworkError downloadIcon(const QList<IconLocation>& urls,
                                                    int timeout,
                                                    QImage& output,
                                                    const QList<QPair<QByteArray, QByteArray>>& additional_headers,
                                                    const QNetworkProxy& custom_proxy,
                                                    Http2Status http2_status = Http2Status::DontSet,
                                                    CookiePolicy cookie_policy = CookiePolicy::UseSharedCookieJar);
    static NetworkResult performNetworkOperation(const QString& url,
                                                 int timeout,
                                                 const QByteArray& input_data,
                                                 QByteArray& output,
                                                 QNetworkAccessManager::Operation operation,
                                                 const QList<QPair<QByteArray, QByteArray>>& additional_headers =
                                                   QList<QPair<QByteArray, QByteArray>>(),
                                                 bool protected_contents = false,
                                                 const QString& username = QString(),
                                                 const QString& password = QString(),
                                                 const QNetworkProxy& custom_proxy =
                                                   QNetworkProxy::ProxyType::DefaultProxy,
                                                 Http2Status http2_status = Http2Status::DontSet,
                                                 CookiePolicy cookie_policy = CookiePolicy::UseSharedCookieJar);
    static NetworkResult performNetworkOperation(const QString& url,
                                                 int timeout,
                                                 const QByteArray& input_data,
                                                 QByteArray& output,
                                                 QNetworkAccessManager::Operation operation,
                                                 const QList<QPair<QByteArray, QByteArray>>& additional_headers,
                                                 bool protected_contents,
                                                 const QString& username,
                                                 const QString& password,
                                                 const QNetworkProxy& custom_proxy,
                                                 Http2Status http2_status,
                                                 CookiePolicy cookie_policy,
                                                 const HttpRequestOptions& options);
    static NetworkResult performNetworkOperation(const QString& url,
                                                 int timeout,
                                                 QHttpMultiPart* input_data,
                                                 QList<HttpResponse>& output,
                                                 QNetworkAccessManager::Operation operation,
                                                 const QList<QPair<QByteArray, QByteArray>>& additional_headers =
                                                   QList<QPair<QByteArray, QByteArray>>(),
                                                 bool protected_contents = false,
                                                 const QString& username = QString(),
                                                 const QString& password = QString(),
                                                 const QNetworkProxy& custom_proxy =
                                                   QNetworkProxy::ProxyType::DefaultProxy,
                                                 Http2Status http2_status = Http2Status::DontSet,
                                                 CookiePolicy cookie_policy = CookiePolicy::UseSharedCookieJar);
};

Q_DECLARE_METATYPE(NetworkResult)
Q_DECLARE_METATYPE(NetworkFactory::NetworkAuthentication)

#endif // NETWORKFACTORY_H
