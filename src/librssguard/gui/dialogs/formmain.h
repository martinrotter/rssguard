// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef FORMMAIN_H
#define FORMMAIN_H

#include "core/feeddownloader.h"

#include "ui_formmain.h"

#include <QMainWindow>

class CommandPalette;
class RootItem;
class ServiceRoot;
class StatusBar;
class TrayIconMenu;
class QWidgetAction;

class RSSGUARD_DLLSPEC FormMain : public QMainWindow {
    Q_OBJECT

    friend class TabWidget;
    friend class WebBrowser;
    friend class MessagesView;
    friend class FeedsView;
    friend class CommandPalette;

  public:
    explicit FormMain(QWidget* parent = nullptr, Qt::WindowFlags f = Qt::WindowType::Widget);
    virtual ~FormMain();

    // Returns menu for the tray icon.
    TrayIconMenu* trayMenu();

    // Returns global tab widget.
    TabWidget* tabWidget() const;

    // Access to statusbar.
    StatusBar* statusBar() const;

    // Returns list of all globally available actions.
    // NOTE: This is used for setting dynamic shortcuts
    // for given actions.
    QList<QAction*> allActions() const;
    void resolveCommandPaletteShortcut(const QList<QAction*>& actions);

#if defined(Q_OS_WIN)
    // Returns actions mirrored by the Windows taskbar thumbnail toolbar.
    QList<QAction*> taskbarThumbnailActions() const;
#endif

    // Loads/saves visual state of the application.
    void loadSize();
    void saveSize();

    // Hides all GUI elements so that only tab widget contents are visible.
    void hideShowObtrusiveGuiElements(bool show);
    void showFeedsWithErrors();
    void editQuery(RootItem* query);
    void showSettings(bool external_tools = false);

  public slots:
    void display();
    void switchVisibility(bool force_hide = false);
    void switchFullscreenMode();
    void showAddAccountDialog();

  private slots:
    void updateAddItemMenu();
    void updateRecycleBinMenu();
    void updateAccountsMenu();

    void updateTabsButtonsAvailability(int index);
    void updateMessageButtonsAvailability();
    void updateFeedButtonsAvailability();

    void onFeedUpdatesStarted();
    void onFeedUpdatesStopRequested();
    void onFeedUpdatesProgress(const Feed* feed, int current, int total);
    void onFeedUpdatesFinished(const FeedDownloadResults& results);

    // Displays various dialogs.
    void backupDatabaseSettings();
    void restoreDatabaseSettings();
    void showDocs();
    void showDbCleanupAssistant();
    void reportABug();
    void donate();

  protected:
    virtual void resizeEvent(QResizeEvent* event);
    virtual void changeEvent(QEvent* event);
    virtual void closeEvent(QCloseEvent* event);
    virtual void showEvent(QShowEvent* event);
    virtual void hideEvent(QHideEvent* event);
#if QT_VERSION_MAJOR > 5
    virtual bool nativeEvent(const QByteArray& event_type, void* message, qintptr* result);
#else
    virtual bool nativeEvent(const QByteArray& event_type, void* message, long* result);
#endif

  signals:
    void windowResized(const QSize& new_size);

  private:
    void createConnections();
    void setupIcons();
    void setupCommandMetadata();
    QList<QAction*> createAccountAddActions(ServiceRoot& account, QObject& owner);

    QScopedPointer<Ui::FormMain> m_ui;
    QWidgetAction* m_actionToolbarMainMenu;
    StatusBar* m_statusBar;
    QScopedPointer<CommandPalette> m_commandPalette;
    bool m_feedUpdatesStopRequested = false;
};

#endif // FORMMAIN_H
