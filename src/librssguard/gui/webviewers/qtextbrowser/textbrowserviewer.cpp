// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/webviewers/qtextbrowser/textbrowserviewer.h"

#include "3rd-party/gumbo/src/gumbo.h"
#include "definitions/definitions.h"
#include "gui/webbrowser.h"
#include "gui/webviewers/qtextbrowser/textbrowserimagehandler.h"
#include "miscellaneous/application.h"
#include "miscellaneous/iofactory.h"
#include "network-web/gemini/geminiclient.h"
#include "network-web/gemini/geminiparser.h"
#include "network-web/webfactory.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <QContextMenuEvent>
#include <QCryptographicHash>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMenu>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QTextBlock>
#include <QTextImageFormat>
#include <QTimer>
#include <QUuid>

namespace {
  QString navigationMimeType(const QString& content_type, const QUrl& final_url, const QUrl& original_url) {
    const QString type = content_type.section(QL1C(';'), 0, 0).trimmed().toLower();
    const auto scheme = final_url.scheme();
    if ((scheme != QL1S("http") && scheme != QL1S("https")) ||
        (!type.isEmpty() && type != QL1S("application/octet-stream"))) {
      return type;
    }

    const QMimeDatabase database;
    for (const auto& candidate : {final_url, original_url}) {
      const auto inferred = database.mimeTypeForFile(candidate.fileName(), QMimeDatabase::MatchExtension);
      if (!inferred.isDefault()) {
        return inferred.name();
      }
    }

    return type;
  }

  bool shouldOfferDownload(const QNetworkReply& reply, const QUrl& original_url) {
    const QString disposition = QString::fromLatin1(reply.rawHeader("Content-Disposition"));
    if (disposition.section(QL1C(';'), 0, 0).trimmed().compare(QL1S("attachment"), Qt::CaseInsensitive) == 0) {
      return true;
    }

    const QString type = navigationMimeType(reply.header(QNetworkRequest::ContentTypeHeader).toString(),
                                            reply.url(),
                                            original_url);
    return !type.isEmpty() && !type.startsWith(QL1S("text/")) && !type.startsWith(QL1S("image/")) &&
           type != QL1S("application/json") && !type.endsWith(QL1S("+json")) &&
           type != QL1S("application/xml") && !type.endsWith(QL1S("+xml")) &&
           type != QL1S("application/markdown") && type != QL1S("application/x-markdown") &&
           type != QL1S("application/javascript") && type != QL1S("application/x-javascript") &&
           !QMimeDatabase().mimeTypeForName(type).inherits(QSL("text/plain"));
  }

  struct ImageImportMetadata {
      QString m_originalAlt;
      int m_maximumHeight;
      qreal m_fitWidthPercentage;
      bool m_hasOriginalAlt;
  };

  struct ImageHtmlEdit {
      qsizetype m_offset;
      qsizetype m_length;
      QByteArray m_html;
  };

  void collectImageImportMetadata(GumboNode* node,
                                  const QByteArray& html,
                                  const QString& token_prefix,
                                  QHash<QString, ImageImportMetadata>& metadata,
                                  QList<ImageHtmlEdit>& edits) {
    if (!node || node->type != GUMBO_NODE_ELEMENT) {
      return;
    }

    GumboElement& element = node->v.element;

    if (element.tag == GUMBO_TAG_IMG) {
      const GumboAttribute* cap = gumbo_get_attribute(&element.attributes, WebViewer::ImageMaximumHeightAttribute);
      const GumboAttribute* fit = gumbo_get_attribute(&element.attributes, WebViewer::ImageFitWidthAttribute);
      bool valid_height = false;
      const int maximum_height = cap ? QString::fromUtf8(cap->value).toInt(&valid_height) : 0;
      bool valid_fit = false;
      const qreal fit_percentage = fit ? QString::fromUtf8(fit->value).toDouble(&valid_fit) : 0.0;

      valid_height = valid_height && maximum_height > 0;
      valid_fit = valid_fit && std::isfinite(fit_percentage) && fit_percentage > 0.0 && fit_percentage <= 100.0;

      if ((valid_height || valid_fit) && element.original_tag.data && element.original_tag.length > 0) {
        const QString token = token_prefix + QString::number(metadata.size());
        const GumboAttribute* alt = gumbo_get_attribute(&element.attributes, "alt");
        QString image_html = QSL("<img");

        for (unsigned int i = 0; i < element.attributes.length; ++i) {
          const auto* attribute = static_cast<GumboAttribute*>(element.attributes.data[i]);
          const QString name = QString::fromUtf8(attribute->name);

          if (name == QSL("alt") || name == QLatin1String(WebViewer::ImageMaximumHeightAttribute) ||
              name == QLatin1String(WebViewer::ImageFitWidthAttribute)) {
            continue;
          }

          image_html += QSL(" %1=\"%2\"").arg(name, QString::fromUtf8(attribute->value).toHtmlEscaped());
        }

        image_html += QSL(" alt=\"%1\">").arg(token);

        // Replace just the original image tag, retaining all other source HTML.
        const qsizetype offset = element.original_tag.data - html.constData();
        const auto length = element.original_tag.length;

        if (offset >= 0 && offset <= html.size() && length <= size_t(html.size() - offset)) {
          metadata.insert(token,
                          {alt ? QString::fromUtf8(alt->value) : QString(),
                           valid_height ? maximum_height : 0,
                           valid_fit ? fit_percentage : 0.0,
                           alt != nullptr});
          edits.append({offset, qsizetype(length), image_html.toUtf8()});
        }
      }
    }

    for (unsigned int i = 0; i < element.children.length; ++i) {
      collectImageImportMetadata(static_cast<GumboNode*>(element.children.data[i]),
                                 html,
                                 token_prefix,
                                 metadata,
                                 edits);
    }
  }

  QString htmlWithImageImportTokens(const QString& html, QHash<QString, ImageImportMetadata>& metadata) {
    if (!html.contains(QLatin1String(WebViewer::ImageMaximumHeightAttribute), Qt::CaseInsensitive) &&
        !html.contains(QLatin1String(WebViewer::ImageFitWidthAttribute), Qt::CaseInsensitive)) {
      return html;
    }

    const QByteArray utf8 = html.toUtf8();
    GumboOutput* output = gumbo_parse(utf8.constData());
    QList<ImageHtmlEdit> edits;
    const QString token_prefix = QSL("rssguard-image-cap-%1-").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));

    collectImageImportMetadata(output->root, utf8, token_prefix, metadata, edits);
    gumbo_destroy_output(&kGumboDefaultOptions, output);

    if (edits.isEmpty()) {
      return html;
    }

    std::sort(edits.begin(), edits.end(), [](const ImageHtmlEdit& left, const ImageHtmlEdit& right) {
      return left.m_offset < right.m_offset;
    });

    QByteArray result;
    result.reserve(utf8.size());
    qsizetype offset = 0;

    for (const ImageHtmlEdit& edit : std::as_const(edits)) {
      if (edit.m_offset < offset) {
        // Conflicting source ranges cannot be replaced independently.
        metadata.clear();
        return html;
      }

      result.append(utf8.constData() + offset, edit.m_offset - offset);
      result.append(edit.m_html);
      offset = edit.m_offset + edit.m_length;
    }

    result.append(utf8.constData() + offset, utf8.size() - offset);
    return QString::fromUtf8(result);
  }

  void restoreImageImportMetadata(QTextDocument* document, const QHash<QString, ImageImportMetadata>& metadata) {
    if (metadata.isEmpty()) {
      return;
    }

    struct ImageFormatEdit {
        int m_position;
        int m_length;
        QTextImageFormat m_format;
    };

    QList<ImageFormatEdit> edits;

    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();

        if (!fragment.charFormat().isImageFormat()) {
          continue;
        }

        QTextImageFormat format = fragment.charFormat().toImageFormat();
        const auto image_metadata = metadata.constFind(format.property(QTextFormat::ImageAltText).toString());

        if (image_metadata == metadata.cend()) {
          continue;
        }

        if (image_metadata->m_hasOriginalAlt) {
          format.setProperty(QTextFormat::ImageAltText, image_metadata->m_originalAlt);
        }
        else {
          format.clearProperty(QTextFormat::ImageAltText);
        }

        if (image_metadata->m_maximumHeight > 0) {
          format.setProperty(TextBrowserImageHandler::MaximumHeightProperty, image_metadata->m_maximumHeight);
        }

        if (image_metadata->m_fitWidthPercentage > 0.0) {
          format.setProperty(TextBrowserImageHandler::FitWidthPercentageProperty, image_metadata->m_fitWidthPercentage);
        }
        edits.append({fragment.position(), fragment.length(), format});
      }
    }

    // Restored adjacent images can share a format and merge their fragments.
    // Finish traversing the original fragments before changing any formats.
    QTextCursor cursor(document);
    cursor.beginEditBlock();

    for (const ImageFormatEdit& edit : std::as_const(edits)) {
      cursor.setPosition(edit.m_position);
      cursor.setPosition(edit.m_position + edit.m_length, QTextCursor::KeepAnchor);
      cursor.setCharFormat(edit.m_format);
    }

    cursor.endEditBlock();
    document->markContentsDirty(0, document->characterCount());
  }
} // namespace

QString TextBrowserImageCache::cacheRootFolder() {
  return qApp->web()->webCacheFolder() + QDir::separator() + QSL("images");
}

QString TextBrowserImageCache::cacheFilePath(const QUrl& image_url) {
  const QString host = image_url.host().isEmpty() ? QSL("_unknown") : image_url.host();
  const QByteArray hash =
    QCryptographicHash::hash(image_url.toString(QUrl::ComponentFormattingOption::FullyEncoded).toUtf8(),
                             QCryptographicHash::Algorithm::Md5)
      .toHex();

  return cacheRootFolder() + QDir::separator() + QString(QUrl::toPercentEncoding(host)) + QDir::separator() +
         QString::fromLatin1(hash);
}

bool TextBrowserImageCache::loadImage(const QUrl& image_url, QImage& image) {
  return image.load(cacheFilePath(image_url));
}

bool TextBrowserImageCache::saveImage(const QUrl& image_url, const QByteArray& image_data) {
  const QString file_path = cacheFilePath(image_url);
  const QFileInfo file_info(file_path);

  if (!QDir().mkpath(file_info.absolutePath())) {
    return false;
  }

  QFile file(file_path);

  if (!file.open(QFile::OpenModeFlag::WriteOnly)) {
    return false;
  }

  return file.write(image_data) == image_data.size();
}

void TextBrowserImageCache::cleanup() {
  IOFactory::removeFolder(cacheRootFolder());
  IOFactory::ensureCacheDirectoryTag(cacheRootFolder());
}

TextBrowserImageDownloader::TextBrowserImageDownloader(QList<QUrl> image_urls,
                                                       QNetworkProxy custom_proxy,
                                                       QObject* parent)
  : QObject(parent), m_imageUrls(std::move(image_urls)), m_customProxy(std::move(custom_proxy)) {}

void TextBrowserImageDownloader::cancel() {
  m_cancelled = true;
}

void TextBrowserImageDownloader::downloadImages() {
  for (int i = 0; i < m_imageUrls.size(); ++i) {
    if (m_cancelled) {
      emit downloadFinished(false);
      return;
    }

    const QUrl image_url = m_imageUrls.at(i);
    QImage image;

    if (!TextBrowserImageCache::loadImage(image_url, image)) {
      QByteArray image_data;
      NetworkResult network_result =
        NetworkFactory::performNetworkOperation(image_url.toString(),
                                                10000,
                                                {},
                                                image_data,
                                                QNetworkAccessManager::Operation::GetOperation,
                                                {},
                                                false,
                                                {},
                                                {},
                                                m_customProxy);

      if (network_result.m_networkError == QNetworkReply::NetworkError::NoError) {
        image.loadFromData(image_data);

        if (!image.isNull()) {
          TextBrowserImageCache::saveImage(image_url, image_data);
        }
      }
    }

    if (!image.isNull()) {
      emit imageDownloaded(image_url, image);
    }

    emit downloadProgress(((i + 1) * 100) / m_imageUrls.size());
  }

  emit downloadFinished(true);
}

TextBrowserViewer::TextBrowserViewer(QWidget* parent)
  : QTextBrowser(parent), m_document(new TextBrowserDocument(this)) {
  setAutoFillBackground(false);
  setFrameShape(QFrame::Shape::NoFrame);
  setFrameShadow(QFrame::Shadow::Plain);
  setTabChangesFocus(true);
  setOpenLinks(false);
  setOpenExternalLinks(false);
  setWordWrapMode(QTextOption::WrapMode::WordWrap);

  viewport()->setAutoFillBackground(false);
  setDocument(m_document.data());
  setReadOnly(true);

  installImageHandler();
  connect(m_document.data(), &QTextDocument::documentLayoutChanged, this, &TextBrowserViewer::installImageHandler);

  connect(this, &TextBrowserViewer::anchorClicked, this, [this](const QUrl& url) {
    emit linkMouseClicked(url);
  });
  connect(this, QOverload<const QUrl&>::of(&QTextBrowser::highlighted), this, &TextBrowserViewer::linkMouseHighlighted);
}

TextBrowserViewer::~TextBrowserViewer() {
  abortImageDownloading();

  const auto download_threads = findChildren<QThread*>(QString(), Qt::FindChildOption::FindDirectChildrenOnly);

  for (QThread* thread : download_threads) {
    thread->quit();
  }

  for (QThread* thread : download_threads) {
    thread->wait();
  }
}

QSize TextBrowserViewer::sizeHint() const {
  auto doc_size = document()->size().toSize();

  doc_size.setHeight(doc_size.height() + contentsMargins().top() + contentsMargins().bottom());
  return doc_size;
}

void TextBrowserViewer::bindToBrowser(WebBrowser* browser) {
  m_browser = browser;

  // NOTE: Undo/redo actions are not forwarded because this viewer does not enable navigation anyway.

  viewport()->installEventFilter(browser);
}

void TextBrowserViewer::findText(const QString& text, bool backwards) {
  if (!text.isEmpty()) {
    bool found =
      QTextBrowser::find(text, backwards ? QTextDocument::FindFlag::FindBackward : QTextDocument::FindFlag(0));

    if (!found) {
      moveCursor(backwards ? QTextCursor::MoveOperation::End : QTextCursor::MoveOperation::Start);

      QTextBrowser::find(text, backwards ? QTextDocument::FindFlag::FindBackward : QTextDocument::FindFlag(0));
    }
  }
  else {
    moveCursor(QTextCursor::MoveOperation::Start);
  }
}

QString TextBrowserViewer::html() const {
  return QTextBrowser::toHtml();
}

QString TextBrowserViewer::plainText() const {
  return QTextBrowser::toPlainText();
}

QUrl TextBrowserViewer::url() const {
  return m_currentUrl;
}

void TextBrowserViewer::clear() {
  setHtml({});
}

static bool isGumboVoidTag(GumboTag tag) {
  switch (tag) {
    case GUMBO_TAG_AREA:
    case GUMBO_TAG_BASE:
    case GUMBO_TAG_BR:
    case GUMBO_TAG_COL:
    case GUMBO_TAG_EMBED:
    case GUMBO_TAG_HR:
    case GUMBO_TAG_IMG:
    case GUMBO_TAG_INPUT:
    case GUMBO_TAG_LINK:
    case GUMBO_TAG_META:
    case GUMBO_TAG_PARAM:
    case GUMBO_TAG_SOURCE:
    case GUMBO_TAG_TRACK:
    case GUMBO_TAG_WBR:
      return true;

    default:
      return false;
  }
}

static void collectImageUrlsFromGumboNode(GumboNode* node, QList<QString>& image_urls) {
  if (node == nullptr || node->type != GUMBO_NODE_ELEMENT) {
    return;
  }

  GumboElement& el = node->v.element;

  if (el.tag == GUMBO_TAG_IMG) {
    GumboAttribute* attr_src = gumbo_get_attribute(&el.attributes, "src");

    if (attr_src != nullptr && attr_src->value != nullptr) {
      image_urls.append(QString::fromUtf8(attr_src->value));
    }
  }

  GumboVector* children = &el.children;

  for (unsigned int i = 0; i < children->length; ++i) {
    collectImageUrlsFromGumboNode(static_cast<GumboNode*>(children->data[i]), image_urls);
  }
}

QString TextBrowserViewer::htmlForMessage(const Message& message, RootItem* root, Feed* feed) const {
  if (message.m_contentsKind == Message::ContentsKind::FetchedRaw) {
    return message.m_contents;
  }

  auto html_message = WebViewer::htmlForMessage(message, root, feed);

  // Remove other characters which cannot be displayed properly.
  static QRegularExpression exp_symbols("&#x1F[0-9A-F]{3};");

  html_message = html_message.replace(exp_symbols, QString());

  return html_message;
}

void TextBrowserViewer::printToPrinter(QPrinter* printer) {
  QTextBrowser::print(printer);
  onPrintingFinished(true);
}

void TextBrowserViewer::cleanupCache() {
  abortImageDownloading();
  m_downloadedImages.clear();
  TextBrowserImageCache::cleanup();
}

double TextBrowserViewer::verticalScrollBarPosition() const {
  return verticalScrollBar()->value();
}

void TextBrowserViewer::setVerticalScrollBarPosition(double pos) {
  verticalScrollBar()->setValue(int(pos));
}

void TextBrowserViewer::scrollVerticallyBy(double delta) {
  if (std::isfinite(delta)) {
    QScrollBar* scrollbar = verticalScrollBar();
    const double position =
      qBound(double(scrollbar->minimum()), double(scrollbar->value()) + delta, double(scrollbar->maximum()));
    scrollbar->setValue(int(position));
  }
}

void TextBrowserViewer::scrollVerticallyByPage(bool down) {
  scrollVerticallyBy((down ? 0.8 : -0.8) * verticalScrollBar()->pageStep());
}

void TextBrowserViewer::applyFont(const QFont& fon) {
  m_baseFont = fon;

  setFont(fon);
  setZoomFactor(zoomFactor());
}

void TextBrowserViewer::reloadPage() {
  QTextBrowser::reload();
}

void TextBrowserViewer::goBack() {
  QTextBrowser::backward();
}

void TextBrowserViewer::goForward() {
  QTextBrowser::forward();
}

void TextBrowserViewer::clearNavigationHistory() {
  QTextBrowser::clearHistory();
}

bool TextBrowserViewer::supportImagesLoading() const {
  return true;
}

bool TextBrowserViewer::supportsNavigation() const {
  return false;
}

void TextBrowserViewer::setLoadExternalResources(bool load_resources) {
  WebViewer::setLoadExternalResources(load_resources);

  if (m_currentHtml.isEmpty()) {
    return;
  }

  abortImageDownloading();
  m_downloadedImages.clear();

  emit loadingStarted();
  justSetHtml(htmlToDisplay(m_currentHtml), m_currentUrl, true);

  if (!load_resources || !startImageDownloading()) {
    emit loadingProgress(100);
    emit loadingFinished(true);
  }
}

qreal TextBrowserViewer::zoomFactor() const {
  return m_zoomFactor;
}

void TextBrowserViewer::setZoomFactor(qreal zoom_factor) {
  zoom_factor = normalizedZoomFactor(zoom_factor);
  const bool changed = !qFuzzyCompare(m_zoomFactor, zoom_factor);
  m_zoomFactor = zoom_factor;

  installImageHandler();

  if (m_imageHandler) {
    m_imageHandler->setZoomFactor(zoom_factor);
  }

  auto fon = font();

  fon.setPointSizeF(m_baseFont.pointSizeF() * zoom_factor);
  setFont(fon);

  if (changed) {
    document()->markContentsDirty(0, document()->characterCount());
    viewport()->update();
    emit viewerZoomFactorChanged(zoom_factor);
  }
}

void TextBrowserViewer::contextMenuEvent(QContextMenuEvent* event) {
  event->accept();

  auto* menu = new QMenu(this);
  menu->setAttribute(Qt::WidgetAttribute::WA_DeleteOnClose, true);

  processContextMenu(menu, event);
  menu->popup(event->globalPos());
}

void TextBrowserViewer::loadMessage(const Message& message, RootItem* root, Feed* feed) {
  ++m_navigationGeneration;
  emit loadingStarted();

  m_selectedItem = root;
  m_feed = feed;

  auto url = urlForMessage(message, root);
  auto html = htmlForMessage(message, root, feed);

  bool downloads_started = loadStaticHtml(html, url);

  QTextOption op;
  op.setTextDirection((message.m_rtlBehavior == RtlBehavior::Everywhere ||
                       message.m_rtlBehavior == RtlBehavior::EverywhereExceptFeedList ||
                       message.m_rtlBehavior == RtlBehavior::OnlyViewer)
                        ? Qt::LayoutDirection::RightToLeft
                        : Qt::LayoutDirection::LeftToRight);
  document()->setDefaultTextOption(op);

  if (!downloads_started) {
    emit loadingProgress(100);
    emit loadingFinished(true);
  }
}

void TextBrowserViewer::displayDownloadedPage(const QUrl& url, const QByteArray& data, const NetworkResult& res) {
  if (res.m_networkError == QNetworkReply::NetworkError::NoError) {
    const QString content_type = navigationMimeType(res.m_contentType, res.m_url, url);
    const QString path = url.path().toLower();

    // Images handling - either open externally or open as "data:base64".
    if (content_type.startsWith(QSL("image"))) {
      if (!loadExternalResources()) {
        emit openUrlInNewTab(true, url);
      }
      else {
        const QString image_data = QString::fromLatin1(data.toBase64());
        const QString html =
          QSL("<html><body><img src=\"data:%1;base64,%2\"></body></html>").arg(content_type, image_data);

        loadStaticHtml(html, url);
      }
    }
    // Gemini.
    else if (content_type == QSL(GEMINI_MIME_TYPE)) {
      QString htmlized_gemini = GeminiParser().geminiToHtml(data);

      loadStaticHtml(htmlized_gemini, url);
    }
    // XML handling - pretty print.
    else if (content_type.contains(QSL("xml"))) {
      QDomDocument dom;

      if (dom.setContent(data)) {
        loadStaticHtml(Qt::convertFromPlainText(dom.toString(2)), url);
      }
      else {
        loadStaticHtml(QString::fromUtf8(data).toHtmlEscaped(), url);
      }
    }
    // JSON handling - pretty print.
    else if (content_type.contains(QSL("json")) || path.endsWith(QSL(".json"))) {
      QJsonParseError error;
      const QJsonDocument doc = QJsonDocument::fromJson(data, &error);

      if (error.error == QJsonParseError::NoError) {
        loadStaticHtml(Qt::convertFromPlainText(QString::fromUtf8(doc.toJson(QJsonDocument::Indented))), url);
      }
      else {
        loadStaticHtml(Qt::convertFromPlainText(QString::fromUtf8(data)), url);
      }
    }
    // Markdown handling - pretty print.
    else if (content_type.contains(QSL("markdown")) || content_type.contains(QSL("x-markdown")) ||
             path.endsWith(QSL(".md")) || path.endsWith(QSL(".markdown")) || path.endsWith(QSL(".mdown")) ||
             path.endsWith(QSL(".mkd"))) {
      QTextDocument markdown_doc;

      markdown_doc.setMarkdown(QString::fromUtf8(data));

      if (loadStaticHtml(markdown_doc.toHtml(), url)) {
        return;
      }
    }
    // HTML handling - display.
    else if (content_type.contains(QSL("html"))) {
      bool no_images = loadStaticHtml(QString::fromUtf8(data), url);

      if (url.hasFragment()) {
        scrollToAnchor(url.fragment());
      }

      if (no_images) {
        return;
      }
    }
    // Fallback - show as plain text.
    else {
      loadStaticHtml(Qt::convertFromPlainText(QString::fromUtf8(data)), url);
    }
  }
  else {
    QString error = tr("The page cannot be loaded with HTTP/%1 error.").arg(QString::number(res.m_httpCode));

    if (!data.isEmpty()) {
      error += QSL("\n\n");
      error += QString::fromUtf8(data);
    }

    loadStaticHtml(Qt::convertFromPlainText(error), url);
  }

  emit loadingFinished(res.m_networkError == QNetworkReply::NetworkError::NoError);
}

void TextBrowserViewer::loadUrl(const QUrl& url) {
  if (url.isRelative() && url.scheme().isEmpty() && url.path().isEmpty() && url.hasFragment()) {
    // NOTE: We only scroll to anchor.
    scrollToAnchor(url.fragment());

    auto new_url = this->url();
    new_url.setFragment(url.fragment());

    emit pageUrlChanged(new_url);
    return;
  }

  const QUrl original_url = url;
  const auto generation = ++m_navigationGeneration;
  const QPointer<TextBrowserViewer> guard(this);
  emit loadingStarted();
  if (guard.isNull() || generation != m_navigationGeneration) {
    return;
  }

  NetworkFactory::HttpRequestOptions options;
  options.m_skipResponseBody = [original_url](const QNetworkReply& reply) {
    return shouldOfferDownload(reply, original_url);
  };

  QByteArray output;
  const auto response = NetworkFactory::performNetworkOperation(original_url.toString(),
                                                                5000,
                                                                {},
                                                                output,
                                                                QNetworkAccessManager::GetOperation,
                                                                {},
                                                                false,
                                                                {},
                                                                {},
                                                                networkProxyForCurrentRoot(),
                                                                NetworkFactory::Http2Status::DontSet,
                                                                NetworkFactory::CookiePolicy::UseSharedCookieJar,
                                                                options);

  if (guard.isNull() || generation != m_navigationGeneration) {
    return;
  }

  if (response.m_bodySkipped) {
    emit loadingFinished(true);
    offerDownload(original_url, WebFactory::suggestedDownloadFileName(original_url, response.m_url, response.m_headers));
    return;
  }

  displayDownloadedPage(original_url, output, response);
}

void TextBrowserViewer::setHtml(const QString& html, const QUrl& url, RootItem* root, Feed* feed) {
  ++m_navigationGeneration;
  emit loadingStarted();

  m_selectedItem = root;
  m_feed = feed;

  if (!loadStaticHtml(html, url)) {
    emit loadingProgress(100);
    emit loadingFinished(true);
  }
}

bool TextBrowserViewer::loadStaticHtml(const QString& html, const QUrl& url) {
  abortImageDownloading();

  m_currentHtml = html;
  m_downloadedImages.clear();

  justSetHtml(htmlToDisplay(html), url);

  if (loadExternalResources()) {
    return startImageDownloading();
  }

  return false;
}

void TextBrowserViewer::justSetHtml(const QString& html, const QUrl& url, bool keep_scroll) {
  const double scroll_position = verticalScrollBarPosition();

  m_currentUrl = url;

  document()->setBaseUrl(url);

  QHash<QString, ImageImportMetadata> metadata;

  QTextBrowser::setHtml(htmlWithImageImportTokens(html, metadata));
  restoreImageImportMetadata(document(), metadata);

  setZoomFactor(m_zoomFactor);
  setVerticalScrollBarPosition(keep_scroll ? scroll_position : 0.0);

  emit pageTitleChanged(documentTitle());
  emit pageUrlChanged(url);
}

void TextBrowserViewer::installImageHandler() {
  auto* layout = document()->documentLayout();

  if (m_imageHandler && m_imageHandler->parent() == layout) {
    if (layout->handlerForObject(QTextFormat::ImageObject) != m_imageHandler) {
      layout->registerHandler(QTextFormat::ImageObject, m_imageHandler);
    }

    return;
  }

  if (auto* native_handler = layout->handlerForObject(QTextFormat::ImageObject)) {
    m_imageHandler = new TextBrowserImageHandler(native_handler, layout);
    m_imageHandler->setZoomFactor(m_zoomFactor);
    layout->registerHandler(QTextFormat::ImageObject, m_imageHandler);
  }
}

void TextBrowserViewer::abortImageDownloading() {
  ++m_imageDownloadGeneration;

  if (!m_imageDownloader.isNull()) {
    m_imageDownloader->cancel();
    m_imageDownloader->disconnect(this);
  }

  if (!m_imageDownloadThread.isNull()) {
    m_imageDownloadThread->quit();
  }
}

bool TextBrowserViewer::startImageDownloading() {
  const QList<QUrl> image_urls = imageUrlsForHtml(m_currentHtml, m_currentUrl);

  if (image_urls.isEmpty()) {
    return false;
  }

  emit loadingProgress(0);

  const quint64 generation = ++m_imageDownloadGeneration;
  auto* thread = new QThread(this);
  auto* downloader = new TextBrowserImageDownloader(image_urls, networkProxyForCurrentRoot());

  m_imageDownloadThread = thread;
  m_imageDownloader = downloader;

  downloader->moveToThread(thread);

  connect(thread, &QThread::started, downloader, &TextBrowserImageDownloader::downloadImages);
  connect(downloader, &TextBrowserImageDownloader::downloadFinished, thread, &QThread::quit);
  connect(downloader,
          &TextBrowserImageDownloader::imageDownloaded,
          this,
          [this, generation](const QUrl& image_url, const QImage& image) {
            if (m_imageDownloadGeneration != generation) {
              return;
            }

            m_downloadedImages.insert(image_url, image);
          });
  connect(downloader, &TextBrowserImageDownloader::downloadProgress, this, [this, generation](int progress) {
    if (m_imageDownloadGeneration != generation) {
      return;
    }

    emit loadingProgress(progress);
  });
  connect(downloader, &TextBrowserImageDownloader::downloadFinished, this, [this, generation](bool success) {
    const QPointer<TextBrowserViewer> guard(this);

    if (m_imageDownloadGeneration != generation) {
      return;
    }

    reloadHtmlWithCachedImages();

    if (guard.isNull() || m_imageDownloadGeneration != generation) {
      return;
    }

    m_imageDownloader = nullptr;
    m_imageDownloadThread = nullptr;

    emit loadingProgress(100);

    if (!guard.isNull() && m_imageDownloadGeneration == generation) {
      emit loadingFinished(success);
    }
  });
  connect(thread, &QThread::finished, downloader, &QObject::deleteLater);
  connect(thread, &QThread::finished, thread, &QObject::deleteLater);

  thread->start();
  return true;
}

void TextBrowserViewer::reloadHtmlWithCachedImages() {
  justSetHtml(htmlToDisplay(m_currentHtml), m_currentUrl, true);
}

QList<QUrl> TextBrowserViewer::imageUrlsForHtml(const QString& html, const QUrl& base_url) const {
  // Gumbo recognizes both <img> and the legacy <image> spelling.
  if (!html.contains(QL1S("<im"), Qt::CaseInsensitive)) {
    return {};
  }

  QList<QString> raw_image_urls;
  QByteArray utf8 = html.toUtf8();
  GumboOutput* output = gumbo_parse(utf8.constData());

  collectImageUrlsFromGumboNode(output->root, raw_image_urls);
  gumbo_destroy_output(&kGumboDefaultOptions, output);

  QList<QUrl> image_urls;
  QSet<QUrl> seen_urls;

  for (const QString& raw_image_url : std::as_const(raw_image_urls)) {
    const QUrl image_url(raw_image_url);
    const QUrl resolved_image_url = image_url.isRelative() ? base_url.resolved(image_url) : image_url;

    if (!resolved_image_url.isValid()) {
      continue;
    }

    const QString scheme = resolved_image_url.scheme().toLower();

    if (scheme != QSL("http") && scheme != QSL("https") && scheme != QSL("gemini")) {
      continue;
    }

    if (!seen_urls.contains(resolved_image_url)) {
      seen_urls.insert(resolved_image_url);
      image_urls.append(resolved_image_url);
    }
  }

  return image_urls;
}

QUrl TextBrowserViewer::resolvedResourceUrl(const QUrl& resource_url) const {
  if (resource_url.isRelative()) {
    return m_currentUrl.resolved(resource_url);
  }
  else {
    return resource_url;
  }
}

QUrl TextBrowserViewer::imageUrlAt(const QPoint& pos) const {
  QTextCursor cursor = cursorForPosition(pos);
  QUrl image_url = imageUrlFromCursor(cursor);

  if (image_url.isValid()) {
    return image_url;
  }

  if (cursor.position() > 0) {
    QTextCursor previous_cursor(cursor);

    previous_cursor.movePosition(QTextCursor::MoveOperation::PreviousCharacter);
    image_url = imageUrlFromCursor(previous_cursor);

    if (image_url.isValid()) {
      return image_url;
    }
  }

  QTextCursor next_cursor(cursor);

  if (next_cursor.movePosition(QTextCursor::MoveOperation::NextCharacter)) {
    image_url = imageUrlFromCursor(next_cursor);
  }

  return image_url;
}

QUrl TextBrowserViewer::imageUrlFromCursor(const QTextCursor& cursor) const {
  const QTextCharFormat format = cursor.charFormat();

  if (!format.isImageFormat()) {
    return {};
  }

  const QTextImageFormat image_format = format.toImageFormat();
  const QUrl image_url(image_format.name());

  return image_url.isValid() ? resolvedResourceUrl(image_url) : QUrl();
}

QNetworkProxy TextBrowserViewer::networkProxyForCurrentRoot() const {
  return m_selectedItem.isNull() ? QNetworkProxy::ProxyType::DefaultProxy
                                 : m_selectedItem->account()->networkProxyForItem(m_feed.data());
}

TextBrowserDocument::TextBrowserDocument(TextBrowserViewer* parent) : QTextDocument(parent) {
  m_viewer = parent;
}

QVariant TextBrowserDocument::loadResource(int type, const QUrl& name) {
  if (m_viewer.isNull()) {
    return QTextDocument::loadResource(type, name);
  }

  if (QTextDocument::ResourceType(type) != QTextDocument::ImageResource) {
    return QTextDocument::loadResource(type, name);
  }

  const QUrl image_url = m_viewer->resolvedResourceUrl(name);
  const auto image = m_viewer->m_downloadedImages.constFind(image_url);

  if (image != m_viewer->m_downloadedImages.constEnd()) {
    return image.value();
  }

  const QString scheme = image_url.scheme().toLower();

  if (scheme == QSL("http") || scheme == QSL("https") || scheme == QSL("gemini")) {
    if (m_viewer->loadExternalResources() && m_viewer->m_imageDownloader.isNull()) {
      return m_viewer->m_placeholderImageError;
    }
    else {
      return m_viewer->m_placeholderImage;
    }
  }

  return QTextDocument::loadResource(type, name);
}

ContextMenuData TextBrowserViewer::provideContextMenuData(QContextMenuEvent* event) {
  ContextMenuData c;

  c.m_linkUrl = anchorAt(event->pos());
  c.m_imgLinkUrl = imageUrlAt(event->pos());
  c.m_selectedText = textCursor().selectedText();

  return c;
}
