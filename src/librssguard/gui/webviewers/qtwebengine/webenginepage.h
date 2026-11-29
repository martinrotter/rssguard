// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef WEBENGINEPAGE_H
#define WEBENGINEPAGE_H

#include <QWebEnginePage>

class WebEngineViewer;

class WebEnginePage : public QWebEnginePage {
    Q_OBJECT

  public:
    explicit WebEnginePage(bool is_dummy_page, QObject* parent = nullptr);
    ~WebEnginePage() override;

    WebEngineViewer* view() const;
    QList<QAction*> allPageActions() const;
    void printToPdfFile(const QString& file_path, quint64 content_generation);

  signals:
    void linkMouseClicked(const QUrl& url);

  private slots:
    void onProxyAuthenticationRequired(const QUrl& request_url,
                                       QAuthenticator* authenticator,
                                       const QString& proxy_host);
  protected:
    virtual QWebEnginePage* createWindow(WebWindowType type);
    virtual void javaScriptAlert(const QUrl& security_origin, const QString& msg);
    virtual bool acceptNavigationRequest(const QUrl& url, NavigationType type, bool is_main_frame);
    virtual void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel level,
                                          const QString& message,
                                          int line_number,
                                          const QString& source_id);
    virtual QStringList chooseFiles(FileSelectionMode mode,
                                    const QStringList& old_files,
                                    const QStringList& accepted_mime_types);

  private:
    void onPdfPrintingFinished(const QString& file_path, bool success, quint64 content_generation);

    bool m_isDummyPage;
    quint64 m_memoryDiagnosticId = 0;
};

#endif // WEBENGINEPAGE_H
