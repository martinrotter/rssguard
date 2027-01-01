// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef FEEDSMODELFEED_H
#define FEEDSMODELFEED_H

#include <librssguard/core/message.h>
#include <librssguard/network-web/networkfactory.h>
#include <librssguard/services/abstract/feed.h>

#include <memory>
#include <optional>

#include <QCoreApplication>
#include <QDateTime>
#include <QImage>
#include <QMetaType>
#include <QMutex>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPair>
#include <QStringList>

class StandardServiceRoot;
struct FeedIconRequest;

// Represents BASE class for feeds contained in FeedsModel.
// NOTE: This class should be derived to create PARTICULAR feed types.
class StandardFeed : public Feed {
  Q_OBJECT

  friend class StandardCategory;

  public:
    enum class SourceType {
      Url = 0,
      Script = 1,
      LocalFile = 2
    };

    enum class Type {
      Rss0X = 0,
      Rss2X = 1,
      Rdf = 2, // Sometimes denoted as RSS 1.0.
      Atom10 = 3,
      Json = 4,
      Sitemap = 5,
      iCalendar = 6,
      Gemlog = 7,
      WordpressJson = 8,
      MediaWiki = 9
    };

    enum class ContentFormat {
      Original = 0,
      ReadableHtml = 1,
      FullPageHtml = 2,
      PlainText = 3
    };

    enum class ArticleDownloadTiming {
      DuringRefresh = 0,
      OnOpen = 1
    };

    enum class ArticleDateTimeBehavior {
      Published = 0, // Use original published date of article if available.
      Updated = 1    // Use updated date of article if article is update if available.
    };

    explicit StandardFeed(RootItem* parent_item = nullptr);
    explicit StandardFeed(const StandardFeed& other);

    std::unique_ptr<StandardFeed> cloneConfiguration() const;

    virtual QString additionalTooltip() const;
    virtual bool canBeDeleted() const;
    virtual void deleteItem();
    virtual QVariantHash customDatabaseData() const;
    virtual void setCustomDatabaseData(const QVariantHash& data);
    virtual Qt::ItemFlags additionalFlags(int column) const;
    virtual bool performDragDropChange(RootItem* target_item);
    virtual QJsonObject articleExtractorSettings();

    virtual QStringList proxyExtraDomains() const;
    virtual void setProxyExtraDomains(const QStringList& domains);

    // Other getters/setters.
    Type type() const;
    void setType(Type type);

    SourceType sourceType() const;
    void setSourceType(SourceType source_type);

    QString encoding() const;
    void setEncoding(const QString& encoding);

    QString postProcessScript() const;
    void setPostProcessScript(const QString& post_process_script);

    NetworkFactory::NetworkAuthentication protection() const;
    void setProtection(NetworkFactory::NetworkAuthentication protect);

    QString username() const;
    void setUsername(const QString& username);

    QString password() const;
    void setPassword(const QString& password);

    NetworkFactory::Http2Status http2Status() const;
    void setHttp2Status(NetworkFactory::Http2Status status);

    bool ignoreCookies() const;
    void setIgnoreCookies(bool ignore_cookies);

    // Says what the feed data looked like when its articles were stored the last time.
    // It is used to tell that there is nothing new to process.
    struct HttpValidator {
      // ETag sent by the server, the server itself tells that the data did not change.
      QString value;

      // Hash of the processed feed data, for feed sources which have no (working) ETag.
      QByteArray contentHash;

      // Fingerprint of article filters and application settings which the feed data were processed with.
      // ETag and hash of the feed data mean nothing once these change.
      QByteArray processingSetup;
      quint64 revision = 0;
    };
    HttpValidator httpValidator() const;

    // Saves the validator, but only if the current one still has the same revision,
    // which means that it was neither reset nor replaced in the meantime.
    void setHttpValidator(const HttpValidator& validator);

    // Makes the next fetch process all articles again. This has to be called when stored articles
    // are removed or when the feed itself is changed.
    void resetHttpValidator();

    QString dateTimeFormat() const;
    void setDateTimeFormat(const QString& dt_format);

    bool dontUseRawXmlSaving() const;
    void setDontUseRawXmlSaving(bool no_raw_xml_saving);

    // NOTE: Contains hash table where key is name of HTTP header.
    QVariantHash httpHeaders() const;
    void setHttpHeaders(const QVariantHash& http_headers);

    bool fetchCommentsEnabled() const;
    void setFetchCommentsEnabled(bool enabled);

    bool reportAsBrokenIfEmpty() const;
    void setReportAsBrokenIfEmpty(bool report);

    int updateTimeout() const;
    void setUpdateTimeout(int timeout);

    bool useAccountProxy() const;
    void setUseAccountProxy(bool use);

    QNetworkProxy networkProxy() const;
    void setNetworkProxy(const QNetworkProxy& new_proxy);

    ContentFormat contentFormat() const;
    void setContentFormat(ContentFormat format);
    static QString contentFormatLabel(ContentFormat format, bool inline_label = false);
    std::optional<ArticleFetchFormat> articleFetchFormat() const;

    ArticleDownloadTiming articleDownloadTiming() const;
    void setArticleDownloadTiming(ArticleDownloadTiming timing);

    ArticleDateTimeBehavior publishedInsteadOfUpdatedTime() const;
    void setPublishedInsteadOfUpdatedTime(ArticleDateTimeBehavior published);

    // Tries to guess feed hidden under given URL
    // and uses given credentials.
    // Returns pointer to guessed feed (if at least partially
    // guessed) and retrieved error/status code from network layer
    // or nullptr feed.
    static QPair<StandardFeed*, NetworkResult> guessFeed(SourceType source_type,
                                                         const QString& url,
                                                         const QString& post_process_script,
                                                         StandardServiceRoot* account,
                                                         NetworkFactory::NetworkAuthentication protection,
                                                         bool fetch_icons = true,
                                                         const QString& username = {},
                                                         const QString& password = {},
                                                         const QList<QPair<QByteArray, QByteArray> >& http_headers = {},
                                                         const QNetworkProxy& custom_proxy =
                                                         QNetworkProxy::ProxyType::DefaultProxy,
                                                         NetworkFactory::Http2Status http2_status =
                                                         NetworkFactory::Http2Status::DontSet,
                                                         bool ignore_cookies = false,
                                                         QList<IconLocation>* icon_candidates = nullptr,
                                                         int timeout = -1);

    // Converts particular feed type to string.
    static QString typeToString(Type type);
    static QString sourceTypeToString(SourceType type);

    // Scraping + post-processing.
    static QStringList prepareExecutionLine(const QString& execution_line);
    static QByteArray generateFeedFileWithScript(const QString& execution_line, int run_timeout);
    static QByteArray postProcessFeedFileWithScript(const QString& execution_line,
                                                    const QString& raw_feed_data,
                                                    int run_timeout);
    static QByteArray runScriptProcess(const QStringList& cmd_args,
                                       const QString& working_directory,
                                       int run_timeout,
                                       bool provide_input,
                                       const QString& input = {});

    static QString idealHttpAcceptForFeedType(Type type);

    static QList<QPair<QByteArray, QByteArray> > httpHeadersToList(const QVariantHash& headers);

    struct Metadata {
      QString m_title;
      QString m_description;
      Type m_type;
      QString m_encoding;
      QString m_source;
      QImage m_icon;
    };

    FeedIconRequest metadataRequest() const;
    static Metadata fetchMetadata(const FeedIconRequest& request, StandardServiceRoot& account);
    void applyMetadata(const Metadata& metadata);

  private:
    StandardServiceRoot* serviceRoot() const;
    QVariantHash withSerializedSettings(QVariantHash data) const;
    void removeItself();

    QString getHttpDescription() const;

  private:
    QVariantHash m_customDatabaseData;
    SourceType m_sourceType;
    Type m_type;
    QString m_postProcessScript;
    QString m_encoding;
    QString m_dateTimeFormat;
    NetworkFactory::NetworkAuthentication m_protection = NetworkFactory::NetworkAuthentication::NoAuthentication;
    QString m_username;
    QString m_password;
    mutable QMutex m_validatorMutex;
    HttpValidator m_validator;
    bool m_dontUseRawXmlSaving;
    QVariantHash m_httpHeaders;
    NetworkFactory::Http2Status m_http2Status;
    bool m_ignoreCookies;
    bool m_fetchCommentsEnabled;
    bool m_reportAsBrokenIfEmpty;
    int m_updateTimeout;

    QNetworkProxy m_proxy;

    // NOTE: All other proxy types are covered by QNetworkProxy, escpecially no proxy, system proxy and application
    // proxy.
    bool m_useAccountProxy;

    ContentFormat m_contentFormat = ContentFormat::Original;
    ArticleDownloadTiming m_articleDownloadTiming = ArticleDownloadTiming::DuringRefresh;

    ArticleDateTimeBehavior m_publishedInsteadOfUpdatedTime;
    QStringList m_proxyExtraDomains;
};

Q_DECLARE_METATYPE(StandardFeed::SourceType)
Q_DECLARE_METATYPE(StandardFeed::Type)

#endif // FEEDSMODELFEED_H
