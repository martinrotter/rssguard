// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef FEEDPARSER_H
#define FEEDPARSER_H

#include "src/standardfeed.h"

#include <functional>
#include <librssguard/core/message.h>
#include <librssguard/definitions/typedefs.h>
#include <librssguard/miscellaneous/domdocument.h>

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QUrl>

struct FeedComment {
  QString m_title;
  QString m_contents;
};

struct GuessedFeedWithIcons {
  StandardFeed* m_feed = nullptr;
  QList<IconLocation> m_icons;
};

struct DocumentWithUrl {
  QByteArray m_documentData;
  QUrl m_documentUrl;
};

// All values are resolved on the GUI thread before starting an icon fetch.
struct FeedIconRequest {
  StandardFeed::SourceType m_sourceType = StandardFeed::SourceType::Url;
  QString m_source;
  QString m_postProcessScript;
  NetworkFactory::NetworkAuthentication m_protection = NetworkFactory::NetworkAuthentication::NoAuthentication;
  QString m_username;
  QString m_password;
  QList<QPair<QByteArray, QByteArray> > m_headers;
  QNetworkProxy m_proxy;
  NetworkFactory::Http2Status m_http2Status = NetworkFactory::Http2Status::DontSet;
  bool m_ignoreCookies = false;
  int m_timeout = -1;
};

#if defined(rssguard_standard_EXPORTS)
#define FEED_PARSER_DLLSPEC Q_DECL_EXPORT
#else
#define FEED_PARSER_DLLSPEC Q_DECL_IMPORT
#endif

// Base class for standard feed parsers.
class FEED_PARSER_DLLSPEC FeedParser {
  public:
    enum class DataType {
      Xml,
      Json,
      Other
    };

    FeedParser();
    explicit FeedParser(QString data, DataType data_type = DataType::Xml);
    virtual ~FeedParser();

    // Returns discovered feeds with their icon candidates from the provided base URL.
    // Documents start with the base response (after redirects), followed by any crawled documents.
    virtual QList<GuessedFeedWithIcons> discoverFeeds(ServiceRoot* root,
                                                      const QUrl& url,
                                                      bool deep_discovery,
                                                      const QList<DocumentWithUrl>& documents = {}) const;

    // Guesses feed.
    virtual GuessedFeedWithIcons guessFeed(const QByteArray& content,
                                           const NetworkResult& network_res = NetworkResult()) const;

    static QString discoverySourceKey(const QString& source,
                                      StandardFeed::SourceType source_type = StandardFeed::SourceType::Url);

    static QImage fetchFeedIcon(const QList<IconLocation>& candidates,
                                StandardFeed::SourceType source_type,
                                const QString& source,
                                const QList<QPair<QByteArray, QByteArray> >& headers,
                                const QNetworkProxy& proxy,
                                QHash<QByteArray, QImage>* cache,
                                int timeout = -1,
                                NetworkFactory::Http2Status http2_status = NetworkFactory::Http2Status::DontSet,
                                bool ignore_cookies = false);

    static QImage fetchFeedIconForSource(const FeedIconRequest& request, StandardServiceRoot* account);

    // Returns list of all messages from the feed.
    virtual QList<Message> messages();

    // Non-owning context; discovery parsers may have no feed.
    void setFeed(Feed* feed) {
      m_feed = feed;
    }
    Feed* feed() const {
      return m_feed.data();
    }

    // Called only after the returned articles have been processed and stored successfully.
    virtual void commitCustomDatabaseData();

    const QString& dateTimeFormat() const;
    void setDateTimeFormat(const QString& dt_format);

    bool dontUseRawXmlSaving() const;
    void setDontUseRawXmlSaving(bool no_raw_xml_saving);

    // Raw contents of articles (Message::m_rawContents) are only read by article filters,
    // producing them can be skipped when no filter will see the articles.
    bool rawContentsNeeded() const;
    void setRawContentsNeeded(bool needed);

    const std::function<QByteArray(const QUrl&)>& resourceHandler() const;
    void setResourceHandler(std::function<QByteArray(const QUrl&)> res_handler);

    bool fetchComments() const;
    void setFetchComments(bool cmnts);

    StandardFeed::ArticleDateTimeBehavior articleDateMode() const;
    void setArticleDateMode(StandardFeed::ArticleDateTimeBehavior mode);

  protected:
    virtual QString feedAuthor() const;

    // XML.
    virtual QDomNodeList xmlMessageElements();
    virtual QString xmlMessageTitle(const QDomElement& msg_element) const;
    virtual QString xmlMessageUrl(const QDomElement& msg_element) const;
    virtual QString xmlMessageDescription(const QDomElement& msg_element) const;
    virtual QString xmlMessageAuthor(const QDomElement& msg_element) const;
    virtual QDateTime xmlMessageDateCreated(const QDomElement& msg_element);
    virtual QString xmlMessageId(const QDomElement& msg_element) const;
    virtual QList<QSharedPointer<MessageEnclosure> > xmlMessageEnclosures(const QDomElement& msg_element) const;
    virtual QList<QSharedPointer<MessageCategory> > xmlMessageCategories(const QDomElement& msg_element) const;
    virtual QString xmlMessageRawContents(const QDomElement& msg_element) const;

    // JSON.
    virtual QJsonArray jsonMessageElements();
    virtual QString jsonMessageTitle(const QJsonObject& msg_element) const;
    virtual QString jsonMessageUrl(const QJsonObject& msg_element) const;
    virtual QString jsonMessageDescription(const QJsonObject& msg_element) const;
    virtual QString jsonMessageAuthor(const QJsonObject& msg_element) const;
    virtual QDateTime jsonMessageDateCreated(const QJsonObject& msg_element);
    virtual QString jsonMessageId(const QJsonObject& msg_element) const;
    virtual QList<QSharedPointer<MessageEnclosure> > jsonMessageEnclosures(const QJsonObject& msg_element) const;
    virtual QList<MessageCategory*> jsonMessageCategories(const QJsonObject& msg_element) const;
    virtual QString jsonMessageRawContents(const QJsonObject& msg_element) const;

    // Objects.
    virtual QVariantList objMessageElements();
    virtual QString objMessageTitle(const QVariant& msg_element) const;
    virtual QString objMessageUrl(const QVariant& msg_element) const;
    virtual QString objMessageDescription(const QVariant& msg_element);
    virtual QString objMessageAuthor(const QVariant& msg_element) const;
    virtual QDateTime objMessageDateCreated(const QVariant& msg_element);
    virtual QString objMessageId(const QVariant& msg_element) const;
    virtual QList<QSharedPointer<MessageEnclosure> > objMessageEnclosures(const QVariant& msg_element) const;
    virtual QList<MessageCategory*> objMessageCategories(const QVariant& msg_element) const;
    virtual QString objMessageRawContents(const QVariant& msg_element) const;

  protected:
    static QString discoveryUrlWithSuffix(const QUrl& url, const QString& suffix);
    static bool recordDiscoveryRequest(QSet<QString>& attempted_urls, const QString& url);
    static NetworkResult networkResultForDocument(const DocumentWithUrl& document, const QUrl& fallback_url);

    void logUnsuccessfulRequest(const NetworkResult& reply) const;
    QList<QSharedPointer<MessageEnclosure> > xmlMrssGetEnclosures(const QDomElement& msg_element) const;
    QString xmlMrssTextFromPath(const QDomElement& msg_element, const QString& xml_path) const;
    QString xmlRawChild(const QDomElement& container) const;
    QStringList xmlTextsFromPath(const QDomElement& element,
                                 const QString& namespace_uri,
                                 const QString& xml_path,
                                 bool only_first) const;

    QString formatComments(const QList<FeedComment>& comments) const;
    QDateTime decideArticleDate(const QString& published, const QString& updated);

  protected:
    QPointer<Feed> m_feed;
    std::function<QByteArray(const QUrl&)> m_resourceHandler;
    DataType m_dataType = DataType::Xml;
    QString m_data;
    QString m_dateTimeFormat;
    DomDocument m_xml;
    QJsonDocument m_json;
    QString m_mrssNamespace;
    bool m_dontUseRawXmlSaving = false;
    bool m_rawContentsNeeded = true;
    bool m_fetchComments = false;
    StandardFeed::ArticleDateTimeBehavior m_articleDateMode = StandardFeed::ArticleDateTimeBehavior::Published;
};

#endif // FEEDPARSER_H
