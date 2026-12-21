// For license of this file, see <project-root-folder>/LICENSE.md.

#include "core/feedsmodel.h"
#include "core/feedsproxymodel.h"
#include "database/databasefactory.h"
#include "database/sqlquery.h"
#include "definitions/definitions.h"
#include "gui/dialogs/formmain.h"
#include "gui/feedmessageviewer.h"
#include "gui/feedsview.h"
#include "gui/tabwidget.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "services/abstract/category.h"
#include "services/abstract/recyclebin.h"
#include "services/abstract/serviceentrypoint.h"
#include "services/abstract/serviceroot.h"

#include <memory>

#include <QColor>
#include <QDir>
#include <QPluginLoader>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

namespace {
  // Distinct custom skin colors, keyed like SkinEnums::PaletteColors.
  const QColor unreadColor(QSL("#000001"));
  const QColor selectedUnreadColor(QSL("#000002"));
  const QColor newColor(QSL("#000003"));
  const QColor selectedNewColor(QSL("#000004"));
  const QColor errorColor(QSL("#000005"));
  const QColor selectedErrorColor(QSL("#000006"));
  const QColor disabledColor(QSL("#000007"));

  void prepareProfile(const QString& profile) {
    QDir().mkpath(profile + QDir::separator() + QSL(APP_CFG_PATH));
    QSettings settings(profile + QDir::separator() + QSL(APP_CFG_PATH) + QDir::separator() + QSL(APP_CFG_FILE),
                       QSettings::IniFormat);

    settings.setValue(GROUP(General) + QSL("/") + General::ShowSplashScreen, false);
    settings.setValue(GROUP(General) + QSL("/") + General::UpdateOnStartup, false);
    settings.setValue(GROUP(GUI) + QSL("/") + GUI::UseTrayIcon, false);
    settings.setValue(GROUP(GUI) + QSL("/") + GUI::UseToastNotifications, false);
    settings.setValue(GROUP(Feeds) + QSL("/") + Feeds::FeedsUpdateOnStartup, false);
    settings.setValue(GROUP(Feeds) + QSL("/") + Feeds::AutoUpdateEnabled, false);

    const QString colors = GROUP(CustomSkinColors) + QSL("/");

    settings.setValue(colors + CustomSkinColors::Enabled, true);
    settings.setValue(colors + QSL("FgInteresting"), unreadColor.name());
    settings.setValue(colors + QSL("FgSelectedInteresting"), selectedUnreadColor.name());
    settings.setValue(colors + QSL("FgNewMessages"), newColor.name());
    settings.setValue(colors + QSL("FgSelectedNewMessages"), selectedNewColor.name());
    settings.setValue(colors + QSL("FgError"), errorColor.name());
    settings.setValue(colors + QSL("FgSelectedError"), selectedErrorColor.name());
    settings.setValue(colors + QSL("FgDisabledFeed"), disabledColor.name());
    settings.sync();
  }

  QColor foreground(const RootItem* item, int role = Qt::ItemDataRole::ForegroundRole) {
    auto* source = qApp->feedReader()->feedsModel();
    return source->data(source->indexForItem(item), role).value<QColor>();
  }
} // namespace

class TestFeedListStates : public QObject {
  Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void feedColorsFollowPriority();
    void foldersShowStatesOfTheirFeeds();
    void unreadCountClearsNewArticles();
    void selectingItemsClearsNewArticles();
    void clickingSelectedFeedClearsNewArticles();
    void cleanupTestCase();

  private:
    void select(RootItem* item);
    FeedsView* view() const;

    QPluginLoader m_plugin;
    ServiceRoot* m_account = nullptr;
    Category* m_folder = nullptr;
    Feed* m_folderFeed = nullptr;
    Feed* m_otherFolderFeed = nullptr;
    Feed* m_rootFeed = nullptr;
    std::unique_ptr<FormMain> m_window;
};

void TestFeedListStates::initTestCase() {
  m_plugin.setFileName(QString::fromUtf8(TEST_STANDARD_PLUGIN));
  m_plugin.setLoadHints(QLibrary::PreventUnloadHint);
  auto* service = qobject_cast<ServiceEntryPoint*>(m_plugin.instance());

  QVERIFY2(service != nullptr, qPrintable(m_plugin.errorString()));

  // Folder with feeds 11 (two unread articles) and 12 (one read article), and root feed 13 (one unread article).
  qApp->database()->worker()->write([](const QSqlDatabase& db) {
    SqlQuery query(db);

    query.exec(QSL("INSERT INTO Accounts (id,ordr,type) VALUES (1,0,'std-rss');"));
    query.exec(QSL("INSERT INTO Categories (id,ordr,parent_id,title,account_id,custom_id) "
                   "VALUES (1,0,-1,'Folder',1,'folder');"));

    const QList<QPair<int, int> > feeds{{11, 1}, {12, 1}, {13, NO_PARENT_CATEGORY}};

    for (int i = 0; i < feeds.size(); ++i) {
      query.exec(QSL("INSERT INTO Feeds (id,ordr,title,category,source,update_type,account_id,custom_id) "
                     "VALUES (%1,%2,'Feed %1',%3,'https://example.invalid/%1',0,1,'%1');")
                 .arg(feeds.at(i).first)
                 .arg(i)
                 .arg(feeds.at(i).second));
    }

    const QList<QPair<int, bool> > articles{{11, false}, {11, false}, {12, true}, {13, false}};

    for (int i = 0; i < articles.size(); ++i) {
      query.exec(QSL("INSERT INTO Messages (feed,title,date_created,account_id,is_read,custom_id) "
                     "VALUES (%1,'Article',1700000000000,1,%2,'article-%3');")
                 .arg(articles.at(i).first)
                 .arg(int(articles.at(i).second))
                 .arg(i));
    }
  });

  const auto accounts = service->initializeSubtree();

  QCOMPARE(accounts.size(), 1);
  m_account = accounts.first();
  QVERIFY(qApp->feedReader()->feedsModel()->addServiceAccount(m_account, false));

  for (Feed* feed : m_account->getSubTreeFeeds()) {
    if (feed->id() == 11) {
      m_folderFeed = feed;
      m_folder = feed->parent()->toCategory();
    }
    else if (feed->id() == 12) {
      m_otherFolderFeed = feed;
    }
    else if (feed->id() == 13) {
      m_rootFeed = feed;
    }
  }

  QVERIFY(m_folder != nullptr && m_folderFeed != nullptr && m_otherFolderFeed != nullptr && m_rootFeed != nullptr);
  QCOMPARE(m_folderFeed->countOfUnreadMessages(), 2);
  QCOMPARE(m_otherFolderFeed->countOfUnreadMessages(), 0);
  QCOMPARE(m_rootFeed->countOfUnreadMessages(), 1);

  m_window = std::make_unique<FormMain>();
  m_window->resize(1000, 700);
  m_window->show();
  QTRY_VERIFY(m_window->isVisible());
  view()->expandAll();
}

void TestFeedListStates::init() {
  view()->clearSelection();

  for (Feed* feed : m_account->getSubTreeFeeds()) {
    feed->setStatus(Feed::Status::Normal);
    feed->setHasNewArticles(false);
    feed->setIsSwitchedOff(false);
  }
}

void TestFeedListStates::feedColorsFollowPriority() {
  QVERIFY(!foreground(m_otherFolderFeed).isValid());
  QCOMPARE(foreground(m_folderFeed), unreadColor);
  QCOMPARE(foreground(m_folderFeed, HIGHLIGHTED_FOREGROUND_ROLE), selectedUnreadColor);

  m_folderFeed->setHasNewArticles(true);
  QCOMPARE(foreground(m_folderFeed), newColor);
  QCOMPARE(foreground(m_folderFeed, HIGHLIGHTED_FOREGROUND_ROLE), selectedNewColor);

  // A fetch in progress keeps the color of new articles.
  m_folderFeed->setStatus(Feed::Status::Fetching);
  QCOMPARE(foreground(m_folderFeed), newColor);

  m_folderFeed->setStatus(Feed::Status::NetworkError);
  QCOMPARE(foreground(m_folderFeed), errorColor);
  QCOMPARE(foreground(m_folderFeed, HIGHLIGHTED_FOREGROUND_ROLE), selectedErrorColor);

  // An error does not clear new articles.
  QVERIFY(m_folderFeed->hasNewArticles());

  m_folderFeed->setIsSwitchedOff(true);
  QCOMPARE(foreground(m_folderFeed), disabledColor);

  // Unread feeds keep their color while fetched.
  m_rootFeed->setStatus(Feed::Status::Fetching);
  QCOMPARE(foreground(m_rootFeed), unreadColor);
}

void TestFeedListStates::foldersShowStatesOfTheirFeeds() {
  QCOMPARE(foreground(m_folder), unreadColor);
  QCOMPARE(foreground(m_account), unreadColor);
  QCOMPARE(foreground(m_folder, HIGHLIGHTED_FOREGROUND_ROLE), selectedUnreadColor);

  m_otherFolderFeed->setHasNewArticles(true);
  QCOMPARE(foreground(m_folder), newColor);
  QCOMPARE(foreground(m_account), newColor);

  m_folderFeed->setStatus(Feed::Status::ParsingError);
  QCOMPARE(foreground(m_folder), errorColor);
  QCOMPARE(foreground(m_account), errorColor);

  m_folderFeed->setStatus(Feed::Status::Normal);
  m_otherFolderFeed->setHasNewArticles(false);
  QCOMPARE(foreground(m_folder), unreadColor);

  // Recycle bin and other special nodes keep the default color.
  QVERIFY(!foreground(m_account->recycleBin()).isValid());
}

void TestFeedListStates::unreadCountClearsNewArticles() {
  m_folderFeed->setHasNewArticles(true);

  // Reading one of the new articles keeps the state.
  m_folderFeed->setCountOfUnreadMessages(1);
  QVERIFY(m_folderFeed->hasNewArticles());

  m_folderFeed->setCountOfUnreadMessages(0);
  QVERIFY(!m_folderFeed->hasNewArticles());
  QVERIFY(!qApp->feedReader()->feedsModel()->hasAnyFeedNewMessages());

  m_folderFeed->setCountOfUnreadMessages(2);
}

void TestFeedListStates::selectingItemsClearsNewArticles() {
  m_folderFeed->setHasNewArticles(true);
  m_otherFolderFeed->setHasNewArticles(true);
  m_rootFeed->setHasNewArticles(true);

  // Labels and special nodes do not open feeds.
  select(m_account->recycleBin());
  QVERIFY(m_folderFeed->hasNewArticles());

  select(m_folder);
  QVERIFY(!m_folderFeed->hasNewArticles());
  QVERIFY(!m_otherFolderFeed->hasNewArticles());
  QVERIFY(m_rootFeed->hasNewArticles());
  QCOMPARE(foreground(m_folder), unreadColor);
  QCOMPARE(foreground(m_account), newColor);

  select(m_rootFeed);
  QVERIFY(!m_rootFeed->hasNewArticles());
  QCOMPARE(foreground(m_account), unreadColor);

  m_folderFeed->setHasNewArticles(true);
  select(m_account);
  QVERIFY(!m_folderFeed->hasNewArticles());
}

void TestFeedListStates::clickingSelectedFeedClearsNewArticles() {
  select(m_rootFeed);
  m_rootFeed->setHasNewArticles(true);

  auto* proxy = qApp->feedReader()->feedsProxyModel();
  const QModelIndex index = proxy->mapFromSource(qApp->feedReader()->feedsModel()->indexForItem(m_rootFeed));
  // The offscreen window does not lay the feed list out, so deliver the click directly.
  QVERIFY(index.isValid());
  emit view()->clicked(index);
  QVERIFY(!m_rootFeed->hasNewArticles());
}

void TestFeedListStates::cleanupTestCase() {
  if (m_window != nullptr) {
    m_window->hide();
    QCoreApplication::processEvents();
    m_window.reset();
  }
}

void TestFeedListStates::select(RootItem* item) {
  auto* proxy = qApp->feedReader()->feedsProxyModel();
  const QModelIndex index = proxy->mapFromSource(qApp->feedReader()->feedsModel()->indexForItem(item));

  QVERIFY(index.isValid());
  view()->setCurrentIndex(index);
  QCOMPARE(view()->selectedItem(), item);
}

FeedsView* TestFeedListStates::view() const {
  return m_window->tabWidget()->feedMessageViewer()->feedsView();
}

int main(int argc, char* argv[]) {
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
  }

  QTemporaryDir directory;

  if (!directory.isValid()) {
    return 1;
  }

  prepareProfile(directory.path());
  QStringList arguments{QString::fromLocal8Bit(argv[0]),
                        QSL("--data"),
                        directory.path(),
                        QSL("--no-single-instance"),
                        QSL("--force-text-browser")};
  Application application(QSL("rssguard-feed-list-states-test"), argc, argv, arguments);

  application.setQuitOnLastWindowClosed(false);
  application.setFeedReader(new FeedReader(&application));
  TestFeedListStates tests;

  return QTest::qExec(&tests, argc, argv);
}

#include "test_feedliststates.moc"
