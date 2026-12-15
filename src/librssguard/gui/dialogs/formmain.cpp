// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/dialogs/formmain.h"

#include "definitions/definitions.h"
#include "definitions/globals.h"
#include "dynamic-shortcuts/shortcutpriority.h"
#include "gui/actionmetadata.h"
#include "gui/commandpalette.h"
#include "gui/dialogs/formabout.h"
#include "gui/dialogs/formaddaccount.h"
#include "gui/dialogs/formbackupdatabasesettings.h"
#include "gui/dialogs/formdatabasecleanup.h"
#include "gui/dialogs/formrestoredatabasesettings.h"
#include "gui/dialogs/formsettings.h"
#include "gui/dialogs/formupdate.h"
#include "gui/feedmessageviewer.h"
#include "gui/feedsview.h"
#include "gui/guiutilities.h"
#include "gui/messagepreviewer.h"
#include "gui/messagesview.h"
#include "gui/reusable/searchlineedit.h"
#include "gui/tabbar.h"
#include "gui/toolbars/feedstoolbar.h"
#include "gui/toolbars/messagestoolbar.h"
#include "gui/toolbars/statusbar.h"
#include "gui/tray/trayicon.h"
#include "gui/webbrowser.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/iconfactory.h"
#include "miscellaneous/mutex.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "miscellaneous/thread.h"
#include "network-web/cookiejar.h"
#include "network-web/webfactory.h"
#include "services/abstract/recyclebin.h"
#include "services/abstract/serviceroot.h"

#include <QClipboard>
#include <QCloseEvent>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QRect>
#include <QScopedPointer>
#include <QTimer>
#include <QToolButton>
#include <QWidgetAction>

#if QT_VERSION >= 0x050E00 // Qt >= 5.14.0
#include <QScreen>
#else
#include <QDesktopWidget>
#endif

#include <QWindow>

#if defined(Q_OS_WIN)
#include "miscellaneous/windowstaskbar.h"

#include <ShObjIdl.h>
#endif

namespace {
  void clearAccountMenu(QMenu* menu) {
    menu->clear();

    // Each generated submenu owns its menu action, so clear() only detaches it.
    for (auto* submenu : menu->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly)) {
      delete submenu;
    }
  }
} // namespace

FormMain::FormMain(QWidget* parent, Qt::WindowFlags f)
  : QMainWindow(parent, f), m_ui(new Ui::FormMain), m_statusBar(nullptr) {
  qDebugNN << LOGSEC_GUI << "Creating main application form in thread:" << QUOTE_W_SPACE_DOT(getThreadID());
  // setAttribute(Qt::WA_WindowPropagation, true);
  m_ui->setupUi(this);
  setupCommandMetadata();
  qApp->setMainForm(this);

  setWindowIcon(qApp->desktopAwareIcon());
  setWindowTitle(QSL(APP_LONG_NAME));

  QMenu* main_menu = new QMenu(tr("Main menu"), this);

  main_menu->addMenu(m_ui->m_menuFile);
  main_menu->addMenu(m_ui->m_menuView);
  main_menu->addMenu(m_ui->m_menuAccounts);
  main_menu->addMenu(m_ui->m_menuFeeds);
  main_menu->addMenu(m_ui->m_menuMessages);
  main_menu->addMenu(m_ui->m_menuTabs);
  main_menu->addMenu(m_ui->m_menuTools);
  main_menu->addMenu(m_ui->m_menuHelp);

#if defined(NO_UPDATE_CHECK)
  m_ui->m_actionCheckForUpdates->setVisible(false);
#endif

  QToolButton* btn_main_menu = new QToolButton(this);

  btn_main_menu->setToolTip(tr("Open main menu"));
  btn_main_menu->setMenu(main_menu);
  btn_main_menu->setPopupMode(QToolButton::ToolButtonPopupMode::InstantPopup);
  btn_main_menu->setIcon(qApp->icons()->fromTheme(QSL("go-home")));

  m_actionToolbarMainMenu = new QWidgetAction(this);
  m_actionToolbarMainMenu->setDefaultWidget(btn_main_menu);
  m_actionToolbarMainMenu->setIcon(qApp->icons()->fromTheme(QSL("go-home")));
  m_actionToolbarMainMenu->setText(tr("Open &main menu"));
  m_actionToolbarMainMenu->setObjectName("m_actionToolbarMainMenu");
  m_actionToolbarMainMenu->setShortcut(QKeySequence(QSL("F10")));

  connect(m_actionToolbarMainMenu, &QWidgetAction::triggered, this, [this]() {
    qobject_cast<QToolButton*>(m_actionToolbarMainMenu->defaultWidget())->menu()->exec();
  });

  setStatusBar(m_statusBar = new StatusBar(this));
  addActions(qApp->userAndExtraActions());

#if defined(Q_OS_MACOS)
  m_ui->m_actionSwitchMainMenu->setVisible(false);
  m_ui->m_actionFullscreen->setVisible(false);
#endif

  // Prepare tabs.
  tabWidget()->feedMessageViewer()->feedsToolBar()->loadSavedActions();
  tabWidget()->feedMessageViewer()->messagesToolBar()->loadSavedActions();

  // Establish connections.
  m_commandPalette.reset(new CommandPalette(*this, *m_ui->m_actionCommandPalette));
  createConnections();
  updateMessageButtonsAvailability();
  updateFeedButtonsAvailability();
  updateTabsButtonsAvailability(tabWidget()->currentIndex());

  // Setup some appearance of the window.
  setupIcons();
  loadSize();
  m_statusBar->loadSavedActions();
}

FormMain::~FormMain() {
  // Child hide events can arrive after m_ui has been destroyed.
  disconnect(tabWidget()->feedMessageViewer()->messagesBrowser(), &MessagePreviewer::webBrowserChanged, this, nullptr);

  qApp->deactivateShortcutPriority();
  qDebugNN << LOGSEC_GUI << "Destroying FormMain instance.";
}

TrayIconMenu* FormMain::trayMenu() {
  // Setup menu for tray icon.
  auto* tray_menu = new TrayIconMenu(QSL(APP_NAME), this);

  // Add needed items to the menu.
  tray_menu->addAction(m_ui->m_actionUpdateAllItems);
  tray_menu->addAction(m_ui->m_actionPauseFeedFetching);
  tray_menu->addAction(m_ui->m_actionMarkAllItemsRead);
  tray_menu->addSeparator();

  tray_menu->addAction(m_ui->m_actionSwitchMainWindow);
  tray_menu->addAction(m_ui->m_actionSettings);
  tray_menu->addAction(m_ui->m_actionQuit);

  qDebugNN << LOGSEC_GUI << "Creating tray icon menu.";

  return tray_menu;
}

TabWidget* FormMain::tabWidget() const {
  return m_ui->m_tabWidget;
}

StatusBar* FormMain::statusBar() const {
  return m_statusBar;
}

void FormMain::showDbCleanupAssistant() {
  if (qApp->feedUpdateLock()->tryLock()) {
    FormDatabaseCleanup form(this);

    form.exec();

    // Reload needed stuff.
    qApp->feedUpdateLock()->unlock();
    qApp->feedReader()->feedsModel()->informAboutDatabaseCleanup();
    qApp->feedReader()->feedsModel()->reloadCountsOfWholeModel();

    tabWidget()
    ->feedMessageViewer()
    ->messagesView()
    ->reactOnExternalDataChange(nullptr, FeedsModel::ExternalDataChange::DatabaseCleaned);
  }
  else {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot cleanup database"),
                          tr("Cannot cleanup database, because another critical action is running."),
                          QSystemTrayIcon::MessageIcon::Warning});
  }
}

QList<QAction*> FormMain::allActions() const {
  QList<QAction*> actions;

  // Add basic actions.
  actions << m_ui->m_actionSettings;
  actions << m_ui->m_actionCommandPalette;
  actions << m_ui->m_actionRestoreDatabaseSettings;
  actions << m_ui->m_actionBackupDatabaseSettings;
  actions << m_ui->m_actionQuit;

#if !defined(Q_OS_MACOS)
  actions << m_ui->m_actionFullscreen;
  actions << m_ui->m_actionSwitchMainMenu;
#endif

  actions << m_ui->m_actionAboutGuard;
  actions << m_ui->m_actionSwitchFeedsList;
  actions << m_ui->m_actionSwitchMainWindow;

  actions << m_ui->m_actionSwitchToolBars;
  actions << m_ui->m_actionSwitchListHeaders;
  actions << m_ui->m_actionSwitchMessageViewerToolbars;
  actions << m_ui->m_actionSwitchStatusBar;
  actions << m_ui->m_actionSwitchMessageListOrientation;
  actions << m_ui->m_actionTabsNext;
  actions << m_ui->m_actionTabsPrevious;
  actions << m_ui->m_actionSendMessageViaEmail;
  actions << m_ui->m_actionOpenSelectedSourceArticlesExternally;
  actions << m_ui->m_actionOpenSelectedMessagesInternally;
  actions << m_ui->m_actionGoToMotherFeed;
  actions << m_ui->m_actionOpenHomepageOfSelectedArticleFeed;
  actions << m_ui->m_actionFetchFullSelectedArticles;
  actions << m_ui->m_actionEditFeedOfSelectedArticle;
  actions << m_ui->m_actionPlaySelectedArticlesInMediaPlayer;
  actions << m_ui->m_actionAlternateColorsInLists;
  actions << m_ui->m_actionPauseFeedFetching;
  actions << m_ui->m_actionMessagePreviewEnabled;
  actions << m_ui->m_actionEnableDisableFeeds;
  actions << m_ui->m_actionMarkAllItemsRead;
  actions << m_ui->m_actionToggleArticlesReadUnread;
  actions << m_ui->m_actionMarkSelectedItemsAsRead;
  actions << m_ui->m_actionMarkSelectedItemsAsUnread;
  actions << m_ui->m_actionClearSelectedItems;
  actions << m_ui->m_actionPurgeSelectedItems;
  actions << m_ui->m_actionClearAllItems;
  actions << m_ui->m_actionSortFeedsAlphabetically;
  actions << m_ui->m_actionShowTreeBranches;
  actions << m_ui->m_actionAutoExpandItemsWhenSelected;
  actions << m_ui->m_actionLoadAllArticles;
  actions << m_ui->m_actionMarkArticlesAboveRead;
  actions << m_ui->m_actionMarkArticlesBelowRead;
  actions << m_ui->m_actionMarkArticlesAboveUnread;
  actions << m_ui->m_actionMarkArticlesBelowUnread;
  actions << m_ui->m_actionMarkSelectedMessagesAsRead;
  actions << m_ui->m_actionMarkSelectedMessagesAsUnread;
  actions << m_ui->m_actionSwitchImportanceOfSelectedMessages;
  actions << m_ui->m_actionDeleteSelectedMessages;
  actions << m_ui->m_actionUpdateAllItems;
  actions << m_ui->m_actionUpdateSelectedItems;
  actions << m_ui->m_actionUpdateSelectedItemsWithCustomTimers;
  actions << m_ui->m_actionStopRunningItemsUpdate;
  actions << m_ui->m_actionEditSelectedItem;
  actions << m_ui->m_actionEditChildFeeds;
  actions << m_ui->m_actionEditChildFeedsRecursive;
  actions << m_ui->m_actionCopyUrlSelectedFeed;
  actions << m_ui->m_actionCopyDataOfSelectedArticles;
  actions << m_ui->m_actionCopyDataOfSelectedArticlesWithoutDialog;
  actions << m_ui->m_actionFocusSearchFeeds;
  actions << m_ui->m_actionFocusSearchArticles;
  actions << m_ui->m_actionClearSearchFeeds;
  actions << m_ui->m_actionClearSearchArticles;
  actions << m_ui->m_actionFocusFeedList;
  actions << m_ui->m_actionFocusArticleList;
  actions << m_ui->m_actionFocusArticlePreview;
  actions << m_ui->m_actionDeleteSelectedItem;
  actions << m_ui->m_actionServiceAdd;
  actions << m_ui->m_actionServiceEdit;
  actions << m_ui->m_actionServiceDelete;
  actions << m_ui->m_actionCleanupDatabase;
  actions << m_ui->m_actionAddFeedIntoSelectedItem;
  actions << m_ui->m_actionFeedMoveUp;
  actions << m_ui->m_actionFeedMoveDown;
  actions << m_ui->m_actionFeedMoveTop;
  actions << m_ui->m_actionFeedMoveBottom;
  actions << m_ui->m_actionAddCategoryIntoSelectedItem;
  actions << m_ui->m_actionSelectNextItem;
  actions << m_ui->m_actionSelectPreviousItem;
  actions << m_ui->m_actionSelectNextMessage;
  actions << m_ui->m_actionSelectPreviousMessage;
  actions << m_ui->m_actionSelectNextUnreadMessage;
  actions << m_ui->m_actionExpandCollapseItem;
  actions << m_ui->m_actionExpandCollapseItemRecursively;
  actions << m_ui->m_actionMessageFilters;
  actions << m_ui->m_actionEmptyAllRecycleBins;
  actions << m_ui->m_actionRestoreAllRecycleBins;
  actions << m_ui->m_actionTabsCloseCurrent;
  actions << m_ui->m_actionTabsCloseAll;
  actions << m_ui->m_actionTabsNewBrowser;
  actions << m_ui->m_actionCleanupWebCache;
  actions << m_ui->m_actionTabsCloseAllExceptCurrent;
  actions << m_ui->m_actionBrowserScrollUp;
  actions << m_ui->m_actionBrowserScrollDown;
  actions << m_actionToolbarMainMenu;

  return actions;
}

void FormMain::resolveCommandPaletteShortcut(const QList<QAction*>& actions) {
  auto* opener = m_ui->m_actionCommandPalette;

  if (qApp->settings()->contains(GROUP(Keyboard), opener->objectName())) {
    return;
  }

  const QKeySequence shortcut = opener->shortcut();

  for (const auto* action : actions) {
    if (action != nullptr && action != opener && ShortcutPriority::sequencesConflict(shortcut, action->shortcut())) {
      opener->setShortcut(QKeySequence());
      break;
    }
  }
}

void FormMain::setupCommandMetadata() {
  using Category = ActionCategory;
  using Scope = ActionScope;
  const auto tag = [](QAction* action,
                      Category category,
                      Scope scope,
                      const QStringList& keywords = {},
                      const QString& title = {},
                      ActionTone tone = ActionTone::Normal) {
    ActionMetadata::set(*action, {{}, title, keywords, category, scope, tone});
  };

  tag(m_ui->m_actionSettings, Category::Tools, Scope::Application, {tr("preferences"), tr("options")});
  tag(m_ui->m_actionUpdateAllItems,
      Category::Feeds,
      Scope::Application,
      {tr("refresh"), tr("update")},
      tr("Fetch all feeds"));
  tag(m_ui->m_actionUpdateSelectedItems,
      Category::Feeds,
      Scope::FeedSelection,
      {tr("refresh"), tr("update")},
      tr("Fetch selected feeds"));
  tag(m_ui->m_actionStopRunningItemsUpdate, Category::Feeds, Scope::Application, {tr("cancel update")});
  tag(m_ui->m_actionPauseFeedFetching, Category::Feeds, Scope::Application, {tr("pause updates")});
  tag(m_ui->m_actionAddFeedIntoSelectedItem, Category::Feeds, Scope::FeedSelection, {tr("subscribe")});
  tag(m_ui->m_actionServiceAdd, Category::Accounts, Scope::Application, {tr("new account")});
  tag(m_ui->m_actionFocusSearchArticles, Category::Articles, Scope::Application, {tr("find articles"), tr("filter")});
  tag(m_ui->m_actionFocusSearchFeeds, Category::Feeds, Scope::Application, {tr("find feeds"), tr("filter")});
  tag(m_ui->m_actionMarkSelectedMessagesAsRead,
      Category::Articles,
      Scope::ArticleSelection,
      {},
      tr("Mark selected articles as read"));
  tag(m_ui->m_actionMarkSelectedMessagesAsUnread,
      Category::Articles,
      Scope::ArticleSelection,
      {},
      tr("Mark selected articles as unread"));

  for (auto* action : {m_ui->m_actionEditSelectedItem,
                       m_ui->m_actionMarkSelectedItemsAsRead,
                       m_ui->m_actionMarkSelectedItemsAsUnread,
                       m_ui->m_actionCopyUrlSelectedFeed,
                       m_ui->m_actionAddCategoryIntoSelectedItem,
                       m_ui->m_actionEnableDisableFeeds,
                       m_ui->m_actionEditChildFeeds,
                       m_ui->m_actionEditChildFeedsRecursive,
                       m_ui->m_actionUpdateSelectedItemsWithCustomTimers}) {
    tag(action, Category::Feeds, Scope::FeedSelection);
  }

  for (auto* action : {m_ui->m_actionToggleArticlesReadUnread,
                       m_ui->m_actionSwitchImportanceOfSelectedMessages,
                       m_ui->m_actionOpenSelectedSourceArticlesExternally,
                       m_ui->m_actionOpenSelectedMessagesInternally,
                       m_ui->m_actionCopyDataOfSelectedArticles,
                       m_ui->m_actionCopyDataOfSelectedArticlesWithoutDialog,
                       m_ui->m_actionEditFeedOfSelectedArticle,
                       m_ui->m_actionFetchFullSelectedArticles,
                       m_ui->m_actionRestoreSelectedMessages,
                       m_ui->m_actionPlaySelectedArticlesInMediaPlayer}) {
    tag(action, Category::Articles, Scope::ArticleSelection);
  }

  for (auto* action : {m_ui->m_actionSwitchFeedsList,
                       m_ui->m_actionSwitchToolBars,
                       m_ui->m_actionSwitchListHeaders,
                       m_ui->m_actionSwitchStatusBar,
                       m_ui->m_actionMessagePreviewEnabled,
                       m_ui->m_actionSwitchMessageListOrientation,
                       m_ui->m_actionFullscreen}) {
    tag(action, Category::View, Scope::Application);
  }

  for (auto* action : {m_ui->m_actionTabsNext,
                       m_ui->m_actionTabsPrevious,
                       m_ui->m_actionTabsCloseCurrent,
                       m_ui->m_actionTabsCloseAllExceptCurrent,
                       m_ui->m_actionTabsCloseAll}) {
    tag(action, Category::Tabs, Scope::CurrentTab);
  }

  tag(m_ui->m_actionTabsNewBrowser, Category::Browser, Scope::Application, {tr("new tab")});
  tag(m_ui->m_actionBrowserScrollUp, Category::Browser, Scope::CurrentTab);
  tag(m_ui->m_actionBrowserScrollDown, Category::Browser, Scope::CurrentTab);

  tag(m_ui->m_actionDeleteSelectedMessages,
      Category::Articles,
      Scope::ArticleSelection,
      {},
      {},
      ActionTone::Destructive);
  tag(m_ui->m_actionServiceDelete, Category::Accounts, Scope::FeedSelection, {}, {}, ActionTone::Destructive);

  for (auto* action :
       {m_ui->m_actionDeleteSelectedItem, m_ui->m_actionClearSelectedItems, m_ui->m_actionPurgeSelectedItems}) {
    tag(action, Category::Feeds, Scope::FeedSelection, {}, {}, ActionTone::Destructive);
  }

  for (auto* action : {m_ui->m_actionClearAllItems, m_ui->m_actionEmptyAllRecycleBins}) {
    tag(action, Category::Feeds, Scope::Application, {}, {}, ActionTone::Destructive);
  }
}

#if defined(Q_OS_WIN)
QList<QAction*> FormMain::taskbarThumbnailActions() const {
  return {m_ui->m_actionPauseFeedFetching, m_ui->m_actionUpdateAllItems, m_ui->m_actionSettings};
}
#endif

void FormMain::switchFullscreenMode() {
  if (!isFullScreen()) {
    qApp->settings()->setValue(GROUP(GUI), GUI::IsMainWindowMaximizedBeforeFullscreen, isMaximized());
    showFullScreen();
  }
  else {
    if (qApp->settings()->value(GROUP(GUI), SETTING(GUI::IsMainWindowMaximizedBeforeFullscreen)).toBool()) {
      setWindowState((windowState() & ~Qt::WindowFullScreen) | Qt::WindowMaximized);
    }
    else {
      showNormal();
    }
  }
}

void FormMain::updateAddItemMenu() {
  clearAccountMenu(m_ui->m_menuAddItem);

  auto srts = qApp->feedReader()->feedsModel()->serviceRoots();

  for (ServiceRoot* activated_root : std::as_const(srts)) {
    QMenu* root_menu = new QMenu(activated_root->title(), m_ui->m_menuAddItem);

    root_menu->setIcon(activated_root->icon());
    root_menu->setToolTip(activated_root->description());
    const auto specific_root_actions = activated_root->addItemMenu();
    root_menu->addActions(createAccountAddActions(*activated_root, *root_menu));

    if (!specific_root_actions.isEmpty()) {
      if (!root_menu->isEmpty()) {
        root_menu->addSeparator();
      }

      root_menu->addActions(specific_root_actions);
    }

    m_ui->m_menuAddItem->addMenu(root_menu);
  }

  if (!m_ui->m_menuAddItem->isEmpty()) {
    m_ui->m_menuAddItem->addSeparator();
    m_ui->m_menuAddItem->addAction(m_ui->m_actionAddCategoryIntoSelectedItem);
    m_ui->m_menuAddItem->addAction(m_ui->m_actionAddFeedIntoSelectedItem);
  }
  else {
    m_ui->m_menuAddItem->addAction(m_ui->m_actionNoAccounts);
  }
}

QList<QAction*> FormMain::createAccountAddActions(ServiceRoot& account, QObject& owner) {
  QList<QAction*> actions;

  if (account.supportsCategoryAdding()) {
    auto* action = new QAction(qApp->icons()->fromTheme(QSL("folder")), tr("Add new folder"), &owner);
    ActionMetadata::set(*action,
                        {QSL("add-folder"),
                         tr("Add folder"),
                         {tr("create category")},
                         ActionCategory::Feeds,
                         ActionScope::Account});
    connect(action, &QAction::triggered, &account, [root = &account]() {
      root->addNewCategory(root);
    });
    actions.append(action);
  }

  if (account.supportsFeedAdding()) {
    auto* action = new QAction(qApp->icons()->fromTheme(QSL("application-rss+xml")), tr("Add new feed"), &owner);
    ActionMetadata::set(*action,
                        {QSL("add-feed"),
                         tr("Add feed"),
                         {tr("subscribe")},
                         ActionCategory::Feeds,
                         ActionScope::Account});
    connect(action, &QAction::triggered, &account, [root = &account]() {
      root->addNewFeed(root, QGuiApplication::clipboard()->text(QClipboard::Mode::Clipboard));
    });
    actions.append(action);
  }

  return actions;
}

void FormMain::updateRecycleBinMenu() {
  clearAccountMenu(m_ui->m_menuRecycleBin);

  auto srts = qApp->feedReader()->feedsModel()->serviceRoots();

  for (ServiceRoot* activated_root : std::as_const(srts)) {
    QMenu* root_menu = new QMenu(activated_root->title(), m_ui->m_menuRecycleBin);

    root_menu->setIcon(activated_root->icon());
    root_menu->setToolTip(activated_root->description());
    RecycleBin* bin = activated_root->recycleBin();
    QList<QAction*> context_menu;

    if (bin == nullptr) {
      QAction* no_action = root_menu->addAction(qApp->icons()->fromTheme(QSL("dialog-error")), tr("No recycle bin"));

      no_action->setEnabled(false);
    }
    else if ((context_menu = activated_root->feedContextActions({bin}, nullptr, *root_menu)).isEmpty()) {
      QAction* no_action =
        root_menu->addAction(qApp->icons()->fromTheme(QSL("dialog-error")), tr("No actions possible"));

      no_action->setEnabled(false);
    }
    else {
      root_menu->addActions(context_menu);
    }

    m_ui->m_menuRecycleBin->addMenu(root_menu);
  }

  if (!m_ui->m_menuRecycleBin->isEmpty()) {
    m_ui->m_menuRecycleBin->addSeparator();
  }

  m_ui->m_menuRecycleBin->addAction(m_ui->m_actionRestoreAllRecycleBins);
  m_ui->m_menuRecycleBin->addAction(m_ui->m_actionEmptyAllRecycleBins);
}

void FormMain::updateAccountsMenu() {
  clearAccountMenu(m_ui->m_menuAccounts);

  auto srts = qApp->feedReader()->feedsModel()->serviceRoots();

  for (ServiceRoot* activated_root : std::as_const(srts)) {
    QMenu* root_menu = new QMenu(activated_root->title(), m_ui->m_menuAccounts);

    root_menu->setIcon(activated_root->icon());
    root_menu->setToolTip(activated_root->description());
    QList<QAction*> root_actions = activated_root->serviceMenu();

    if (root_actions.isEmpty()) {
      QAction* no_action =
        root_menu->addAction(qApp->icons()->fromTheme(QSL("dialog-error")), tr("No possible actions"));

      no_action->setEnabled(false);
    }
    else {
      root_menu->addActions(root_actions);
    }

    m_ui->m_menuAccounts->addMenu(root_menu);
  }

  if (!m_ui->m_menuAccounts->actions().isEmpty()) {
    m_ui->m_menuAccounts->addSeparator();
  }

  m_ui->m_menuAccounts->addAction(m_ui->m_actionServiceAdd);
  m_ui->m_menuAccounts->addAction(m_ui->m_actionServiceEdit);
  m_ui->m_menuAccounts->addAction(m_ui->m_actionServiceDelete);
}

void FormMain::updateTabsButtonsAvailability(int index) {
  const bool valid_tab = index >= 0 && index < tabWidget()->count();
  TabContent* tab_content = valid_tab ? tabWidget()->widget(index) : nullptr;

  m_ui->m_actionTabsCloseCurrent->setEnabled(valid_tab &&
                                             tabWidget()->tabBar()->tabType(index) == TabBar::TabType::Closable);
  WebBrowser* browser = tab_content != nullptr ? tab_content->webBrowser() : nullptr;
  const bool can_scroll = browser != nullptr && browser->isVisible() && browser->isVisibleTo(tab_content);
  m_ui->m_actionBrowserScrollUp->setEnabled(can_scroll);
  m_ui->m_actionBrowserScrollDown->setEnabled(can_scroll);
}

void FormMain::onFeedUpdatesFinished(const FeedDownloadResults& results) {
  Q_UNUSED(results)

  m_feedUpdatesStopRequested = false;
  statusBar()->clearProgressFeeds();
  tabWidget()
  ->feedMessageViewer()
  ->messagesView()
  ->reactOnExternalDataChange(nullptr, FeedsModel::ExternalDataChange::FeedFetchFinished);
}

void FormMain::onFeedUpdatesStarted() {
  m_feedUpdatesStopRequested = false;
  m_ui->m_actionStopRunningItemsUpdate->setEnabled(true);
  statusBar()->showProgressFeeds(-1, tr("Fetching common data"));
}

void FormMain::onFeedUpdatesStopRequested() {
  m_feedUpdatesStopRequested = true;
  statusBar()->showProgressFeeds(-1, tr("Stopping feed fetching"));
}

void FormMain::onFeedUpdatesProgress(const Feed* feed, int current, int total) {
  if (m_feedUpdatesStopRequested) {
    return;
  }

  statusBar()->showProgressFeeds(int((current * 100.0) / total), feed->sanitizedTitle());
}

void FormMain::updateMessageButtonsAvailability() {
  const auto* messages_view = tabWidget()->feedMessageViewer()->messagesView();
  const auto selected_rows = messages_view->selectionModel()->selectedRows();
  const bool one_message_selected = selected_rows.size() == 1;
  const bool atleast_one_message_selected = !selected_rows.isEmpty();
  const RootItem* selected_feed_item = tabWidget()->feedMessageViewer()->feedsView()->selectedItem();
  const bool one_feed_selected = selected_feed_item != nullptr && selected_feed_item->kind() == RootItem::Kind::Feed;

  const auto* messages_model = messages_view->sourceModel();
  bool can_delete = false;
  bool can_restore = false;

  for (const auto& row : selected_rows) {
    const auto source_row = messages_view->model()->mapToSource(row);
    can_delete = can_delete || messages_model->canDeleteMessage(source_row);
    can_restore = can_restore || messages_model->canRestoreMessage(source_row);

    if (can_delete && can_restore) {
      break;
    }
  }

  m_ui->m_actionMarkArticlesBelowUnread->setEnabled(one_message_selected);
  m_ui->m_actionMarkArticlesAboveUnread->setEnabled(one_message_selected);
  m_ui->m_actionMarkArticlesBelowRead->setEnabled(one_message_selected);
  m_ui->m_actionMarkArticlesAboveRead->setEnabled(one_message_selected);
  m_ui->m_actionDeleteSelectedMessages->setEnabled(can_delete);
  m_ui->m_actionRestoreSelectedMessages->setEnabled(can_restore);
  m_ui->m_actionMarkSelectedMessagesAsRead->setEnabled(atleast_one_message_selected);
  m_ui->m_actionMarkSelectedMessagesAsUnread->setEnabled(atleast_one_message_selected);
  m_ui->m_actionToggleArticlesReadUnread->setEnabled(atleast_one_message_selected);

#if !defined(ENABLE_MEDIAPLAYER)
  m_ui->m_actionPlaySelectedArticlesInMediaPlayer->setText(tr("Play in media player") + QSL(" ") +
                                                           tr("(not supported)"));
  m_ui->m_actionPlaySelectedArticlesInMediaPlayer->setEnabled(false);
#else
  m_ui->m_actionPlaySelectedArticlesInMediaPlayer->setEnabled(one_message_selected);
#endif

  m_ui->m_actionOpenSelectedMessagesInternally->setEnabled(one_message_selected);
  m_ui->m_actionFetchFullSelectedArticles->setEnabled(atleast_one_message_selected);
  m_ui->m_actionOpenSelectedSourceArticlesExternally->setEnabled(atleast_one_message_selected);
  m_ui->m_actionGoToMotherFeed->setEnabled(one_message_selected);
  m_ui->m_actionOpenHomepageOfSelectedArticleFeed->setEnabled(atleast_one_message_selected || one_feed_selected);
  m_ui->m_actionEditFeedOfSelectedArticle->setEnabled(one_message_selected);
  m_ui->m_actionCopyDataOfSelectedArticles->setEnabled(atleast_one_message_selected);
  m_ui->m_actionCopyDataOfSelectedArticlesWithoutDialog->setEnabled(atleast_one_message_selected);
  m_ui->m_actionSendMessageViaEmail->setEnabled(one_message_selected);
  m_ui->m_actionSwitchImportanceOfSelectedMessages->setEnabled(atleast_one_message_selected);
}

void FormMain::updateFeedButtonsAvailability() {
  const bool is_update_running = qApp->feedReader()->isFeedUpdateRunning();
  const bool critical_action_running = qApp->feedUpdateLock()->isLocked();
  const RootItem* selected_item = tabWidget()->feedMessageViewer()->feedsView()->selectedItem();
  const bool anything_selected = selected_item != nullptr;
  const bool feed_selected = anything_selected && selected_item->kind() == RootItem::Kind::Feed;
  const bool category_selected = anything_selected && selected_item->kind() == RootItem::Kind::Category;
  const bool service_selected = anything_selected && selected_item->kind() == RootItem::Kind::ServiceRoot;
  const bool manual_feed_sort = !m_ui->m_actionSortFeedsAlphabetically->isChecked();
  const bool atleast_one_message_selected =
    !tabWidget()->feedMessageViewer()->messagesView()->selectionModel()->selectedRows().isEmpty();

  m_ui->m_actionRearrangeFeeds->setEnabled(manual_feed_sort && (service_selected || category_selected));
  m_ui->m_actionRearrangeCategories->setEnabled(manual_feed_sort && (service_selected || category_selected));
  m_ui->m_actionStopRunningItemsUpdate->setEnabled(is_update_running);
  m_ui->m_actionBackupDatabaseSettings->setEnabled(!critical_action_running);
  m_ui->m_actionCleanupDatabase->setEnabled(!critical_action_running);
  m_ui->m_actionClearSelectedItems->setEnabled(anything_selected);
  m_ui->m_actionEnableDisableFeeds->setEnabled(!critical_action_running &&
                                               (feed_selected || category_selected || service_selected));
  m_ui->m_actionPurgeSelectedItems->setEnabled(feed_selected || category_selected || service_selected);
  m_ui->m_actionDeleteSelectedItem->setEnabled(!critical_action_running && anything_selected);
  m_ui->m_actionEditSelectedItem->setEnabled(!critical_action_running && anything_selected);
  m_ui->m_actionOpenHomepageOfSelectedArticleFeed->setEnabled(atleast_one_message_selected || feed_selected);
  m_ui->m_actionEditChildFeeds->setEnabled(!critical_action_running && (service_selected || category_selected));
  m_ui->m_actionEditChildFeedsRecursive->setEnabled(!critical_action_running &&
                                                    (service_selected || category_selected));
  m_ui->m_actionCopyUrlSelectedFeed->setEnabled(service_selected || feed_selected || category_selected);
  m_ui->m_actionMarkSelectedItemsAsRead->setEnabled(anything_selected);
  m_ui->m_actionMarkSelectedItemsAsUnread->setEnabled(anything_selected);
  m_ui->m_actionUpdateAllItems->setEnabled(!critical_action_running);
  m_ui->m_actionUpdateSelectedItemsWithCustomTimers->setEnabled(!critical_action_running);
  m_ui->m_actionUpdateSelectedItems->setEnabled(!critical_action_running &&
                                                (feed_selected || category_selected || service_selected));
  m_ui->m_actionExpandCollapseItem->setEnabled(category_selected || service_selected);
  m_ui->m_actionExpandCollapseItemRecursively->setEnabled(category_selected || service_selected);
  m_ui->m_actionServiceDelete->setEnabled(service_selected);
  m_ui->m_actionServiceEdit->setEnabled(service_selected);
  m_ui->m_actionLoadAllArticles->setEnabled(anything_selected);
  m_ui->m_actionAddFeedIntoSelectedItem->setEnabled(anything_selected);
  m_ui->m_actionAddCategoryIntoSelectedItem->setEnabled(anything_selected);
  m_ui->m_menuAddItem->setEnabled(!critical_action_running);
  m_ui->m_menuAccounts->setEnabled(!critical_action_running);
  m_ui->m_menuRecycleBin->setEnabled(!critical_action_running);

  m_ui->m_actionFeedMoveUp->setEnabled(manual_feed_sort && (feed_selected || category_selected || service_selected));
  m_ui->m_actionFeedMoveDown->setEnabled(manual_feed_sort && (feed_selected || category_selected || service_selected));
  m_ui->m_actionFeedMoveTop->setEnabled(manual_feed_sort && (feed_selected || category_selected || service_selected));
  m_ui->m_actionFeedMoveBottom->setEnabled(manual_feed_sort &&
                                           (feed_selected || category_selected || service_selected));
}

void FormMain::switchVisibility(bool force_hide) {
  if (force_hide || (isVisible() && !isMinimized())) {
    if (TrayIcon::isSystemTrayDesired() && qApp->trayIcon()->isAvailable()) {
      if (QApplication::activeModalWidget() != nullptr) {
        qApp->showGuiMessage(Notification::Event::GeneralEvent,
                             {tr("Close dialogs"),
                              tr("Close opened modal dialogs first."),
                              QSystemTrayIcon::MessageIcon::Warning});
      }
      else {
        hide();
      }
    }
    else {
      // Window gets minimized in single-window mode.
      showMinimized();
    }
  }
  else {
    display();
  }
}

void FormMain::display() {
  // Make sure window is not minimized.
  setWindowState((windowState() & ~Qt::WindowState::WindowMinimized) | Qt::WindowState::WindowActive);

  // Display the window and make sure it is raised on top.
  show();
  raise();
  activateWindow();

  if (QWindow* win = windowHandle()) {
    win->requestActivate();
  }

  // Raise alert event. Check the documentation for more info on this.
  QApplication::alert(this);
}

void FormMain::showFeedsWithErrors() {
  display();
  m_ui->m_actionSwitchFeedsList->setChecked(true);
  m_ui->m_actionFocusFeedList->trigger();
  tabWidget()->feedMessageViewer()->feedsToolBar()->showFeedsWithErrors();
}

void FormMain::editQuery(RootItem* query) {
  const QPointer<RootItem> guarded_query(query);
  display();

  auto* feeds = tabWidget()->feedMessageViewer()->feedsView();
  auto* attached_query = feeds->sourceModel()->rootItem()->getItemFromSubTree([&guarded_query](const RootItem* item) {
    return item == guarded_query.data();
  });

  if (attached_query != nullptr) {
    feeds->editItems({attached_query});
  }
}

void FormMain::showSettings(bool external_tools) {
  FormSettings settings(*this);

  if (external_tools) {
    settings.showExternalTools();
  }

  settings.exec();
}

void FormMain::setupIcons() {
  IconFactory* icon_theme_factory = qApp->icons();

  // Setup icons of this main window.
  m_ui->m_actionCommandPalette->setIcon(icon_theme_factory->fromTheme(QSL("system-search")));
  m_ui->m_actionSettings->setIcon(icon_theme_factory->fromTheme(QSL("emblem-system"), QSL("applications-system")));
  m_ui->m_actionQuit->setIcon(icon_theme_factory->fromTheme(QSL("application-exit")));
  m_ui->m_actionAboutGuard->setIcon(icon_theme_factory->fromTheme(QSL("help-about")));
  m_ui->m_actionCheckForUpdates->setIcon(icon_theme_factory->fromTheme(QSL("system-upgrade")));
  m_ui->m_actionCleanupDatabase->setIcon(icon_theme_factory->fromTheme(QSL("edit-clear")));
  m_ui->m_actionCleanupWebCache->setIcon(icon_theme_factory->fromTheme(QSL("internet-web-browser"), QSL("edit-clear")));
  m_ui->m_actionDeleteStoredCookies->setIcon(icon_theme_factory->fromTheme(QSL("preferences-web-browser-cookies")));
  m_ui->m_actionReportBug->setIcon(icon_theme_factory->fromTheme(QSL("call-start")));
  m_ui->m_actionBackupDatabaseSettings->setIcon(icon_theme_factory->fromTheme(QSL("document-export")));
  m_ui->m_actionRestoreDatabaseSettings->setIcon(icon_theme_factory->fromTheme(QSL("document-import")));
  m_ui->m_actionDonate->setIcon(icon_theme_factory->fromTheme(QSL("applications-office")));
  m_ui->m_actionApplicationLog->setIcon(icon_theme_factory->fromTheme(QSL("dialog-information")));
  m_ui->m_actionDisplayDocs->setIcon(icon_theme_factory->fromTheme(QSL("applications-science")));

  // View.
  m_ui->m_actionSwitchMainWindow->setIcon(icon_theme_factory->fromTheme(QSL("window-close")));
  m_ui->m_actionFullscreen->setIcon(icon_theme_factory->fromTheme(QSL("view-fullscreen")));
  m_ui->m_actionSwitchFeedsList->setIcon(icon_theme_factory->fromTheme(QSL("view-restore")));
  m_ui->m_actionSwitchMainMenu->setIcon(icon_theme_factory->fromTheme(QSL("view-restore")));
  m_ui->m_actionSwitchToolBars->setIcon(icon_theme_factory->fromTheme(QSL("view-restore")));
  m_ui->m_actionSwitchListHeaders->setIcon(icon_theme_factory->fromTheme(QSL("view-restore")));
  m_ui->m_actionSwitchMessageViewerToolbars->setIcon(icon_theme_factory->fromTheme(QSL("view-restore")));
  m_ui->m_actionSwitchStatusBar->setIcon(icon_theme_factory->fromTheme(QSL("dialog-information")));
  m_ui->m_actionSwitchMessageListOrientation->setIcon(icon_theme_factory->fromTheme(QSL("view-restore")));
  m_ui->m_actionFocusArticleList->setIcon(icon_theme_factory->fromTheme(QSL("view-list-details")));
  m_ui->m_actionFocusArticlePreview->setIcon(icon_theme_factory->fromTheme(QSL("text-html")));
  m_ui->m_actionFocusFeedList->setIcon(icon_theme_factory->fromTheme(QSL("application-rss+xml")));
  m_ui->m_actionFocusSearchArticles->setIcon(icon_theme_factory->fromTheme(QSL("edit-find"), QSL("system-search")));
  m_ui->m_actionFocusSearchFeeds->setIcon(icon_theme_factory->fromTheme(QSL("edit-find"), QSL("system-search")));
  m_ui->m_actionMessagePreviewEnabled->setIcon(icon_theme_factory->fromTheme(QSL("view-preview"), QSL("text-html")));
  m_ui->m_actionNoAccounts->setIcon(icon_theme_factory->fromTheme(QSL("dialog-information")));
  m_ui->m_actionNoActions->setIcon(icon_theme_factory->fromTheme(QSL("dialog-information")));
  m_ui->m_actionShowTreeBranches->setIcon(icon_theme_factory->fromTheme(QSL("view-list-tree"),
                                                                        QSL("format-indent-more")));
  m_ui->m_actionAlternateColorsInLists->setIcon(icon_theme_factory->fromTheme(QSL("format-fill-color"),
                                                                              QSL("view-list-details")));
  m_ui->m_actionAutoExpandItemsWhenSelected->setIcon(icon_theme_factory->fromTheme(QSL("expand-all"),
                                                                                   QSL("format-indent-more")));
  m_ui->m_menuShowHide->setIcon(icon_theme_factory->fromTheme(QSL("view-restore")));

  // Feeds/messages.
  m_ui->m_menuEditItems->setIcon(icon_theme_factory->fromTheme(QSL("document-edit")));
  m_ui->m_menuSort->setIcon(icon_theme_factory->fromTheme(QSL("view-sort"), QSL("sort-name")));
  m_ui->m_menuExpandCollapse->setIcon(icon_theme_factory->fromTheme(QSL("format-indent-more")));

  m_ui->m_menuAddItem->setIcon(icon_theme_factory->fromTheme(QSL("list-add")));
  m_ui->m_actionStopRunningItemsUpdate->setIcon(icon_theme_factory->fromTheme(QSL("process-stop")));
  m_ui->m_actionPauseFeedFetching->setIcon(icon_theme_factory->fromTheme(QSL("media-playback-pause"),
                                                                         QSL("player_pause")));
  m_ui->m_actionUpdateAllItems->setIcon(icon_theme_factory->fromTheme(QSL("download-all"), QSL("download")));
  m_ui->m_actionUpdateSelectedItems->setIcon(icon_theme_factory->fromTheme(QSL("download")));
  m_ui->m_actionUpdateSelectedItemsWithCustomTimers->setIcon(icon_theme_factory->fromTheme(QSL("download")));
  m_ui->m_actionEnableDisableFeeds->setIcon(icon_theme_factory->fromTheme(QSL("media-playback-start"),
                                                                          QSL("media-playback-pause")));
  m_ui->m_actionClearSelectedItems->setIcon(icon_theme_factory->fromTheme(QSL("mail-mark-junk")));
  m_ui->m_actionPurgeSelectedItems->setIcon(icon_theme_factory->fromTheme(QSL("edit-clear")));
  m_ui->m_actionClearAllItems->setIcon(icon_theme_factory->fromTheme(QSL("mail-mark-junk")));
  m_ui->m_actionDeleteSelectedItem->setIcon(icon_theme_factory->fromTheme(QSL("list-remove")));
  m_ui->m_actionDeleteSelectedMessages->setIcon(icon_theme_factory->fromTheme(QSL("mail-mark-junk")));
  m_ui->m_actionEditSelectedItem->setIcon(icon_theme_factory->fromTheme(QSL("document-edit")));
  m_ui->m_actionEditChildFeeds->setIcon(icon_theme_factory->fromTheme(QSL("document-edit")));
  m_ui->m_actionEditChildFeedsRecursive->setIcon(icon_theme_factory->fromTheme(QSL("document-edit")));
  m_ui->m_actionCopyUrlSelectedFeed->setIcon(icon_theme_factory->fromTheme(QSL("edit-copy")));
  m_ui->m_actionCopyDataOfSelectedArticles->setIcon(icon_theme_factory->fromTheme(QSL("edit-copy")));
  m_ui->m_actionCopyDataOfSelectedArticlesWithoutDialog->setIcon(icon_theme_factory->fromTheme(QSL("edit-copy")));
  m_ui->m_actionMarkAllItemsRead->setIcon(icon_theme_factory->fromTheme(QSL("mail-mark-read")));

  m_ui->m_actionMarkArticlesAboveRead->setIcon(icon_theme_factory->fromTheme(QSL("arrow-up"), QSL("go-up")));
  m_ui->m_actionMarkArticlesAboveUnread->setIcon(icon_theme_factory->fromTheme(QSL("arrow-up"), QSL("go-up")));
  m_ui->m_actionMarkArticlesBelowRead->setIcon(icon_theme_factory->fromTheme(QSL("arrow-down"), QSL("go-down")));
  m_ui->m_actionMarkArticlesBelowUnread->setIcon(icon_theme_factory->fromTheme(QSL("arrow-down"), QSL("go-down")));

  m_ui->m_actionToggleArticlesReadUnread->setIcon(icon_theme_factory->fromTheme(QSL("mail-mark-read")));
  m_ui->m_actionMarkSelectedItemsAsRead->setIcon(icon_theme_factory->fromTheme(QSL("mail-mark-read")));
  m_ui->m_actionMarkSelectedItemsAsUnread->setIcon(icon_theme_factory->fromTheme(QSL("mail-mark-unread")));
  m_ui->m_actionMarkSelectedMessagesAsRead->setIcon(icon_theme_factory->fromTheme(QSL("mail-mark-read")));
  m_ui->m_actionMarkSelectedMessagesAsUnread->setIcon(icon_theme_factory->fromTheme(QSL("mail-mark-unread")));
  m_ui->m_actionSwitchImportanceOfSelectedMessages->setIcon(icon_theme_factory->fromTheme(QSL("mail-mark-important")));
  m_ui->m_actionFetchFullSelectedArticles->setIcon(icon_theme_factory->fromTheme(QSL("download"),
                                                                                 QSL("browser-download")));
  m_ui->m_actionOpenSelectedSourceArticlesExternally->setIcon(icon_theme_factory->fromTheme(QSL("document-open")));
  m_ui->m_actionOpenSelectedMessagesInternally->setIcon(icon_theme_factory->fromTheme(QSL("document-open")));
  m_ui->m_actionGoToMotherFeed->setIcon(icon_theme_factory->fromTheme(QSL("application-rss+xml"), QSL("go-jump")));
  m_ui->m_actionOpenHomepageOfSelectedArticleFeed->setIcon(icon_theme_factory->fromTheme(QSL("go-home"),
                                                                                         QSL("internet-web-browser")));
  m_ui->m_actionEditFeedOfSelectedArticle->setIcon(icon_theme_factory->fromTheme(QSL("document-edit"),
                                                                                 QSL("application-rss+xml")));
  m_ui->m_actionPlaySelectedArticlesInMediaPlayer->setIcon(icon_theme_factory->fromTheme(QSL("player_play"),
                                                                                         QSL("media-playback-start")));
  m_ui->m_actionSendMessageViaEmail->setIcon(icon_theme_factory->fromTheme(QSL("mail-send")));
  m_ui->m_actionSelectNextItem->setIcon(icon_theme_factory->fromTheme(QSL("arrow-down")));
  m_ui->m_actionSelectPreviousItem->setIcon(icon_theme_factory->fromTheme(QSL("arrow-up")));
  m_ui->m_actionSelectNextMessage->setIcon(icon_theme_factory->fromTheme(QSL("arrow-down")));
  m_ui->m_actionSelectPreviousMessage->setIcon(icon_theme_factory->fromTheme(QSL("arrow-up")));
  m_ui->m_actionSelectNextUnreadMessage->setIcon(icon_theme_factory->fromTheme(QSL("mail-mark-unread")));

  m_ui->m_actionRearrangeCategories->setIcon(icon_theme_factory->fromTheme(QSL("view-sort"), QSL("playlist-sort")));
  m_ui->m_actionRearrangeFeeds->setIcon(icon_theme_factory->fromTheme(QSL("view-sort"), QSL("playlist-sort")));

  m_ui->m_actionSortFeedsAlphabetically->setIcon(icon_theme_factory->fromTheme(QSL("sort-name"),
                                                                               QSL("format-text-bold")));
  m_ui->m_actionExpandCollapseItem->setIcon(icon_theme_factory->fromTheme(QSL("format-indent-more")));
  m_ui->m_actionExpandCollapseItemRecursively->setIcon(icon_theme_factory->fromTheme(QSL("format-indent-more")));
  m_ui->m_actionRestoreSelectedMessages->setIcon(icon_theme_factory->fromTheme(QSL("view-refresh")));
  m_ui->m_actionRestoreAllRecycleBins->setIcon(icon_theme_factory->fromTheme(QSL("view-refresh")));
  m_ui->m_actionEmptyAllRecycleBins->setIcon(icon_theme_factory->fromTheme(QSL("edit-clear")));
  m_ui->m_actionServiceAdd->setIcon(icon_theme_factory->fromTheme(QSL("list-add")));
  m_ui->m_actionServiceEdit->setIcon(icon_theme_factory->fromTheme(QSL("document-edit")));
  m_ui->m_actionLoadAllArticles->setIcon(icon_theme_factory->fromTheme(QSL("download")));
  m_ui->m_actionServiceDelete->setIcon(icon_theme_factory->fromTheme(QSL("list-remove")));
  m_ui->m_actionAddFeedIntoSelectedItem->setIcon(icon_theme_factory->fromTheme(QSL("application-rss+xml")));
  m_ui->m_actionAddCategoryIntoSelectedItem->setIcon(icon_theme_factory->fromTheme(QSL("folder")));
  m_ui->m_actionMessageFilters->setIcon(icon_theme_factory->fromTheme(QSL("view-list-details")));

  m_ui->m_actionFeedMoveUp->setIcon(icon_theme_factory->fromTheme(QSL("arrow-up"), QSL("go-up")));
  m_ui->m_actionFeedMoveDown->setIcon(icon_theme_factory->fromTheme(QSL("arrow-down"), QSL("go-down")));
  m_ui->m_actionFeedMoveTop->setIcon(icon_theme_factory->fromTheme(QSL("arrow-up-double"), QSL("go-up")));
  m_ui->m_actionFeedMoveBottom->setIcon(icon_theme_factory->fromTheme(QSL("arrow-down-double"), QSL("go-down")));

  // Tabs & web browser.
  m_ui->m_actionTabsNewBrowser->setIcon(icon_theme_factory->fromTheme(QSL("internet-web-browser"),
                                                                      QSL("document-new")));
  m_ui->m_actionTabsCloseAll->setIcon(icon_theme_factory->fromTheme(QSL("window-close")));
  m_ui->m_actionTabsCloseCurrent->setIcon(icon_theme_factory->fromTheme(QSL("window-close")));
  m_ui->m_actionTabsCloseAllExceptCurrent->setIcon(icon_theme_factory->fromTheme(QSL("window-close")));
  m_ui->m_actionTabsNext->setIcon(icon_theme_factory->fromTheme(QSL("go-next")));
  m_ui->m_actionTabsPrevious->setIcon(icon_theme_factory->fromTheme(QSL("go-previous")));
  m_ui->m_actionBrowserScrollUp->setIcon(icon_theme_factory->fromTheme(QSL("arrow-up")));
  m_ui->m_actionBrowserScrollDown->setIcon(icon_theme_factory->fromTheme(QSL("arrow-down")));
  m_ui->m_actionReloadSkin->setIcon(icon_theme_factory->fromTheme(QSL("view-refresh")));

  // Setup icons on TabWidget too.
  m_ui->m_tabWidget->setupIcons();
}

void FormMain::loadSize() {
#if QT_VERSION >= 0x050E00 // Qt >= 5.14.0
  QScreen* scr = screen();

  if (scr == nullptr) {
    qWarningNN << LOGSEC_MESSAGEMODEL << "Cannot load dialog size, because no screens are detected.";
    return;
  }

  const QRect screen = scr->geometry();
#else
  const QRect screen = qApp->desktop()->screenGeometry();
#endif

  const Settings* settings = qApp->settings();

  // Reload main window size & position.
  resize(settings->value(GROUP(GUI), GUI::MainWindowInitialSize, size()).toSize());
  move(settings->value(GROUP(GUI), GUI::MainWindowInitialPosition, screen.center() - rect().center()).toPoint());

  GuiUtilities::fixTooBigDialog(*this, false);

  if (settings->value(GROUP(GUI), SETTING(GUI::MainWindowStartsMaximized)).toBool()) {
    setWindowState(windowState() | Qt::WindowState::WindowMaximized);

    // We process events so that window is really maximized fast.
    QCoreApplication::processEvents();
  }

  m_ui->m_actionMessagePreviewEnabled
  ->setChecked(settings->value(GROUP(Messages), SETTING(Messages::EnableMessagePreview)).toBool());

  // If user exited the application while in fullsreen mode,
  // then re-enable it now.
  if (settings->value(GROUP(GUI), SETTING(GUI::MainWindowStartsFullscreen)).toBool()) {
    m_ui->m_actionFullscreen->setChecked(true);
  }

  // Hide the main menu if user wants it.
  m_ui->m_actionSwitchMainMenu->setChecked(settings->value(GROUP(GUI), SETTING(GUI::MainMenuVisible)).toBool());

  // Adjust dimensions of "feeds & messages" widget.
  m_ui->m_tabWidget->feedMessageViewer()->loadSize();
  m_ui->m_actionSwitchToolBars->setChecked(settings->value(GROUP(GUI), SETTING(GUI::ToolbarsVisible)).toBool());
  m_ui->m_actionSwitchListHeaders->setChecked(settings->value(GROUP(GUI), SETTING(GUI::ListHeadersVisible)).toBool());
  m_ui->m_actionSwitchMessageViewerToolbars
  ->setChecked(settings->value(GROUP(GUI), SETTING(GUI::MessageViewerToolbarsVisible)).toBool());
  m_ui->m_actionSwitchStatusBar->setChecked(settings->value(GROUP(GUI), SETTING(GUI::StatusBarVisible)).toBool());
  m_ui->m_actionSwitchFeedsList->setChecked(settings->value(GROUP(GUI), SETTING(GUI::FeedListVisible)).toBool());

  // Other startup GUI-related or misc settings.
  m_ui->m_actionSortFeedsAlphabetically
  ->setChecked(settings->value(GROUP(Feeds), SETTING(Feeds::SortAlphabetically)).toBool());
  m_ui->m_actionShowTreeBranches->setChecked(settings->value(GROUP(Feeds), SETTING(Feeds::ShowTreeBranches)).toBool());
  m_ui->m_actionAutoExpandItemsWhenSelected
  ->setChecked(settings->value(GROUP(Feeds), SETTING(Feeds::AutoExpandOnSelection)).toBool());
  m_ui->m_actionAlternateColorsInLists
  ->setChecked(settings->value(GROUP(GUI), SETTING(GUI::AlternateRowColorsInLists)).toBool());
  m_ui->m_actionPauseFeedFetching
  ->setChecked(settings->value(GROUP(Feeds), SETTING(Feeds::PauseFeedFetching)).toBool());
}

void FormMain::saveSize() {
  Settings* settings = qApp->settings();
  bool is_fullscreen = isFullScreen();
  bool is_maximized = isMaximized();
  QPoint window_pos = frameGeometry().topLeft();
  QSize window_size = normalGeometry().size();

  if (!window_size.isValid()) {
    window_size = sizeHint();
  }

  settings->setValue(GROUP(GUI), GUI::MainMenuVisible, m_ui->m_actionSwitchMainMenu->isChecked());
  settings->setValue(GROUP(GUI), GUI::StatusBarVisible, m_ui->m_actionSwitchStatusBar->isChecked());
  settings->setValue(GROUP(GUI), GUI::FeedListVisible, m_ui->m_actionSwitchFeedsList->isChecked());

  settings->setValue(GROUP(GUI), GUI::MainWindowInitialPosition, window_pos);
  settings->setValue(GROUP(GUI), GUI::MainWindowInitialSize, window_size);
  settings->setValue(GROUP(GUI), GUI::MainWindowStartsMaximized, is_maximized);
  settings->setValue(GROUP(GUI), GUI::MainWindowStartsFullscreen, is_fullscreen);

  m_ui->m_tabWidget->feedMessageViewer()->saveSize();
}

void FormMain::hideShowObtrusiveGuiElements(bool show) {
  // Statusbar.
  statusBar()->setVisible(show && m_ui->m_actionSwitchStatusBar->isChecked());

  // Menu.
  m_ui->m_menuBar->setVisible(show && m_ui->m_actionSwitchMainMenu->isChecked());

  // Tabbar.
  m_ui->m_tabWidget->tabBar()->setVisible(true);

  if (show) {
    m_ui->m_tabWidget->updateAppearance();
  }
  else {
    m_ui->m_tabWidget->tabBar()->setVisible(false);
  }
}

void FormMain::createConnections() {
  // Status bar connections.
  connect(m_ui->m_menuAddItem, &QMenu::aboutToShow, this, &FormMain::updateAddItemMenu);
  connect(m_ui->m_menuRecycleBin, &QMenu::aboutToShow, this, &FormMain::updateRecycleBinMenu);
  connect(m_ui->m_menuAccounts, &QMenu::aboutToShow, this, &FormMain::updateAccountsMenu);
  connect(m_ui->m_actionServiceDelete, &QAction::triggered, m_ui->m_actionDeleteSelectedItem, &QAction::triggered);
  connect(m_ui->m_actionServiceEdit, &QAction::triggered, m_ui->m_actionEditSelectedItem, &QAction::triggered);

  // Menu "File" connections.
  connect(m_ui->m_actionBackupDatabaseSettings, &QAction::triggered, this, &FormMain::backupDatabaseSettings);
  connect(m_ui->m_actionRestoreDatabaseSettings, &QAction::triggered, this, &FormMain::restoreDatabaseSettings);
  connect(m_ui->m_actionQuit, &QAction::triggered, qApp, &Application::quit, Qt::ConnectionType::QueuedConnection);
  connect(m_ui->m_actionServiceAdd, &QAction::triggered, this, &FormMain::showAddAccountDialog);

  // Menu "View" connections.
  connect(m_ui->m_actionSwitchFeedsList,
          &QAction::toggled,
          tabWidget()->feedMessageViewer(),
          &FeedMessageViewer::switchFeedComponentVisibility);
  connect(m_ui->m_actionFullscreen, &QAction::toggled, this, &FormMain::switchFullscreenMode);
  connect(m_ui->m_actionSwitchMainMenu, &QAction::toggled, m_ui->m_menuBar, &QMenuBar::setVisible);
  connect(m_ui->m_actionSwitchMainWindow, &QAction::triggered, this, &FormMain::switchVisibility);
  connect(m_ui->m_actionSwitchStatusBar, &QAction::toggled, statusBar(), &StatusBar::setVisible);
  connect(m_ui->m_actionMessagePreviewEnabled, &QAction::toggled, this, [](bool enabled) {
    qApp->settings()->setValue(GROUP(Messages), Messages::EnableMessagePreview, enabled);
  });

  // Menu "Tools" connections.
  connect(m_ui->m_actionCommandPalette, &QAction::triggered, m_commandPalette.data(), &CommandPalette::open);
  connect(m_ui->m_actionSettings, &QAction::triggered, this, [this]() {
    showSettings();
  });
  connect(m_ui->m_actionCleanupDatabase, &QAction::triggered, this, &FormMain::showDbCleanupAssistant);
  connect(m_ui->m_actionDeleteStoredCookies, &QAction::triggered, this, []() {
    qApp->web()->cookieJar()->clearCookies();
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Cookies deleted"), tr("Stored cookies were deleted.")),
                         GuiMessageDestination(true, true));
  });
  connect(m_ui->m_actionReloadSkin, &QAction::triggered, qApp, []() {
    qApp->reloadCurrentSkin(true);
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Skin reloaded"),
                                    tr("Note that this feature is only for skin debugging. Restart the application to "
                                       "have everything loaded correctly."),
                                    QSystemTrayIcon::MessageIcon::Warning),
                         GuiMessageDestination(true, true));
  });

  // Menu "Help" connections.
  connect(m_ui->m_actionAboutGuard, &QAction::triggered, this, [this]() {
    FormAbout(false, this).exec();
  });
  connect(m_ui->m_actionCheckForUpdates, &QAction::triggered, this, [this]() {
    FormUpdate(this).exec();
  });
  connect(m_ui->m_actionReportBug, &QAction::triggered, this, &FormMain::reportABug);
  connect(m_ui->m_actionDonate, &QAction::triggered, this, &FormMain::donate);
  connect(m_ui->m_actionApplicationLog, &QAction::triggered, qApp, &Application::displayLog);
  connect(m_ui->m_actionDisplayDocs, &QAction::triggered, this, &FormMain::showDocs);

  // Tab widget connections.
  connect(m_ui->m_actionTabsNext, &QAction::triggered, m_ui->m_tabWidget, &TabWidget::gotoNextTab);
  connect(m_ui->m_actionTabsPrevious, &QAction::triggered, m_ui->m_tabWidget, &TabWidget::gotoPreviousTab);
  connect(m_ui->m_actionTabsCloseAllExceptCurrent,
          &QAction::triggered,
          m_ui->m_tabWidget,
          &TabWidget::closeAllTabsExceptCurrent);
  connect(m_ui->m_actionCleanupWebCache,
          &QAction::triggered,
          m_ui->m_tabWidget->feedMessageViewer()->messagesBrowser(),
          &MessagePreviewer::cleanupCache);
  connect(m_ui->m_tabWidget, &TabWidget::emptySpaceDoubleClicked, m_ui->m_actionTabsNewBrowser, &QAction::trigger);
  connect(m_ui->m_actionTabsNewBrowser, &QAction::triggered, m_ui->m_tabWidget, &TabWidget::addEmptyBrowser);
  connect(m_ui->m_actionTabsCloseAll, &QAction::triggered, m_ui->m_tabWidget, &TabWidget::closeAllTabs);
  connect(m_ui->m_actionTabsCloseCurrent, &QAction::triggered, m_ui->m_tabWidget, &TabWidget::closeCurrentTab);
  connect(tabWidget()->feedMessageViewer()->feedsView()->selectionModel(),
          &QItemSelectionModel::selectionChanged,
          this,
          &FormMain::updateFeedButtonsAvailability);
  connect(qApp->feedUpdateLock(), &Mutex::locked, this, &FormMain::updateFeedButtonsAvailability);
  connect(qApp->feedUpdateLock(), &Mutex::unlocked, this, &FormMain::updateFeedButtonsAvailability);
  connect(tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::currentMessageRemoved,
          this,
          &FormMain::updateMessageButtonsAvailability);
  connect(tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::currentMessageChanged,
          this,
          &FormMain::updateMessageButtonsAvailability);
  connect(tabWidget()->feedMessageViewer()->messagesView()->sourceModel(),
          &MessagesModel::messageDeletionStateChanged,
          this,
          &FormMain::updateMessageButtonsAvailability);
  connect(tabWidget()->feedMessageViewer()->messagesView()->model(),
          &QAbstractItemModel::modelReset,
          this,
          &FormMain::updateMessageButtonsAvailability);
  connect(tabWidget(), &TabWidget::currentChanged, this, &FormMain::updateTabsButtonsAvailability);
  connect(tabWidget()->feedMessageViewer()->messagesBrowser(), &MessagePreviewer::webBrowserChanged, this, [this]() {
    updateTabsButtonsAvailability(tabWidget()->currentIndex());
  });
  connect(qApp->feedReader(), &FeedReader::feedUpdatesStarted, this, &FormMain::onFeedUpdatesStarted);
  connect(qApp->feedReader(), &FeedReader::feedUpdatesStopRequested, this, &FormMain::onFeedUpdatesStopRequested);
  connect(qApp->feedReader(), &FeedReader::feedUpdatesProgress, this, &FormMain::onFeedUpdatesProgress);
  connect(qApp->feedReader(), &FeedReader::feedUpdatesFinished, this, &FormMain::onFeedUpdatesFinished);

  connect(m_ui->m_actionBrowserScrollUp, &QAction::triggered, tabWidget(), &TabWidget::scrollUpCurrentBrowser);
  connect(m_ui->m_actionBrowserScrollDown, &QAction::triggered, tabWidget(), &TabWidget::scrollDownCurrentBrowser);

  // Toolbar forwardings.
  const auto connect_focus = [this](QAction* action, QWidget* widget) {
    const QPointer<QWidget> target(widget);
    connect(action, &QAction::triggered, widget, [this, target]() {
      tabWidget()->setCurrentWidget(tabWidget()->feedMessageViewer());

      if (!target.isNull()) {
        target->setFocus();
      }
    });
  };

  auto* feed_search_box = tabWidget()->feedMessageViewer()->feedsToolBar()->searchBox();
  auto* article_search_box = tabWidget()->feedMessageViewer()->messagesToolBar()->searchBox();

  connect_focus(m_ui->m_actionFocusSearchFeeds, feed_search_box);
  connect_focus(m_ui->m_actionFocusSearchArticles, article_search_box);
  connect_focus(m_ui->m_actionFocusFeedList, tabWidget()->feedMessageViewer()->feedsView());
  connect_focus(m_ui->m_actionFocusArticleList, tabWidget()->feedMessageViewer()->messagesView());
  connect_focus(m_ui->m_actionFocusArticlePreview, tabWidget()->feedMessageViewer()->messagesBrowser());

  connect(m_ui->m_actionClearSearchFeeds, &QAction::triggered, feed_search_box, &QLineEdit::clear);
  connect(m_ui->m_actionClearSearchArticles, &QAction::triggered, article_search_box, &QLineEdit::clear);

  connect(m_ui->m_actionAddFeedIntoSelectedItem,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::addFeedIntoSelectedAccount);
  connect(m_ui->m_actionAddCategoryIntoSelectedItem,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::addCategoryIntoSelectedAccount);
  connect(m_ui->m_actionSwitchImportanceOfSelectedMessages,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::switchSelectedMessagesImportance);
  connect(m_ui->m_actionLoadAllArticles,
          &QAction::triggered,
          qApp->feedReader()->messagesModel(),
          &MessagesModel::fetchAllArticles);
  connect(m_ui->m_actionDeleteSelectedMessages,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::deleteSelectedMessages);
  connect(m_ui->m_actionToggleArticlesReadUnread,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::toggleSelectedMessagesReadUnread);
  connect(m_ui->m_actionMarkSelectedMessagesAsRead,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::markSelectedMessagesRead);
  connect(m_ui->m_actionMarkArticlesAboveRead,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::markMessagesAboveRead);
  connect(m_ui->m_actionMarkArticlesBelowRead,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::markMessagesBelowRead);
  connect(m_ui->m_actionMarkArticlesAboveUnread,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::markMessagesAboveUnread);
  connect(m_ui->m_actionMarkArticlesBelowUnread,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::markMessagesBelowUnread);
  connect(m_ui->m_actionMarkSelectedMessagesAsUnread,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::markSelectedMessagesUnread);
  connect(m_ui->m_actionOpenSelectedSourceArticlesExternally,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::openSelectedSourceMessagesExternally);

#if defined(ENABLE_MEDIAPLAYER)
  connect(m_ui->m_actionPlaySelectedArticlesInMediaPlayer,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::playSelectedArticleInMediaPlayer);
#endif

  connect(m_ui->m_actionOpenSelectedMessagesInternally,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::openSelectedMessagesInternally);

  connect(m_ui->m_actionEditFeedOfSelectedArticle,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::editFeedOfSelectedMessage);

  connect(m_ui->m_actionOpenHomepageOfSelectedArticleFeed,
          &QAction::triggered,
          tabWidget()->feedMessageViewer(),
          &FeedMessageViewer::openHomepageOfSelectedArticleFeed);

  connect(m_ui->m_actionFetchFullSelectedArticles,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::fetchFullSelectedArticles);

  connect(m_ui->m_actionGoToMotherFeed,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          [this]() {
    tabWidget()->feedMessageViewer()->messagesView()->goToMotherFeed(false);
  });

  connect(m_ui->m_actionSendMessageViaEmail,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::sendSelectedMessageViaEmail);
  connect(m_ui->m_actionEnableDisableFeeds,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::enableDisableSelectedFeeds);
  connect(m_ui->m_actionMarkAllItemsRead,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::markAllItemsRead);
  connect(m_ui->m_actionMarkSelectedItemsAsRead,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::markSelectedItemRead);
  connect(m_ui->m_actionExpandCollapseItem,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          [this]() {
    tabWidget()->feedMessageViewer()->feedsView()->expandCollapseCurrentItem(false);
  });
  connect(m_ui->m_actionExpandCollapseItemRecursively,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          [this]() {
    tabWidget()->feedMessageViewer()->feedsView()->expandCollapseCurrentItem(true);
  });
  connect(m_ui->m_actionMarkSelectedItemsAsUnread,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::markSelectedItemUnread);
  connect(m_ui->m_actionClearSelectedItems,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::clearSelectedItems);
  connect(m_ui->m_actionPurgeSelectedItems,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::purgeSelectedFeeds);
  connect(m_ui->m_actionClearAllItems,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::clearAllItems);
  connect(m_ui->m_actionUpdateSelectedItems,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::updateSelectedItems);
  connect(m_ui->m_actionRearrangeCategories,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::rearrangeCategoriesOfSelectedItem);
  connect(m_ui->m_actionRearrangeFeeds,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::rearrangeFeedsOfSelectedItem);

  connect(m_ui->m_actionUpdateAllItems, &QAction::triggered, qApp->feedReader(), &FeedReader::updateAllFeeds);
  connect(m_ui->m_actionUpdateSelectedItemsWithCustomTimers,
          &QAction::triggered,
          qApp->feedReader(),
          &FeedReader::updateManuallyIntervaledFeeds);
  connect(m_ui->m_actionStopRunningItemsUpdate,
          &QAction::triggered,
          qApp->feedReader(),
          &FeedReader::stopRunningFeedUpdate);
  connect(m_ui->m_actionCopyUrlSelectedFeed,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::copyUrlOfSelectedFeeds);
  connect(m_ui->m_actionCopyDataOfSelectedArticles,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::copyDataOfSelectedArticles);
  connect(m_ui->m_actionCopyDataOfSelectedArticlesWithoutDialog,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::copyDataOfSelectedArticlesWithoutDialog);
  connect(m_ui->m_actionEditSelectedItem,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::editSelectedItems);
  connect(m_ui->m_actionEditChildFeeds,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::editChildFeeds);
  connect(m_ui->m_actionEditChildFeedsRecursive,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::editRecursiveFeeds);
  connect(m_ui->m_actionDeleteSelectedItem,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::deleteSelectedItem);
  connect(m_ui->m_actionSelectNextItem,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::selectNextItem);
  connect(m_ui->m_actionSwitchToolBars,
          &QAction::toggled,
          tabWidget()->feedMessageViewer(),
          &FeedMessageViewer::setToolBarsEnabled);
  connect(m_ui->m_actionSwitchListHeaders,
          &QAction::toggled,
          tabWidget()->feedMessageViewer(),
          &FeedMessageViewer::setListHeadersEnabled);
  connect(m_ui->m_actionSwitchMessageViewerToolbars,
          &QAction::toggled,
          tabWidget()->feedMessageViewer()->messagesBrowser(),
          &MessagePreviewer::setToolbarsVisible);
  connect(m_ui->m_actionSelectPreviousItem,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::selectPreviousItem);
  connect(m_ui->m_actionSelectNextMessage,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::selectNextItem);
  connect(m_ui->m_actionSelectNextUnreadMessage,
          &QAction::triggered,
          tabWidget()->feedMessageViewer(),
          &FeedMessageViewer::selectNextUnreadArticle);
  connect(m_ui->m_actionSelectPreviousMessage,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::selectPreviousItem);
  connect(m_ui->m_actionSwitchMessageListOrientation,
          &QAction::triggered,
          tabWidget()->feedMessageViewer(),
          &FeedMessageViewer::switchMessageSplitterOrientation);
  connect(m_ui->m_actionSortFeedsAlphabetically,
          &QAction::toggled,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::toggleFeedSortingMode);
  connect(m_ui->m_actionShowTreeBranches,
          &QAction::toggled,
          tabWidget()->feedMessageViewer(),
          &FeedMessageViewer::toggleShowFeedTreeBranches);
  connect(m_ui->m_actionAutoExpandItemsWhenSelected,
          &QAction::toggled,
          tabWidget()->feedMessageViewer(),
          &FeedMessageViewer::toggleItemsAutoExpandingOnSelection);
  connect(m_ui->m_actionAlternateColorsInLists,
          &QAction::toggled,
          tabWidget()->feedMessageViewer(),
          &FeedMessageViewer::alternateRowColorsInLists);
  connect(m_ui->m_actionPauseFeedFetching, &QAction::toggled, qApp->feedReader(), &FeedReader::pauseUnpaseFeedFetching);
  connect(m_ui->m_actionRestoreSelectedMessages,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->messagesView(),
          &MessagesView::restoreSelectedMessages);
  connect(m_ui->m_actionRestoreAllRecycleBins,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView()->sourceModel(),
          &FeedsModel::restoreAllBins);
  connect(m_ui->m_actionEmptyAllRecycleBins,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView()->sourceModel(),
          &FeedsModel::emptyAllBins);
  connect(m_ui->m_actionMessageFilters, &QAction::triggered, this, [this]() {
    qApp->feedReader()->showMessageFiltersManager();
    tabWidget()
    ->feedMessageViewer()
    ->messagesView()
    ->reactOnExternalDataChange(nullptr, FeedsModel::ExternalDataChange::DatabaseCleaned);
  });
  connect(m_ui->m_actionFeedMoveUp,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::moveSelectedItemUp);
  connect(m_ui->m_actionFeedMoveDown,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::moveSelectedItemDown);
  connect(m_ui->m_actionFeedMoveTop,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::moveSelectedItemTop);
  connect(m_ui->m_actionFeedMoveBottom,
          &QAction::triggered,
          tabWidget()->feedMessageViewer()->feedsView(),
          &FeedsView::moveSelectedItemBottom);
}

void FormMain::backupDatabaseSettings() {
  QScopedPointer<FormBackupDatabaseSettings> form(new FormBackupDatabaseSettings(this));

  form->exec();
}

void FormMain::restoreDatabaseSettings() {
  FormRestoreDatabaseSettings form(*this);

  form.exec();
}

void FormMain::changeEvent(QEvent* event) {
  switch (event->type()) {
    case QEvent::Type::WindowStateChange: {
      if (Globals::hasFlag(windowState(), Qt::WindowState::WindowMinimized) && TrayIcon::isSystemTrayDesired() &&
          qApp->trayIcon()->isAvailable() &&
          qApp->settings()->value(GROUP(GUI), SETTING(GUI::HideMainWindowWhenMinimized)).toBool()) {
        event->ignore();

        QTimer::singleShot(CHANGE_EVENT_DELAY, this, [this]() {
          switchVisibility(true);
        });
      }

      break;
    }

    default:
      break;
  }

  QMainWindow::changeEvent(event);
}

void FormMain::closeEvent(QCloseEvent* event) {
  if (qApp->quitOnLastWindowClosed()) {
    QMainWindow::closeEvent(event);
  }
  else { /*if (!event->spontaneous())*/
    event->ignore();
    hide();
  }

  qDebugNN << LOGSEC_GUI << "Main window close event";
}

void FormMain::showEvent(QShowEvent* event) {
  QMainWindow::showEvent(event);

  tabWidget()->feedMessageViewer()->normalizeToolbarHeights();
}

#if QT_VERSION_MAJOR > 5
bool FormMain::nativeEvent(const QByteArray& event_type, void* message, qintptr* result) {
#else
bool FormMain::nativeEvent(const QByteArray& event_type, void* message, long* result) {
#endif
#if defined(Q_OS_WIN)
  Q_UNUSED(event_type)

  const auto* native_message = static_cast<MSG*>(message);
  static const UINT taskbar_button_created_message = RegisterWindowMessage(L"TaskbarButtonCreated");

  if (native_message->message == taskbar_button_created_message) {
    if (WindowsTaskbar* taskbar = qApp->windowsTaskbar(); taskbar != nullptr) {
      taskbar->thumbnailButtonsCreated(winId());
    }
  }
  else if (native_message->message == WM_COMMAND && HIWORD(native_message->wParam) == THBN_CLICKED &&
           qApp->windowsTaskbar() != nullptr &&
           qApp->windowsTaskbar()->triggerThumbnailButton(LOWORD(native_message->wParam))) {
    *result = 0;
    return true;
  }

#else
  Q_UNUSED(event_type)
  Q_UNUSED(message)
  Q_UNUSED(result)
#endif

  return QMainWindow::nativeEvent(event_type, message, result);
}

void FormMain::hideEvent(QHideEvent* event) {
  QMainWindow::hideEvent(event);

  qDebugNN << LOGSEC_GUI << "Main window hide event";
}

void FormMain::showDocs() {
  qApp->web()->openUrlInExternalBrowser(QSL(APP_URL_DOCUMENTATION));
}

void FormMain::showAddAccountDialog() {
  QScopedPointer<FormAddAccount> form_update(new FormAddAccount(qApp->feedReader()->feedServices(),
                                                                qApp->feedReader()->feedsModel(),
                                                                this));

  form_update->exec();
}

void FormMain::reportABug() {
  qApp->web()->openUrlInExternalBrowser(QSL(APP_URL_ISSUES_NEW));
}

void FormMain::donate() {
  qApp->web()->openUrlInExternalBrowser(QSL(APP_DONATE_URL));
}

void FormMain::resizeEvent(QResizeEvent* event) {
  QMainWindow::resizeEvent(event);

  emit windowResized(event->size());
}
