// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef DOWNLOADER_H
#define DOWNLOADER_H

#include "definitions/definitions.h"
#include "network-web/gemini/geminiclient.h"
#include "network-web/gemini/geminiparser.h"
#include "network-web/httpresponse.h"
#include "network-web/networkfactory.h"

#include <QHttpMultiPart>
#include <QIODevice>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QSslError>

class SilentNetworkAccessManager;
class QTimer;

class RSSGUARD_DLLSPEC Downloader : public QObject {
    Q_OBJECT

  public:
    explicit Downloader(QObject* parent = nullptr,
                        NetworkFactory::CookiePolicy cookie_policy = NetworkFactory::CookiePolicy::UseSharedCookieJar);
    virtual ~Downloader();

    // Access to last received full output data/error/content-type.
    const QByteArray& lastOutputData() const;
    QNetworkReply::NetworkError lastOutputError() const;
    const QList<HttpResponse>& lastOutputMultipartData() const;
    const QString& lastContentType() const;
    const QList<QNetworkCookie>& lastCookies() const;
    int lastHttpStatusCode() const;
    const QMap<QString, QString>& lastHeaders() const;
    QUrl lastUrl() const;
    bool lastBodySkipped() const;

    void setHttp2Status(NetworkFactory::Http2Status status);

    void reloadSettings();

    QNetworkProxy proxy() const;
    void setProxy(const QNetworkProxy& proxy);

    void manipulateData(const QString& url,
                        QNetworkAccessManager::Operation operation,
                        const QByteArray& data,
                        int timeout,
                        bool protected_contents,
                        const QString& username,
                        const QString& password,
                        const NetworkFactory::HttpRequestOptions& options);

  public slots:
    void cancel();

    void appendRawHeaders(const QList<QPair<QByteArray, QByteArray>>& headers);
    void appendRawHeader(const QByteArray& name, const QByteArray& value);

    // Performs asynchronous download of given file. Redirections are handled.
    void downloadFile(const QString& url,
                      int timeout = DOWNLOAD_TIMEOUT,
                      bool protected_contents = false,
                      const QString& username = QString(),
                      const QString& password = QString());

    // Writes downloaded data to given device as they arrive. The device must be
    // open, writable, and alive until completed() is emitted. lastOutputData()
    // is empty when this overload is used.
    void downloadFile(const QString& url,
                      QIODevice* output_device,
                      int timeout = DOWNLOAD_TIMEOUT,
                      bool protected_contents = false,
                      const QString& username = QString(),
                      const QString& password = QString());

    void uploadFile(const QString& url,
                    const QByteArray& data,
                    int timeout = DOWNLOAD_TIMEOUT,
                    bool protected_contents = false,
                    const QString& username = QString(),
                    const QString& password = QString());

    void manipulateData(const QString& url,
                        QNetworkAccessManager::Operation operation,
                        QHttpMultiPart* multipart_data,
                        int timeout = DOWNLOAD_TIMEOUT,
                        bool protected_contents = false,
                        const QString& username = QString(),
                        const QString& password = QString());

    void manipulateData(const QString& url,
                        QNetworkAccessManager::Operation operation,
                        const QByteArray& data = QByteArray(),
                        int timeout = DOWNLOAD_TIMEOUT,
                        bool protected_contents = false,
                        const QString& username = QString(),
                        const QString& password = QString());

  signals:
    void progress(qint64 bytes_received, qint64 bytes_total);
    void completed(const QUrl& url, QNetworkReply::NetworkError status, int http_code, QByteArray contents = {});

  private slots:
    void cancelGemini();

    void geminiRedirect(const QUrl& uri, bool is_permanent);
    void geminiFinished(const QByteArray& data, const QString& mime);
    void geminiError(GeminiClient::NetworkError error, const QString& reason);

    // Called when progress of downloaded file changes.
    void progressInternal(qint64 bytes_received, qint64 bytes_total);
    void readyReadInternal();

  private:
    void setCustomPropsToReply(QNetworkReply* reply);
    void watchReply(QNetworkReply* reply);
    void finishReply(QNetworkReply* reply, bool skip_body = false);
    bool shouldSkipResponseBody(const QNetworkReply& reply) const;
    void startRequest(const QNetworkRequest& request, QNetworkAccessManager::Operation operation);
    void completeWithError(const QUrl& url, QNetworkReply::NetworkError error, int http_code = 0);
    QList<HttpResponse> decodeMultipartAnswer(QNetworkReply* reply);
    void manipulateData(const QString& url,
                        QNetworkAccessManager::Operation operation,
                        const QByteArray& data,
                        QHttpMultiPart* multipart_data,
                        int timeout = DOWNLOAD_TIMEOUT,
                        bool protected_contents = false,
                        const QString& username = QString(),
                        const QString& password = QString(),
                        const NetworkFactory::HttpRequestOptions& options = {});
    void resetOutputDevice();
    void writeReplyDataToOutputDevice(QNetworkReply* reply);
    void runGeminiRequest(const QUrl& url, int timeout);

  private:
    GeminiClient* m_geminiClient;
    GeminiParser m_geminiParser;
    QNetworkReply* m_activeReply;
    QScopedPointer<SilentNetworkAccessManager> m_downloadManager;
    QTimer* m_geminiTimer;
    int m_geminiTimeout;
    QHash<QByteArray, QByteArray> m_customHeaders;
    QByteArray m_inputData;
    QHttpMultiPart* m_inputMultipartData;
    bool m_targetProtected;
    QString m_targetUsername;
    QString m_targetPassword;
    bool m_ignoreCookies;
    QPointer<QIODevice> m_outputDevice;
    bool m_outputDeviceWriteFailed;
    std::function<bool(const QNetworkReply&)> m_skipResponseBody;

    // Response data.
    QByteArray m_lastOutputData;
    QList<HttpResponse> m_lastOutputMultipartData;
    QNetworkReply::NetworkError m_lastOutputError;
    int m_lastHttpStatusCode;
    QString m_lastContentType;
    QUrl m_lastUrl;
    QList<QNetworkCookie> m_lastCookies;
    QMap<QString, QString> m_lastHeaders;
    bool m_lastBodySkipped = false;
};

#endif // DOWNLOADER_H
