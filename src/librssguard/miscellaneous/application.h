// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef APPLICATION_H
#define APPLICATION_H

#include "core/feeddownloader.h"
#include "gui/guiaction.h"
#include "miscellaneous/notification.h"
#include "miscellaneous/singleapplication.h"

#include <utility>

#include <QIcon>
#include <QList>
#include <QScopedPointer>
#include <QSharedPointer>
#include <QSystemTrayIcon>

#if defined(qApp)
#undef qApp
#endif

// Define new qApp macro. Yeaaaaah.
#define qApp (Application::instance())

class FormMain;
class IconFactory;
class Mutex;
class QAction;
class QCommandLineParser;
class QSplashScreen;
class QThreadPool;
class QWidget;
class WebFactory;
class NotificationFactory;
class ToastNotificationsManager;
class WebViewer;
class Settings;
class DatabaseFactory;
class FeedReader;
class Localization;
class SkinFactory;
class SystemFactory;
class TrayIcon;
class WindowsTaskbar;
class ApplicationLifecycle;
class ApplicationLogManager;
class ApplicationPaths;
class GuiNotificationCoordinator;
class CommandLineController;
class MemoryDiagnostics;
class ShortcutPriority;
class WindowDimming;

struct GuiMessage {
  public:
    GuiMessage() {
    }
    GuiMessage(QString title,
               QString message,
               QSystemTrayIcon::MessageIcon type = QSystemTrayIcon::MessageIcon::Information,
               QIcon icon = {})
      : m_title(std::move(title)), m_message(std::move(message)), m_type(type), m_icon(std::move(icon)) {
    }

    QString m_title;
    QString m_message;
    QSystemTrayIcon::MessageIcon m_type;
    QIcon m_icon;
    FeedDownloadResults m_feedFetchResults;
};

Q_DECLARE_METATYPE(GuiMessage)

struct GuiMessageDestination {
  public:
    GuiMessageDestination(bool tray = true, bool message_box = false, bool status_bar = false)
      : m_tray(tray), m_messageBox(message_box), m_statusBar(status_bar) {
    }

    static GuiMessageDestination configuredNotification() {
      GuiMessageDestination destination(true, true);
      destination.m_dialogWhenNotificationsDisabled = false;
      return destination;
    }

    bool m_tray;
    bool m_messageBox;
    bool m_statusBar;
    bool m_dialogWhenNotificationsDisabled = true;
};

Q_DECLARE_METATYPE(GuiMessageDestination)

class RSSGUARD_DLLSPEC Application : public SingleApplication {
  Q_OBJECT

  public:
    explicit Application(const QString& id, int& argc, char** argv, const QStringList& raw_cli_args);
    virtual ~Application();

    virtual bool event(QEvent* event);
    bool notify(QObject* receiver, QEvent* event) override;

    void updateCliDebugStatus();
    void reactOnForeignNotifications();
    void hideOrShowMainForm();
    void loadDynamicShortcuts();
    void deactivateShortcutPriority();
    void showSplashMessage(const QString& message);
    void finishSplash(QWidget* main_window = nullptr);
    void offerPolls() const;
    void offerChanges();

    bool isAlreadyRunning();
    QStringList builtinSounds() const;

    FeedReader* feedReader();
    void setFeedReader(FeedReader* feed_reader);

    // Globally accessible actions.
    QList<QAction*> userActions();

    // Globally accessible actions for the sole purpose of keyboard shortcuts.
    QList<QAction*> userAndExtraActions();

    // Check whether this application starts for the first time (ever).
    bool isFirstRun() const;

    // Check whether CURRENT VERSION of the application starts for the first time.
    bool isFirstRunCurrentVersion() const;

    QCommandLineParser* cmdParser();
    WebFactory* web() const;
    SystemFactory* system();
    SkinFactory* skins();
    Localization* localization();
    DatabaseFactory* database();
    IconFactory* icons();
    ApplicationPaths* applicationPaths() const;
    GuiNotificationCoordinator* guiNotifications() const;
    Settings* settings() const;
    WindowDimming* windowDimming() const;
    Mutex* feedUpdateLock();
    FormMain* mainForm();
    QWidget* mainFormWidget();
    TrayIcon* trayIcon();
    NotificationFactory* notifications() const;

#if QT_VERSION_MAJOR > 5
    QThreadPool* workHorsePool() const;
#endif

    ToastNotificationsManager* toastNotifications() const;

    QIcon desktopAwareIcon() const;

    QString tempFolder() const;
    QString documentsFolder() const;
    QString homeFolder() const;
    QString configFolder() const;

    // These return user ready folders.
    QString userDataAppFolder() const;
    QString userDataHomeFolder() const;
    QString customDataFolder() const;

    // Returns the base folder to which store user data, the "data" folder.
    // NOTE: Use this to get correct path under which store user data.
    QString userDataFolder();

    QString replaceUserDataFolderPlaceholder(QString text, bool double_escape = false) const;
    QStringList replaceUserDataFolderPlaceholder(QStringList texts) const;

    void setMainForm(FormMain* main_form);

#if defined(Q_OS_WIN)
    WindowsTaskbar* windowsTaskbar() const;
#endif

    void backupDatabaseSettings(bool backup_database,
                                bool backup_settings,
                                const QString& target_path,
                                const QString& backup_name);
    void restoreDatabaseSettings(bool restore_database,
                                 bool restore_settings,
                                 const QString& source_database_file_path = QString(),
                                 const QString& source_settings_file_path = QString());

    void showTrayIcon();
    void deleteTrayIcon();

    QStringList rawCliArgs() const;

    // Displays given simple message in tray icon bubble or OSD
    // or in message box if tray icon is disabled.
    void showGuiMessage(Notification::Event event,
                        const GuiMessage& msg,
                        GuiMessageDestination dest = {},
                        const QList<GuiAction>& actions = {},
                        QWidget* parent = nullptr);

    WebViewer* createWebView();
    bool isWayland() const;

    // Returns pointer to "GOD" application singleton.
    static Application* instance();

    // Custom debug/console log handler.
    static void performLogging(QtMsgType type, const QMessageLogContext& context, const QString& msg);

  public slots:
    void setupFont();
    void reloadCurrentSkin(bool replace_existing_qss);

    // Processes incoming message from another RSS Guard instance.
    void parseCmdArgumentsFromOtherInstance(const QString& message);
    void parseCmdArgumentsFromMyInstance(const QStringList& raw_cli_args, QString& custom_ua);

    void displayLog();
    void displayLogMessage(const QString& message);

  private slots:
    void loadMessageToFeedAndArticleList(Feed* feed, const Message& message);

  private:
    void setupWorkHorsePool();
    void determineFirstRuns();
    void eliminateFirstRuns();
    void initializeSplash();

  private:
    FeedReader* m_feedReader;
    QScopedPointer<ApplicationLifecycle> m_lifecycle;
    QScopedPointer<ApplicationLogManager> m_logManager;
    QScopedPointer<ApplicationPaths> m_paths;
    QScopedPointer<GuiNotificationCoordinator> m_guiNotifications;
    QScopedPointer<CommandLineController> m_commandLine;
    QScopedPointer<MemoryDiagnostics> m_memoryDiagnostics;
    QSharedPointer<ShortcutPriority> m_shortcutPriority;
    QScopedPointer<WindowDimming> m_windowDimming;

    // This read-write lock is used by application on its close.
    // Application locks this lock for WRITING.
    // This means that if application locks that lock, then
    // no other transaction-critical action can acquire lock
    // for reading and won't be executed, so no critical action
    // will be running when application quits
    //
    // EACH critical action locks this lock for READING.
    // Several actions can lock this lock for reading.
    // But of user decides to close the application (in other words,
    // tries to lock the lock for writing), then no other
    // action will be allowed to lock for reading.
    QScopedPointer<Mutex> m_updateFeedsLock;

    QList<QAction*> m_userActions;
    QScopedPointer<QSplashScreen> m_splashScreen;
    FormMain* m_mainForm;
    Settings* m_settings;
    WebFactory* m_webFactory;
    SystemFactory* m_system;
    SkinFactory* m_skins;
    Localization* m_localization;
    IconFactory* m_icons;
    DatabaseFactory* m_database;
    NotificationFactory* m_notifications;
    ToastNotificationsManager* m_toastNotifications;

#if QT_VERSION_MAJOR > 5
    QThreadPool* m_workHorsePool;
#endif

    bool m_firstRunEver;
    bool m_firstRunCurrentVersion;
#if defined(Q_OS_WIN)
    QScopedPointer<WindowsTaskbar> m_windowsTaskbar;
#endif
};

inline Application* Application::instance() {
  return static_cast<Application*>(QCoreApplication::instance());
}

#endif // APPLICATION_H
