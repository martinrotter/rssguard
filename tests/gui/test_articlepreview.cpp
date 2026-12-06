// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/dialogs/formmain.h"
#include "gui/feedmessageviewer.h"
#include "gui/messagepreviewer.h"
#include "gui/tabwidget.h"
#include "gui/webbrowser.h"
#include "gui/webviewers/qtextbrowser/textbrowserviewer.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "network-web/webfactory.h"
#include "services/abstract/gui/custommessagepreviewer.h"

#include <memory>
#include <utility>

#include <QAction>
#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QVBoxLayout>

namespace {
  class TestMessagePreviewer : public CustomMessagePreviewer {
    public:
      explicit TestMessagePreviewer(bool has_browser)
        : m_browser(new WebBrowser(nullptr, this)), m_hasBrowser(has_browser) {
        auto* layout = new QVBoxLayout(this);
        layout->addWidget(m_browser);
        m_browser->setToolBarVisible(false);
      }

      WebBrowser* webBrowser() const override {
        return m_hasBrowser ? m_browser : nullptr;
      }

      void clear() override {
        m_browser->clear(false);
      }

      void loadMessage(const Message& message, RootItem* selected_item, Feed* feed) override {
        auto long_message = message;
        long_message.m_contents = message.m_contents.repeated(200);
        m_browser->loadMessage(long_message, selected_item, feed);
      }

    private:
      WebBrowser* m_browser;
      bool m_hasBrowser;
  };

  class TestServiceRoot : public ServiceRoot {
    public:
      QString code() const override {
        return QSL("article-preview-test");
      }

      QList<Message> obtainNewMessages(Feed*,
                                       const QHash<BagOfMessages, QStringList>&,
                                       const QHash<QString, QStringList>&) override {
        return {};
      }

      CustomMessagePreviewer* customMessagePreviewer() override {
        return m_previewer.get();
      }

      std::optional<Message> modifyArticleOnOpen(Feed&, const Message& message) override {
        if (m_contentsOnOpen.isEmpty()) {
          return std::nullopt;
        }
        ++m_openCalls;
        Message changed(message);
        changed.m_contents = m_contentsOnOpen;
        return changed;
      }

      std::unique_ptr<TestMessagePreviewer> m_previewer;
      QString m_contentsOnOpen;
      int m_openCalls = 0;
  };

  class ShowEventCounter : public QObject {
    public:
      int count = 0;

    protected:
      bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Show) {
          ++count;
        }
        return false;
      }
  };

  class DownloadLinkServer : public QTcpServer {
    public:
      explicit DownloadLinkServer(bool stall_first_body) : m_stallFirstBody(stall_first_body) {
        connect(this, &QTcpServer::newConnection, this, [this]() {
          while (hasPendingConnections()) {
            auto* socket = nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [this, socket, request = QByteArray()]() mutable {
              request += socket->readAll();
              if (!request.contains("\r\n\r\n")) {
                return;
              }
              QObject::disconnect(socket, &QTcpSocket::readyRead, nullptr, nullptr);
              respond(socket, request.split(' ').value(1));
            });
          }
        });
      }

      QUrl url(const QString& path) const {
        return QUrl(QSL("http://127.0.0.1:%1%2").arg(serverPort()).arg(path));
      }

      const QByteArray m_archive = QByteArray::fromHex("504b0506000000000000000000000000000000000000");
      int m_redirectRequests = 0;
      int m_fileRequests = 0;
      int m_pageRequests = 0;
      bool m_probeClosed = false;

    private:
      void respond(QTcpSocket* socket, const QByteArray& path) {
        if (path == "/go") {
          ++m_redirectRequests;
          socket->write("HTTP/1.1 302 Found\r\nLocation: /asset\r\n"
                        "Content-Length: 0\r\nConnection: close\r\n\r\n");
        }
        else if (path == "/release.zip" || path == "/asset") {
          ++m_fileRequests;
          const QByteArray type = path == "/asset" ? "text/plain" : "application/zip";
          const QByteArray disposition =
            path == "/asset" ? "Content-Disposition: Attachment; filename*=UTF-8''release%20asset.zip\r\n" : "";
          socket->write("HTTP/1.1 200 OK\r\nContent-Type: " + type + "\r\n" + disposition +
                        "Cache-Control: no-store\r\nContent-Length: " + QByteArray::number(m_archive.size()) +
                        "\r\nConnection: close\r\n\r\n");
          if (m_stallFirstBody && m_fileRequests == 1) {
            // Leave most of the body unwritten. The viewer should stop at the response headers.
            connect(socket, &QTcpSocket::disconnected, this, [this]() {
              m_probeClosed = true;
            });
            socket->write(m_archive.left(2));
            return;
          }
          socket->write(m_archive);
        }
        else if (path == "/page.zip") {
          ++m_pageRequests;
          const QByteArray html = "<p>HTML served from a ZIP-looking URL.</p>";
          socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " +
                        QByteArray::number(html.size()) + "\r\nConnection: close\r\n\r\n" + html);
        }
        else {
          socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        }
        socket->disconnectFromHost();
      }

      const bool m_stallFirstBody;
  };

  class DownloadDialogs : public QObject {
    public:
      DownloadDialogs(const DownloadLinkServer& server, QString action, QString path, bool cancel_transfer = false)
        : m_server(server), m_action(std::move(action)), m_path(std::move(path)), m_cancelTransfer(cancel_transfer) {
        qApp->installEventFilter(this);
      }

      QStringList m_actions;
      QString m_offerText;
      QString m_suggestedName;
      QString m_error;
      int m_offerCount = 0;
      int m_saveDialogCount = 0;
      int m_requestsAtPicker = -1;
      bool m_transferCanceled = false;

    protected:
      bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() != QEvent::Show) {
          return false;
        }
        auto* box = qobject_cast<QMessageBox*>(watched);
        if (box && box->windowTitle() == QCoreApplication::translate("WebFactory", "File download")) {
          QTimer::singleShot(0, this, [this, box = QPointer<QMessageBox>(box)]() {
            if (box.isNull()) {
              return;
            }
            ++m_offerCount;
            m_offerText = box->text();
            QAbstractButton* chosen = nullptr;
            for (auto* button : box->buttons()) {
              if (box->standardButton(button) == QMessageBox::NoButton) {
                m_actions.append(button->text());
                if (button->text() == m_action) {
                  chosen = button;
                }
              }
            }
            if (chosen) {
              chosen->click();
            }
            if (box && box->isVisible()) {
              box->reject();
            }
          });
        }
        else if (box && box->windowTitle() == QObject::tr("Cannot download file")) {
          m_error = box->text() + QSL("\n") + box->detailedText();
          QTimer::singleShot(0, box, &QDialog::reject);
        }
        else if (auto* dialog = qobject_cast<QFileDialog*>(watched);
                 dialog && dialog->acceptMode() == QFileDialog::AcceptSave) {
          QTimer::singleShot(0, this, [this, dialog = QPointer<QFileDialog>(dialog)]() {
            if (dialog.isNull()) {
              return;
            }
            ++m_saveDialogCount;
            m_requestsAtPicker = m_server.m_fileRequests;
            m_suggestedName = QFileInfo(dialog->selectedFiles().value(0)).fileName();
            if (m_path.isEmpty()) {
              dialog->reject();
              return;
            }

            // This case starts with an existing destination to check that Cancel preserves it.
            if (m_cancelTransfer) {
              dialog->setOption(QFileDialog::DontConfirmOverwrite);
            }
            const QFileInfo target(m_path);
            dialog->setDirectory(target.absolutePath());
            dialog->selectFile(target.fileName());
            static_cast<QDialog*>(dialog.data())->accept();
            if (dialog && dialog->isVisible()) {
              dialog->reject();
            }
          });
        }
        else if (auto* progress = qobject_cast<QDialog*>(watched);
                 m_cancelTransfer && progress && progress->windowTitle() == QObject::tr("Download file")) {
          for (auto* button : progress->findChildren<QPushButton*>()) {
            if (button->text() == QCoreApplication::translate("FormProgressWorker", "&Cancel")) {
              auto* timer = new QTimer(progress);
              connect(timer, &QTimer::timeout, button, [this, timer, button]() {
                if (m_server.m_fileRequests > 0) {
                  timer->stop();
                  m_transferCanceled = button->isEnabled();
                  button->click();
                }
              });
              timer->start(10);
              break;
            }
          }
        }
        return false;
      }

    private:
      const DownloadLinkServer& m_server;
      const QString m_action;
      const QString m_path;
      const bool m_cancelTransfer;
  };

  void prepareProfile(const QString& profile) {
    QDir().mkpath(profile + QDir::separator() + QSL(APP_CFG_PATH));
    QSettings settings(profile + QDir::separator() + QSL(APP_CFG_PATH) + QDir::separator() + QSL(APP_CFG_FILE),
                       QSettings::IniFormat);
    settings.setValue(GROUP(General) + QSL("/") + General::ShowSplashScreen, false);
    settings.setValue(GROUP(General) + QSL("/") + General::UpdateOnStartup, false);
    settings.setValue(GROUP(GUI) + QSL("/") + GUI::UseToastNotifications, false);
    settings.setValue(GROUP(Feeds) + QSL("/") + Feeds::FeedsUpdateOnStartup, false);
    settings.setValue(GROUP(Feeds) + QSL("/") + Feeds::AutoUpdateEnabled, false);
    settings.setValue(GROUP(Messages) + QSL("/") + Messages::AlwaysDisplayItemPreview, true);
    settings.sync();
  }
} // namespace

class TestArticlePreview : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();
    void delayedTabLoadPreservesVisibility_data();
    void delayedTabLoadPreservesVisibility();
    void delayedTabClosesWhenFeedIsRemoved();
    void textSearchWrapsBackward();
    void articleOpenCallbackUsesArticleId();
    void fetchedPlainTextRendersLiterally();
    void fullPageHtmlUsesItsOwnDocument();
    void linklessArticleUsesMatchingFeedBaseUrl();
    void followsArticlePreviewLinks_data();
    void followsArticlePreviewLinks();
    void offersBinaryArticleLinks_data();
    void offersBinaryArticleLinks();
    void rendersHtmlFromFileLikeLink();
    void cancelDownloadDestination();
    void cancelDownloadTransfer();
    void embeddedPreviewAfterClear_data();
    void embeddedPreviewAfterClear();
    void embeddedPreviewDoesNotRevealBackgroundTab();
    void customPreviewScrollRouting_data();
    void customPreviewScrollRouting();
    void defaultBrowserWarmup_data();
    void defaultBrowserWarmup();
    void cacheCleanupWithoutSelectedBrowser_data();
    void cacheCleanupWithoutSelectedBrowser();

  private:
    int openArticleTab(Feed* feed);
    bool displayArticle(RootItem* selected_item);
    bool selectContent(int content, bool hidden);

    std::unique_ptr<TestServiceRoot> m_account;
    Feed* m_feed = nullptr;
    Message m_message;
    std::unique_ptr<FormMain> m_window;
};

void TestArticlePreview::initTestCase() {
  m_account = std::make_unique<TestServiceRoot>();
  m_feed = new Feed(m_account.get());
  m_feed->setTitle(QSL("Preview test feed"));
  m_account->appendChild(m_feed);
  m_message.m_id = 1;
  m_message.m_title = QSL("Preview test article");
  m_message.m_contents = QSL("<p>Article preview regression test.</p>");
  m_message.m_created = QDateTime::currentDateTimeUtc();
  m_message.m_retrieved = m_message.m_created;
  m_window = std::make_unique<FormMain>();
  m_window->resize(1000, 700);
  m_window->show();
  QTRY_VERIFY(m_window->isVisible());
  QCOMPARE(m_window->tabWidget()->feedMessageViewer()->webBrowser(), nullptr);
}

void TestArticlePreview::init() {
  auto* tabs = m_window->tabWidget();
  QVERIFY(QMetaObject::invokeMethod(tabs, "closeAllTabs", Qt::DirectConnection));
  tabs->setCurrentIndex(0);
  qApp->settings()->setValue(GROUP(Messages), Messages::EnableMessagePreview, true);
  qApp->settings()->setValue(GROUP(Messages), Messages::AlwaysDisplayItemPreview, false);
  tabs->feedMessageViewer()->updateArticleViewerSettings();
  QVERIFY(tabs->feedMessageViewer()->messagesBrowser()->isHidden());
  m_account->m_previewer.reset();
  m_account->m_contentsOnOpen.clear();
  m_account->m_openCalls = 0;
}

int TestArticlePreview::openArticleTab(Feed* feed) {
  int index = -1;
  // Invoke the real slot, including its delayed load, without exporting the internal TabWidget class.
  QMetaObject::invokeMethod(m_window->tabWidget(),
                            "addSingleMessageView",
                            Qt::DirectConnection,
                            Q_RETURN_ARG(int, index),
                            Q_ARG(RootItem*, feed),
                            Q_ARG(Message, m_message),
                            Q_ARG(Feed*, feed));
  return index;
}

bool TestArticlePreview::displayArticle(RootItem* selected_item) {
  return QMetaObject::invokeMethod(m_window->tabWidget()->feedMessageViewer(),
                                   "displayMessage",
                                   Qt::DirectConnection,
                                   Q_ARG(Message, m_message),
                                   Q_ARG(RootItem*, selected_item),
                                   Q_ARG(Feed*, m_feed));
}

void TestArticlePreview::delayedTabLoadPreservesVisibility_data() {
  QTest::addColumn<int>("selection");
  QTest::newRow("background") << 0;
  QTest::newRow("selected-before-load") << 1;
  QTest::newRow("switched-back-before-load") << 2;
}

void TestArticlePreview::delayedTabLoadPreservesVisibility() {
  QFETCH(int, selection);
  auto* tabs = m_window->tabWidget();
  const int index = openArticleTab(m_feed);
  QCOMPARE(index, 1);
  auto* page = tabs->widget(index);
  auto* browser = page->findChild<WebBrowser*>();
  QVERIFY(browser != nullptr);
  QCOMPARE(page->webBrowser(), browser);
  QVERIFY(page->isHidden());
  QSignalSpy loaded(dynamic_cast<QObject*>(browser->viewer()), SIGNAL(loadingFinished(bool)));
  QVERIFY(loaded.isValid());
  if (selection != 0) {
    tabs->setCurrentIndex(index);
    QVERIFY(page->isVisible());
    if (selection == 2) {
      tabs->setCurrentIndex(0);
    }
  }
  ShowEventCounter shows;
  page->installEventFilter(&shows);
  QTRY_COMPARE(loaded.count(), 1);
  QVERIFY(loaded.constFirst().constFirst().toBool());
  QCOMPARE(shows.count, 0);
  QCOMPARE(tabs->currentIndex(), selection == 1 ? index : 0);
  QCOMPARE(page->isVisible(), selection == 1);
  QCOMPARE(page->isHidden(), selection != 1);
  QVERIFY(browser->viewer()->plainText().contains(QSL("Article preview regression test.")));

  // A loaded background page must still display normally when the user selects it.
  tabs->setCurrentIndex(index);
  QVERIFY(page->isVisible());
  QVERIFY(browser->isVisible());
  QVERIFY(tabs->feedMessageViewer()->isHidden());
  QVERIFY(m_window->findChild<QAction*>(QSL("m_actionBrowserScrollUp"))->isEnabled());
}

void TestArticlePreview::delayedTabClosesWhenFeedIsRemoved() {
  auto* tabs = m_window->tabWidget();
  auto feed = std::make_unique<Feed>(m_account.get());
  const int index = openArticleTab(feed.get());

  QCOMPARE(index, 1);
  QPointer<QWidget> page = tabs->widget(index);
  QVERIFY(!page.isNull());
  feed.reset();

  QTRY_COMPARE(tabs->count(), 1);
  QTRY_VERIFY(page.isNull());
}

void TestArticlePreview::articleOpenCallbackUsesArticleId() {
  auto* feeds = m_window->tabWidget()->feedMessageViewer();
  QSignalSpy tweaked(feeds->messagesBrowser(), SIGNAL(articleTweaked(Message)));
  QVERIFY(tweaked.isValid());
  Message article = m_message;
  const auto display = [&]() {
    return QMetaObject::invokeMethod(feeds,
                                     "displayMessage",
                                     Qt::DirectConnection,
                                     Q_ARG(Message, article),
                                     Q_ARG(RootItem*, m_feed),
                                     Q_ARG(Feed*, m_feed));
  };

  m_account->m_contentsOnOpen = QSL("<p>Modified on open.</p>");
  QVERIFY(display());
  QCOMPARE(m_account->m_openCalls, 1);
  QCOMPARE(tweaked.count(), 1);
  auto* browser = feeds->webBrowser();
  QVERIFY(browser != nullptr);
  QTRY_VERIFY(browser->viewer()->plainText().contains(QSL("Modified on open.")));

  article.m_isRead = true;
  article.m_contents = QSL("<p>Redrawn article.</p>");
  QVERIFY(display());
  QCOMPARE(m_account->m_openCalls, 1);
  QCOMPARE(tweaked.count(), 1);

  ++article.m_id;
  QVERIFY(display());
  QCOMPARE(m_account->m_openCalls, 2);
  QCOMPARE(tweaked.count(), 2);
}

void TestArticlePreview::fetchedPlainTextRendersLiterally() {
  auto* feeds = m_window->tabWidget()->feedMessageViewer();
  Message article = m_message;
  const QString body = QSL("<b>Literal tag</b>\nSecond line");
  const auto display = [&]() {
    return QMetaObject::invokeMethod(feeds,
                                     "displayMessage",
                                     Qt::DirectConnection,
                                     Q_ARG(Message, article),
                                     Q_ARG(RootItem*, m_feed),
                                     Q_ARG(Feed*, m_feed));
  };

  article.setFetchedContents(body, ArticleFetchFormat::ReadableHtml);
  QVERIFY(display());
  auto* browser = feeds->webBrowser();
  QVERIFY(browser != nullptr);
  QTRY_VERIFY(browser->viewer()->plainText().contains(QSL("Literal tag")));
  QVERIFY(!browser->viewer()->plainText().contains(QSL("<b>Literal tag</b>")));

  article.setFetchedContents(body, ArticleFetchFormat::PlainText);
  QVERIFY(display());
  QTRY_VERIFY(browser->viewer()->plainText().contains(body));
}

void TestArticlePreview::fullPageHtmlUsesItsOwnDocument() {
  auto* feeds = m_window->tabWidget()->feedMessageViewer();
  Message article = m_message;
  article.setFetchedContents(QSL("<!doctype html><html><head><title>Saved page title</title></head>"
                                 "<body><nav>Saved navigation</nav><h1>Saved page heading</h1></body></html>"),
                             ArticleFetchFormat::FullPageHtml);
  QVERIFY(QMetaObject::invokeMethod(feeds,
                                    "displayMessage",
                                    Qt::DirectConnection,
                                    Q_ARG(Message, article),
                                    Q_ARG(RootItem*, m_feed),
                                    Q_ARG(Feed*, m_feed)));
  auto* browser = feeds->webBrowser();
  QVERIFY(browser != nullptr);
  auto* viewer = browser->viewer();
  QCOMPARE(viewer->htmlForMessage(article, m_feed, m_feed), article.m_contents);
  if (auto* text_browser = dynamic_cast<TextBrowserViewer*>(viewer)) {
    QCOMPARE(text_browser->documentTitle(), QSL("Saved page title"));
  }
  else {
    QTRY_VERIFY(viewer->html().contains(QSL("<title>Saved page title</title>")));
  }
  QTRY_VERIFY(viewer->plainText().contains(QSL("Saved navigation")));
  QVERIFY(viewer->plainText().contains(QSL("Saved page heading")));
  QVERIFY(!viewer->plainText().contains(article.m_title));
}

void TestArticlePreview::textSearchWrapsBackward() {
  TextBrowserViewer viewer;
  const QString content = QSL("First match, second match, end of article.");
  const QString query = QSL("match");
  viewer.setPlainText(content);
  viewer.moveCursor(QTextCursor::MoveOperation::End);

  viewer.findText(query, true);
  QCOMPARE(viewer.textCursor().selectionStart(), int(content.lastIndexOf(query)));
  viewer.findText(query, true);
  QCOMPARE(viewer.textCursor().selectionStart(), int(content.indexOf(query)));
  viewer.findText(query, true);
  QCOMPARE(viewer.textCursor().selectionStart(), int(content.lastIndexOf(query)));
  QCOMPARE(viewer.textCursor().selectedText(), query);
}

void TestArticlePreview::linklessArticleUsesMatchingFeedBaseUrl() {
  const QString unicode_path_segment = QString::fromUtf8("\xF0\x9F\x93\xB0");
  TestServiceRoot account;
  auto* feed = new Feed(&account);
  feed->setId(42);
  feed->setSource(QSL("https://reader:secret@example.invalid:8443/feeds/%1/news.xml?token=secret#section")
                    .arg(unicode_path_segment));
  account.appendChild(feed);

  auto message = m_message;
  message.m_feedId = feed->id();
  TextBrowserViewer viewer;
  viewer.loadMessage(message, &account, feed);
  QCOMPARE(viewer.url(), QUrl(QSL("https://example.invalid:8443/feeds/%1/news.xml").arg(unicode_path_segment)));
  QCOMPARE(viewer.document()->baseUrl().resolved(QUrl(QSL("images/photo.png"))),
           QUrl(QSL("https://example.invalid:8443/feeds/%1/images/photo.png").arg(unicode_path_segment)));

  message.m_feedId = 43;
  viewer.loadMessage(message, &account, nullptr);
  QVERIFY(viewer.url().isEmpty());
  QVERIFY(viewer.plainText().contains(QSL("Article preview regression test.")));
}

void TestArticlePreview::followsArticlePreviewLinks_data() {
  QTest::addColumn<bool>("absolute_link");
  QTest::addColumn<bool>("has_base");

  QTest::newRow("absolute-no-base") << true << false;
  QTest::newRow("relative-with-base") << false << true;
  QTest::newRow("relative-no-base") << false << false;
}

void TestArticlePreview::followsArticlePreviewLinks() {
  QFETCH(bool, absolute_link);
  QFETCH(bool, has_base);

  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  QFile destination_file(directory.filePath(QSL("destination.html")));
  QVERIFY(destination_file.open(QIODevice::WriteOnly));
  const QByteArray destination_html = "<p>Clicked destination</p>";
  QCOMPARE(destination_file.write(destination_html), qint64(destination_html.size()));
  destination_file.close();
  const QUrl destination = QUrl::fromLocalFile(destination_file.fileName());
  const QUrl base = has_base ? QUrl::fromLocalFile(directory.filePath(QSL("article.html"))) : QUrl();

  TestServiceRoot account;
  auto* feed = new Feed(&account);
  feed->setId(42);
  feed->setSource(directory.filePath(QSL("feed.xml")));
  account.appendChild(feed);
  auto article = m_message;
  article.m_feedId = feed->id();
  article.m_url = base.toString();
  const QString target = absolute_link ? destination.toString(QUrl::FullyEncoded) : QSL("destination.html");
  article.m_contents = QSL("<p><a href=\"%1\">Preview target</a></p>").arg(target);

  WebBrowser browser;
  auto* text = dynamic_cast<TextBrowserViewer*>(browser.viewer());
  if (text == nullptr) {
    QSKIP("The link click uses the QTextBrowser article viewer.");
  }
  browser.resize(600, 400);
  browser.show();
  browser.loadMessage(article, &account, feed);
  QCOMPARE(text->url(), base);
  auto link = text->document()->find(QSL("Preview target"));
  QVERIFY(!link.isNull());
  link.setPosition(link.selectionStart() + 1);
  const QPoint position = text->cursorRect(link).center();
  QVERIFY(!text->anchorAt(position).isEmpty());

  QSignalSpy clicked(text, &QTextBrowser::anchorClicked);
  QTest::mouseClick(text->viewport(), Qt::LeftButton, Qt::NoModifier, position);
  QCOMPARE(clicked.size(), 1);
  if (absolute_link || has_base) {
    QCOMPARE(text->url(), destination);
    QVERIFY(text->plainText().contains(QSL("Clicked destination")));
  }
  else {
    QCOMPARE(text->url(), base);
    QVERIFY(text->plainText().contains(QSL("Preview target")));
  }
}

void TestArticlePreview::offersBinaryArticleLinks_data() {
  QTest::addColumn<QString>("link_path");
  QTest::addColumn<bool>("save");
  QTest::newRow("zip-mime-copy") << QSL("/release.zip") << false;
  QTest::newRow("attachment-save") << QSL("/asset") << true;
  QTest::newRow("redirected-attachment-copy") << QSL("/go") << false;
}

void TestArticlePreview::offersBinaryArticleLinks() {
  QFETCH(QString, link_path);
  QFETCH(bool, save);

  WebBrowser browser;
  auto* text = dynamic_cast<TextBrowserViewer*>(browser.viewer());
  const bool redirected = link_path == QSL("/go");
  if (redirected && text == nullptr) {
    QSKIP("The original URL is retained by the text viewer's redirect handling.");
  }

  DownloadLinkServer server(text != nullptr);
  QVERIFY(server.listen(QHostAddress::LocalHost));
  const auto url = server.url(link_path);
  const auto base = server.url(QSL("/article"));
  const auto expected_name = link_path == QSL("/release.zip") ? QSL("release.zip") : QSL("release asset.zip");
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString saved_path = directory.filePath(QSL("saved.zip"));
  const QString download_action = QCoreApplication::translate("WebFactory", "Download as…");
  const QString copy_action = QCoreApplication::translate("WebFactory", "Copy file URL");

  auto* settings = qApp->settings();
  const QVariant notifications = settings->value(GROUP(GUI), SETTING(GUI::EnableNotifications));
  const QVariant follow_links = settings->value(GROUP(Web), SETTING(Web::FollowLinks));
  const auto restore_settings = qScopeGuard([&]() {
    settings->setValue(GROUP(GUI), GUI::EnableNotifications, notifications);
    settings->setValue(GROUP(Web), Web::FollowLinks, follow_links);
  });
  settings->setValue(GROUP(GUI), GUI::EnableNotifications, false);
  settings->setValue(GROUP(Web), Web::FollowLinks, true);
  DownloadDialogs dialogs(server, save ? download_action : copy_action, saved_path);

  browser.resize(600, 400);
  browser.show();
  QGuiApplication::clipboard()->setText(QSL("not copied yet"));

  if (text != nullptr) {
    auto article = m_message;
    article.m_url = base.toString();
    article.m_contents = QSL("<p>Current article. <a href=\"%1\">Release asset</a></p>").arg(url.toString());
    browser.loadMessage(article, m_account.get(), m_feed);
    QVERIFY(text->plainText().contains(QSL("Current article.")));
    auto link = text->document()->find(QSL("Release asset"));
    QVERIFY(!link.isNull());
    link.setPosition(link.selectionStart() + 1);
    const QPoint position = text->cursorRect(link).center();
    QVERIFY(!text->anchorAt(position).isEmpty());
    QSignalSpy finished(text, SIGNAL(loadingFinished(bool)));
    QTest::mouseClick(text->viewport(), Qt::LeftButton, Qt::NoModifier, position);
    QCOMPARE(finished.size(), 1);
    QVERIFY(finished.at(0).at(0).toBool());
    QCOMPARE(text->url(), base);
    QVERIFY(text->plainText().contains(QSL("Current article.")));
  }
  else {
    browser.loadUrl(url);
  }

  QTRY_COMPARE(dialogs.m_offerCount, 1);
  QCOMPARE(dialogs.m_actions, (QStringList{download_action, copy_action}));
  QVERIFY(dialogs.m_offerText.contains(expected_name));
  QCOMPARE(server.m_redirectRequests, redirected ? 1 : 0);
  if (text != nullptr) {
    QTRY_VERIFY(server.m_probeClosed);
  }

  if (save) {
    QTRY_VERIFY(QFileInfo::exists(saved_path) || !dialogs.m_error.isEmpty());
    QVERIFY2(dialogs.m_error.isEmpty(), qPrintable(dialogs.m_error));
    QCOMPARE(dialogs.m_saveDialogCount, 1);
    QCOMPARE(dialogs.m_requestsAtPicker, 1);
    QCOMPARE(dialogs.m_suggestedName, expected_name);
    QFile file(saved_path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), server.m_archive);
    QCOMPARE(server.m_fileRequests, 2);
  }
  else {
    QTRY_COMPARE(QUrl(QGuiApplication::clipboard()->text()), url);
    QCOMPARE(dialogs.m_saveDialogCount, 0);
    QCOMPARE(server.m_fileRequests, 1);
  }
}

void TestArticlePreview::rendersHtmlFromFileLikeLink() {
  TextBrowserViewer viewer;
  DownloadLinkServer server(false);
  QVERIFY(server.listen(QHostAddress::LocalHost));
  const auto url = server.url(QSL("/page.zip"));
  QSignalSpy finished(&viewer, SIGNAL(loadingFinished(bool)));

  viewer.loadUrl(url);
  QCOMPARE(server.m_pageRequests, 1);
  QCOMPARE(viewer.url(), url);
  QCOMPARE(viewer.plainText().trimmed(), QSL("HTML served from a ZIP-looking URL."));
  QCOMPARE(finished.size(), 1);
  QVERIFY(finished.at(0).at(0).toBool());
}

void TestArticlePreview::cancelDownloadDestination() {
  DownloadLinkServer server(false);
  QVERIFY(server.listen(QHostAddress::LocalHost));
  DownloadDialogs dialogs(server, {}, {});

  QVERIFY(!qApp->web()->downloadUrlToFile(server.url(QSL("/release.zip"))));
  QCOMPARE(dialogs.m_saveDialogCount, 1);
  QCOMPARE(dialogs.m_suggestedName, QSL("release.zip"));
  QCOMPARE(dialogs.m_requestsAtPicker, 0);
  QCOMPARE(server.m_fileRequests, 0);
  QVERIFY(dialogs.m_error.isEmpty());
}

void TestArticlePreview::cancelDownloadTransfer() {
  DownloadLinkServer server(true);
  QVERIFY(server.listen(QHostAddress::LocalHost));
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QSL("saved.zip"));
  const QByteArray existing = "existing contents";
  QFile destination(path);
  QVERIFY(destination.open(QIODevice::WriteOnly));
  QCOMPARE(destination.write(existing), qint64(existing.size()));
  destination.close();

  DownloadDialogs dialogs(server, {}, path, true);
  QVERIFY(!qApp->web()->downloadUrlToFile(server.url(QSL("/asset")), QSL("offered.zip")));
  QCOMPARE(dialogs.m_requestsAtPicker, 0);
  QCOMPARE(dialogs.m_suggestedName, QSL("offered.zip"));
  QVERIFY(dialogs.m_transferCanceled);
  QTRY_VERIFY(server.m_probeClosed);
  QCOMPARE(server.m_fileRequests, 1);
  QVERIFY(dialogs.m_error.isEmpty());

  QVERIFY(destination.open(QIODevice::ReadOnly));
  QCOMPARE(destination.readAll(), existing);
  QCOMPARE(QDir(directory.path()).entryList(QDir::Files | QDir::Hidden), QStringList{QSL("saved.zip")});
}

void TestArticlePreview::embeddedPreviewAfterClear_data() {
  QTest::addColumn<bool>("valid_item");
  QTest::newRow("selected-article") << true;
  QTest::newRow("no-selected-item") << false;
}

void TestArticlePreview::embeddedPreviewAfterClear() {
  QFETCH(bool, valid_item);
  auto* feeds = m_window->tabWidget()->feedMessageViewer();
  auto* preview = feeds->messagesBrowser();
  for (int pass = 0; pass < 2; ++pass) {
    QVERIFY(QMetaObject::invokeMethod(preview, "clear", Qt::DirectConnection));
    QVERIFY(preview->isHidden());
    QVERIFY(displayArticle(valid_item ? m_feed : nullptr));
    QCOMPARE(preview->isVisible(), valid_item);
    QCOMPARE(preview->isHidden(), !valid_item);
    if (valid_item) {
      QVERIFY(feeds->webBrowser()->isVisible());
      QVERIFY(feeds->webBrowser()->viewer()->plainText().contains(QSL("Article preview regression test.")));
    }
  }
}

void TestArticlePreview::embeddedPreviewDoesNotRevealBackgroundTab() {
  auto* tabs = m_window->tabWidget();
  auto* feeds = tabs->feedMessageViewer();
  const int index = openArticleTab(m_feed);
  QCOMPARE(index, 1);
  tabs->setCurrentIndex(index);
  ShowEventCounter shows;
  feeds->installEventFilter(&shows);
  QVERIFY(displayArticle(m_feed));
  QVERIFY(!feeds->messagesBrowser()->isHidden());
  QVERIFY(!feeds->messagesBrowser()->isVisible());
  QVERIFY(feeds->isHidden());
  QCOMPARE(tabs->currentIndex(), index);
  QCOMPARE(shows.count, 0);
  tabs->setCurrentIndex(0);
  QVERIFY(feeds->messagesBrowser()->isVisible());
  QVERIFY(feeds->webBrowser()->viewer()->plainText().contains(QSL("Article preview regression test.")));
}

void TestArticlePreview::customPreviewScrollRouting_data() {
  QTest::addColumn<bool>("has_browser");
  QTest::newRow("browser") << true;
  QTest::newRow("no-browser") << false;
}

void TestArticlePreview::customPreviewScrollRouting() {
  QFETCH(bool, has_browser);
  auto* tabs = m_window->tabWidget();
  auto* feeds = tabs->feedMessageViewer();
  auto* preview = feeds->messagesBrowser();
  auto* default_browser = feeds->webBrowser();
  m_account->m_previewer = std::make_unique<TestMessagePreviewer>(has_browser);
  auto* browser = m_account->m_previewer->webBrowser();
  QVERIFY(displayArticle(m_feed));
  QCOMPARE(feeds->webBrowser(), browser);
  auto* scroll_down = m_window->findChild<QAction*>(QSL("m_actionBrowserScrollDown"));
  auto* scroll_up = m_window->findChild<QAction*>(QSL("m_actionBrowserScrollUp"));
  QVERIFY(scroll_down != nullptr && scroll_up != nullptr);
  QCOMPARE(scroll_down->isEnabled(), has_browser);
  QCOMPARE(scroll_up->isEnabled(), has_browser);
  if (has_browser) {
    QTRY_VERIFY(browser->isVisible());
    scroll_down->trigger();
    QTRY_VERIFY(browser->verticalScrollBarPosition() > 0.0);
    QCOMPARE(default_browser->verticalScrollBarPosition(), 0.0);
    scroll_up->trigger();
    QTRY_COMPARE(browser->verticalScrollBarPosition(), 0.0);
  }
  preview->hide();
  QCOMPARE(feeds->webBrowser(), browser);
  QVERIFY(!scroll_down->isEnabled());
  if (has_browser) {
    browser->setVerticalScrollBarPosition(100.0);
    const double position = browser->verticalScrollBarPosition();
    QVERIFY(position > 0.0);
    QVERIFY(QMetaObject::invokeMethod(tabs, "scrollUpCurrentBrowser", Qt::DirectConnection));
    QCOMPARE(browser->verticalScrollBarPosition(), position);
    QVERIFY(QMetaObject::invokeMethod(tabs, "scrollDownCurrentBrowser", Qt::DirectConnection));
    QCOMPARE(browser->verticalScrollBarPosition(), position);
  }
  preview->show();
  QCOMPARE(feeds->webBrowser(), browser);
  QCOMPARE(scroll_down->isEnabled(), has_browser);

  QVERIFY(QMetaObject::invokeMethod(preview, "showItemDetails", Qt::DirectConnection, Q_ARG(RootItem*, m_feed)));
  QCOMPARE(feeds->webBrowser(), nullptr);
  QVERIFY(!scroll_down->isEnabled());
  m_account->m_previewer.reset();
  QVERIFY(displayArticle(m_feed));
  QCOMPARE(feeds->webBrowser(), default_browser);
  QVERIFY(scroll_down->isEnabled());
}

bool TestArticlePreview::selectContent(int content, bool hidden) {
  auto* preview = m_window->tabWidget()->feedMessageViewer()->messagesBrowser();
  if (content == 1 || content == 2) {
    m_account->m_previewer = std::make_unique<TestMessagePreviewer>(content == 1);
  }
  const bool loaded =
    content == 3 ? QMetaObject::invokeMethod(preview, "showItemDetails", Qt::DirectConnection, Q_ARG(RootItem*, m_feed))
                 : displayArticle(m_feed);
  if (hidden) {
    preview->hide();
  }
  return loaded;
}

void TestArticlePreview::defaultBrowserWarmup_data() {
  QTest::addColumn<int>("content");
  QTest::addColumn<bool>("hidden");
  const QStringList names{QSL("default"), QSL("custom-browser"), QSL("custom-no-browser"), QSL("item-details")};
  for (int content = 0; content < names.size(); ++content) {
    for (bool hidden : {false, true}) {
      const auto name = names.at(content) + (hidden ? QSL("-hidden") : QSL("-visible"));
      QTest::newRow(qPrintable(name)) << content << hidden;
    }
  }
}

void TestArticlePreview::defaultBrowserWarmup() {
  QFETCH(int, content);
  QFETCH(bool, hidden);
  auto* feeds = m_window->tabWidget()->feedMessageViewer();
  auto* default_browser = feeds->webBrowser();
  QVERIFY(default_browser != nullptr);
  QVERIFY(selectContent(content, hidden));
  auto* selected_browser = feeds->webBrowser();
  QSignalSpy loaded(dynamic_cast<QObject*>(default_browser->viewer()), SIGNAL(loadingFinished(bool)));
  QVERIFY(loaded.isValid());
  feeds->warmUpBrowser();
  QTRY_VERIFY(!loaded.isEmpty() && loaded.constLast().constFirst().toBool());
  QTRY_VERIFY(default_browser->viewer()->plainText().trimmed().isEmpty());
  QCOMPARE(feeds->webBrowser(), selected_browser);
  QCOMPARE(feeds->messagesBrowser()->isHidden(), hidden);
  if (content == 1) {
    QTRY_VERIFY(selected_browser->viewer()->plainText().contains(QSL("Article preview regression test.")));
  }
}

void TestArticlePreview::cacheCleanupWithoutSelectedBrowser_data() {
  defaultBrowserWarmup_data();
}

void TestArticlePreview::cacheCleanupWithoutSelectedBrowser() {
  QFETCH(int, content);
  QFETCH(bool, hidden);
  QVERIFY(selectContent(content, hidden));
  auto* feeds = m_window->tabWidget()->feedMessageViewer();
  auto* selected_browser = feeds->webBrowser();
  QImage image(1, 1, QImage::Format::Format_ARGB32);
  image.fill(Qt::GlobalColor::red);
  QByteArray image_data;
  QBuffer buffer(&image_data);
  QVERIFY(buffer.open(QIODevice::OpenModeFlag::WriteOnly));
  QVERIFY(image.save(&buffer, "PNG"));
  const QUrl url(QSL("https://cache.example.invalid/preview.png"));
  QVERIFY(TextBrowserImageCache::saveImage(url, image_data));
  QVERIFY(TextBrowserImageCache::loadImage(url, image));
  auto* cleanup = m_window->findChild<QAction*>(QSL("m_actionCleanupWebCache"));
  QVERIFY(cleanup != nullptr && cleanup->isEnabled());
  cleanup->trigger();
  QVERIFY(!QFileInfo::exists(TextBrowserImageCache::cacheFilePath(url)));
  QCOMPARE(feeds->webBrowser(), selected_browser);
  QCOMPARE(feeds->messagesBrowser()->isHidden(), hidden);
}

void TestArticlePreview::cleanupTestCase() {
  m_window->tabWidget()->setCurrentIndex(0);
  QVERIFY(displayArticle(m_feed));
  QPointer<MessagePreviewer> preview(m_window->tabWidget()->feedMessageViewer()->messagesBrowser());
  QVERIFY(preview->isVisible());
  auto* scroll_up = m_window->findChild<QAction*>(QSL("m_actionBrowserScrollUp"));
  QVERIFY(scroll_up != nullptr);
  QVERIFY(scroll_up->isEnabled());
  preview->hide();
  QVERIFY(!scroll_up->isEnabled());
  preview->show();
  QVERIFY(scroll_up->isEnabled());
  m_window.reset();
  QVERIFY(preview.isNull());
}

int main(int argc, char* argv[]) {
  QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
  QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QTemporaryDir directory;
  if (!directory.isValid()) {
    return 1;
  }
  prepareProfile(directory.path());
  QStringList arguments{QString::fromLocal8Bit(argv[0]), QSL("--data"), directory.path(), QSL("--no-single-instance")};
  if (!qEnvironmentVariableIsSet("RSSGUARD_TEST_WEBENGINE")) {
    arguments.append(QSL("--force-text-browser"));
  }
  Application application(QSL("rssguard-article-preview-test"), argc, argv, arguments);
  application.setQuitOnLastWindowClosed(false);
  application.setFeedReader(new FeedReader(&application));
  TestArticlePreview tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "test_articlepreview.moc"
