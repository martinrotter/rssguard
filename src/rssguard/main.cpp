// For license of this file, see <project-root-folder>/LICENSE.md.

#include "core/feedsmodel.h"
#include "database/databasecleaner.h"
#include "definitions/definitions.h"
#include "gui/dialogs/formmain.h"
#include "gui/feedmessageviewer.h"
#include "gui/feedsview.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/memorydiagnostics.h"
#include "network-web/webfactory.h"
#include "services/abstract/label.h"

#if defined(ENABLE_MEDIAPLAYER_LIBMPV)
#include <clocale>
#endif

#if defined(Q_OS_WIN)
#if QT_VERSION_MAJOR == 5
#include <QtPlatformHeaders/QWindowsWindowFunctions>
#else
#include <QWindow>
#endif
#endif

#include <QCommandLineParser>
#include <QLoggingCategory>
#include <QNetworkAccessManager>
#include <QSettings>

#if QT_VERSION_MAJOR == 5
#include <QTextCodec>
#endif

void exception_handler() {
  try {
    throw;
  }
  catch (const ApplicationException& app_ex) {
    qCriticalNN << "Unhandled application exception:" << QUOTE_W_SPACE_DOT(app_ex.message());
  }
  catch (const std::exception& std_ex) {
    qCriticalNN << "Unhandled exception:" << QUOTE_W_SPACE_DOT(std_ex.what());
  }
  catch (...) {
    qCriticalNN << "Unhandled unknown exception.";
  }

  std::abort();
}

#if defined(RSSGUARD_PACKAGE_SMOKE_TEST)
void startPackageSmokeTest();
int rssguardMain(int argc, char* argv[]) {
#else
int main(int argc, char* argv[]) {
#endif
  /*
   * This is disabled because it has bad side effects - not working redirection etc.
   #if defined(Q_OS_WIN)
     // NOTE: Attaches console on Windows so that when RSS Guard is launched from console, stderr and stdout are visible.
     if (AttachConsole(ATTACH_PARENT_PROCESS)) {
     FILE* fp = nullptr;

     // Redirect stdout.
     if (freopen_s(&fp, "CONOUT$", "w", stdout) != 0) {
      fp = nullptr;
     }

     // Redirect stderr.
     if (freopen_s(&fp, "CONOUT$", "w", stderr) != 0) {
      fp = nullptr;
     }

     SetConsoleOutputCP(CP_UTF8);
     }
   #endif
   */

  qInstallMessageHandler(Application::performLogging);
  std::set_terminate(exception_handler);

  qSetMessagePattern(QSL("time=\"%{time process}\" type=\"%{type}\" -> %{if-category}[%{category}] "
                         "%{endif}%{message}"));

#if defined(WEB_ARTICLE_VIEWER_WEBENGINE)
  // Application defaults can be overridden by QT_LOGGING_CONF and QT_LOGGING_RULES.
  QLoggingCategory::setFilterRules(QSL("qt.webenginecontext=true\nqt.webengine.compositor=true"));
#endif

  // NOTE: https://github.com/martinrotter/rssguard/issues/1118
  // NOTE: https://bugreports.qt.io/browse/QTBUG-117612
  qputenv("QT_DISABLE_AUDIO_PREPARE", "1");

  // High DPI stuff.
#if QT_VERSION >= 0x050E00 // Qt >= 5.14.0
  auto high_dpi_existing_env = qgetenv("QT_ENABLE_HIGHDPI_SCALING");

  if (high_dpi_existing_env.isEmpty()) {
    qputenv("QT_ENABLE_HIGHDPI_SCALING", "1");
  }

#else
  qputenv("QT_AUTO_SCREEN_SCALE_FACTOR", "1");
#endif

#if QT_VERSION_MAJOR <= 5
  QApplication::setAttribute(Qt::ApplicationAttribute::AA_UseHighDpiPixmaps);
  QApplication::setAttribute(Qt::ApplicationAttribute::AA_EnableHighDpiScaling);
#endif

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
  QGuiApplication::setDesktopFileName(APP_REVERSE_NAME);
#endif

  QSettings::setDefaultFormat(QSettings::Format::IniFormat);
  QCoreApplication::setAttribute(Qt::ApplicationAttribute::AA_UseDesktopOpenGL, true);

  // We create our own "arguments" list as Qt strips something
  // sometimes out.
  char** const av = argv;
  QStringList raw_cli_args;

  raw_cli_args.reserve(argc);

  for (int a = 0; a < argc; a++) {
    raw_cli_args << QString::fromLocal8Bit(av[a]);
  }

#if QT_VERSION_MAJOR == 5
  QTextCodec::setCodecForLocale(QTextCodec::codecForName("UTF-8"));
#endif

  // Set some names.
  QCoreApplication::setApplicationName(QSL(APP_NAME));
  QCoreApplication::setApplicationVersion(QSL(APP_VERSION));
  QCoreApplication::setOrganizationDomain(QSL(APP_URL));

  qDebugNN << LOGSEC_CORE << "Starting" << NONQUOTE_W_SPACE_DOT(APP_LONG_NAME);
  qDebugNN << LOGSEC_CORE << "Current UTC date/time is"
           << NONQUOTE_W_SPACE_DOT(QDateTime::currentDateTimeUtc().toString(Qt::DateFormat::ISODate));

  // Instantiate base application object.
  Application application(QSL(APP_LOW_NAME) + QSL(APP_VERSION_MAJOR), argc, argv, raw_cli_args);

#if defined(ENABLE_MEDIAPLAYER_LIBMPV)
  qDebugNN << LOGSEC_CORE << "Setting locale for LC_NUMERIC to C as libmpv requires it.";
  std::setlocale(LC_NUMERIC, "C");
#endif

  qDebugNN << LOGSEC_CORE << "Instantiated class " << QUOTE_W_SPACE_DOT(application.metaObject()->className());

  // Check if another instance is running.
  if (application.isAlreadyRunning()) {
    qWarningNN << LOGSEC_CORE << "Another instance of the application is already running. Notifying it.";
    application.finishSplash();
    return EXIT_FAILURE;
  }

  if (DatabaseCleaner::automaticCleanupTiming() == DatabaseCleaner::Timing::OnStartup) {
    application.showSplashMessage(Application::tr("Cleaning up database..."));
    DatabaseCleaner::runAutomatically(DatabaseCleaner::Timing::OnStartup);
  }

  application.showSplashMessage(Application::tr("Registering application services..."));
  qApp->setFeedReader(new FeedReader(&application));

  // Register needed metatypes.
  qRegisterMetaType<QNetworkAccessManager::Operation>("QNetworkAccessManager::Operation");
  qRegisterMetaType<QList<Message> >("QList<Message>");
  qRegisterMetaType<QList<RootItem*> >("QList<RootItem*>");
  qRegisterMetaType<QList<Label*> >("QList<Label*>");
  qRegisterMetaType<Label*>("Label*");

  // Set window icon, particularly for Linux/Wayland.
  QGuiApplication::setWindowIcon(qApp->desktopAwareIcon());

  qApp->reactOnForeignNotifications();

#if defined(Q_OS_WIN)
#if QT_VERSION_MAJOR == 5
  QWindowsWindowFunctions::setHasBorderInFullScreenDefault(true);

  // NOTE: https://github.com/martinrotter/rssguard/issues/953 for Qt 5.
  QWindowsWindowFunctions::setWindowActivationBehavior(QWindowsWindowFunctions::AlwaysActivateWindow);
#endif
#endif

  application.showSplashMessage(Application::tr("Creating the main window..."));

  FormMain main_window;

#if defined(Q_OS_WIN) && defined(WEB_ARTICLE_VIEWER_WEBENGINE)

  if (!qApp->cmdParser()->isSet(QSL(CLI_FORCETEXT_LONG))) {
    application.showSplashMessage(Application::tr("Spinning up QtWebEngine-based browser..."));

    // Initialize the WebEngine compositor while the splash screen still covers the main window.
    main_window.tabWidget()->feedMessageViewer()->warmUpBrowser();
  }

#endif

  application.showSplashMessage(Application::tr("Loading shortcuts..."));
  qApp->loadDynamicShortcuts();
  qApp->hideOrShowMainForm();

  application.showSplashMessage(Application::tr("Loading accounts and article filters..."));
  qApp->feedReader()->loadSavedMessageFilters();
  qApp->feedReader()->feedsModel()->loadActivatedServiceAccounts();

#if defined(WEB_ARTICLE_VIEWER_WEBENGINE)
  application.showSplashMessage(Application::tr("Configuring network services..."));
  qApp->web()->generatePacAndStartServer(qApp->feedReader()->feedsModel()->serviceRoots());
#endif

  application.showSplashMessage(Application::tr("Starting the notification area icon..."));
  qApp->showTrayIcon();

  main_window.tabWidget()->feedMessageViewer()->respondToMainWindowResizes();
  main_window.tabWidget()->feedMessageViewer()->feedsView()->loadAllExpandStates();
  main_window.tabWidget()->feedMessageViewer()->feedsView()->restoreLastSelectedItem();

  qApp
  ->parseCmdArgumentsFromOtherInstance(qApp->cmdParser()->positionalArguments().join(QSL(ARGUMENTS_LIST_SEPARATOR)));

  application.finishSplash(&main_window);
  MemoryDiagnostics::requestSnapshot(QSL("application-ready"));

#if defined(RSSGUARD_PACKAGE_SMOKE_TEST)
  startPackageSmokeTest();
#endif

  return Application::exec();
}
