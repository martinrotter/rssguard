// For license of this file, see <project-root-folder>/LICENSE.md.

#include "core/feedsmodel.h"
#include "core/feedsproxymodel.h"
#include "database/databasefactory.h"
#include "database/sqlquery.h"
#include "gui/dialogs/formmain.h"
#include "gui/feedmessageviewer.h"
#include "gui/feedsview.h"
#include "gui/messagesview.h"
#include "gui/tabwidget.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "services/abstract/serviceentrypoint.h"
#include "services/abstract/serviceroot.h"

#include <atomic>
#include <memory>

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QMenu>
#include <QPixmap>
#include <QPluginLoader>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

namespace {
  std::atomic<int> inconsistentModelWarnings{0};
  QtMessageHandler previousMessageHandler = nullptr;

  void observeModelWarnings(QtMsgType type, const QMessageLogContext& context, const QString& message) {
    if (message.contains(QSL("QSortFilterProxyModel: inconsistent changes reported by source model"))) {
      ++inconsistentModelWarnings;
    }

    if (previousMessageHandler != nullptr) {
      previousMessageHandler(type, context, message);
    }
  }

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
    settings.setValue(GROUP(Messages) + QSL("/") + Messages::ArticleMarkOnSelection,
                      int(MessagesView::ArticleMarkingPolicy::MarkOnlyManually));
    settings.setValue(GROUP(MessageBoxDontShows) + QSL("/delete_selected_items"), true);
    settings.sync();
  }
} // namespace

class TestFeedDeletion : public QObject {
  Q_OBJECT

  private slots:
    void initTestCase();
    void rebuildingMenusReleasesOldAccountSubmenus();
    void copiedFeedPreservesStatusAndCounts();
    void deleteMultipleFeeds_data();
    void deleteMultipleFeeds();
    void changingFeedParentPreservesSiblingRows();
    void delayedExpansionIgnoresRemovedItem();
    void cleanupTestCase();

  private:
    QPluginLoader m_plugin;
    QHash<int, ServiceRoot*> m_accounts;
    std::unique_ptr<FormMain> m_window;
};

void TestFeedDeletion::initTestCase() {
  previousMessageHandler = qInstallMessageHandler(observeModelWarnings);
  m_plugin.setFileName(QString::fromUtf8(TEST_STANDARD_PLUGIN));
  m_plugin.setLoadHints(QLibrary::PreventUnloadHint);
  auto* service = qobject_cast<ServiceEntryPoint*>(m_plugin.instance());
  QVERIFY2(service != nullptr, qPrintable(m_plugin.errorString()));

  // Give each deletion case and the move case its own account. Load the fixtures through the real RSS plugin.
  qApp->database()->worker()->write([](const QSqlDatabase& db) {
    SqlQuery query(db);

    for (int account = 1; account <= 5; ++account) {
      query.exec(QSL("INSERT INTO Accounts (id,ordr,type) VALUES (%1,%2,'std-rss');").arg(account).arg(account - 1));
      query.exec(QSL("INSERT INTO Categories (id,ordr,parent_id,title,account_id,custom_id) "
                     "VALUES (%1,0,-1,'Deletion test folder',%1,'folder');")
                 .arg(account));

      for (int i = 0; i < 6; ++i) {
        const int feed_id = account * 10 + i;
        query.exec(QSL("INSERT INTO Feeds (id,ordr,title,category,source,update_type,account_id,custom_id) "
                       "VALUES (%1,%2,'%3 test feed',%4,'https://example.invalid/%1',0,%5,'%1');")
                   .arg(feed_id)
                   .arg(i < 4 ? i : i - 4)
                   .arg(QChar('A' + i))
                   .arg(i < 4 ? account : NO_PARENT_CATEGORY)
                   .arg(account));
        query.exec(QSL("INSERT INTO Messages (feed,title,date_created,account_id,is_read,custom_id) "
                       "VALUES (%1,'Deletion test article',1700000000000,%2,%3,'article-%1');")
                   .arg(feed_id)
                   .arg(account)
                   .arg(i % 2));
      }
    }
  });
  auto* source = qApp->feedReader()->feedsModel();

  for (auto* account : service->initializeSubtree()) {
    m_accounts.insert(account->accountId(), account);
    QVERIFY(source->addServiceAccount(account, false));
  }

  QCOMPARE(m_accounts.size(), 5);
  m_window = std::make_unique<FormMain>();
  m_window->resize(1000, 700);
  m_window->show();
  QTRY_VERIFY(m_window->isVisible());
}

void TestFeedDeletion::rebuildingMenusReleasesOldAccountSubmenus() {
  const QList<QPair<QString, QString> > menus{
    {QSL("m_menuAccounts"), QSL("m_actionServiceAdd")},
    {QSL("m_menuAddItem"), QSL("m_actionAddFeedIntoSelectedItem")},
    {QSL("m_menuRecycleBin"), QSL("m_actionEmptyAllRecycleBins")}};

  for (const auto& [menu_name, action_name] : menus) {
    auto* menu = m_window->findChild<QMenu*>(menu_name);
    QVERIFY(menu != nullptr);
    QPointer<QAction> shared_action(m_window->findChild<QAction*>(action_name));
    QVERIFY(!shared_action.isNull());

    menu->aboutToShow();
    const auto submenus = menu->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly);
    QCOMPARE(submenus.size(), m_accounts.size());
    QPointer<QMenu> old_submenu(submenus.constFirst());

    menu->aboutToShow();
    QVERIFY(old_submenu.isNull());
    QCOMPARE(menu->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly).size(), m_accounts.size());
    QVERIFY(!shared_action.isNull());
    QVERIFY(menu->actions().contains(shared_action.data()));
  }
}

void TestFeedDeletion::copiedFeedPreservesStatusAndCounts() {
  Feed original;
  original.setCountOfAllMessages(9);
  original.setCountOfUnreadMessages(3);
  original.setStatus(Feed::Status::NetworkError, QSL("original status"));
  original.setHasNewArticles(true);

  const Feed copy(original);
  QCOMPARE(copy.status(), Feed::Status::NetworkError);
  QVERIFY(copy.hasNewArticles());
  QCOMPARE(copy.statusString(), original.statusString());
  QCOMPARE(copy.countOfAllMessages(), 9);
  QCOMPARE(copy.countOfUnreadMessages(), 3);
}

void TestFeedDeletion::deleteMultipleFeeds_data() {
  QTest::addColumn<int>("account_id");
  QTest::addColumn<bool>("in_folder");
  QTest::addColumn<bool>("reverse_selection");
  QTest::newRow("root-current-second") << 1 << false << false;
  QTest::newRow("folder-current-second") << 2 << true << false;
  QTest::newRow("root-current-first") << 3 << false << true;
  QTest::newRow("folder-current-first") << 4 << true << true;
}

void TestFeedDeletion::deleteMultipleFeeds() {
  QFETCH(int, account_id);
  QFETCH(bool, in_folder);
  QFETCH(bool, reverse_selection);
  auto* account = m_accounts.value(account_id);
  QVERIFY(account != nullptr);
  auto* component = m_window->tabWidget()->feedMessageViewer();
  auto* view = component->feedsView();
  auto* source = qApp->feedReader()->feedsModel();
  auto* proxy = qApp->feedReader()->feedsProxyModel();
  QVERIFY(proxy->dynamicSortFilter());
  const auto original_feeds = account->getSubTreeFeeds();
  QCOMPARE(original_feeds.size(), 6);
  const int first_id = account_id * 10 + (in_folder ? 0 : 4);
  const int second_id = first_id + 1;
  Feed* first = nullptr;
  Feed* second = nullptr;

  for (auto* feed : original_feeds) {
    if (feed->id() == first_id) {
      first = feed;
    }

    if (feed->id() == second_id) {
      second = feed;
    }
  }

  QVERIFY(first != nullptr);
  QVERIFY(second != nullptr);
  QPointer<Feed> first_guard(first);
  QPointer<Feed> second_guard(second);
  const auto first_index = proxy->mapFromSource(source->indexForItem(reverse_selection ? second : first));
  const auto second_index = proxy->mapFromSource(source->indexForItem(reverse_selection ? first : second));
  QVERIFY(first_index.isValid());
  QVERIFY(second_index.isValid());
  view->selectionModel()->setCurrentIndex(first_index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  view->selectionModel()->setCurrentIndex(second_index, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  QCOMPARE(view->selectionModel()->selectedRows().size(), 2);
  QCOMPARE(view->selectedItem(), reverse_selection ? first : second);
  QCOMPARE(component->messagesView()->model()->rowCount(), 1);

  inconsistentModelWarnings = 0;
  QSignalSpy source_removals(source, &QAbstractItemModel::rowsRemoved);
  QSignalSpy proxy_resets(proxy, &QAbstractItemModel::modelReset);
  view->deleteSelectedItem();
  QCOMPARE(inconsistentModelWarnings.load(), 0);
  QCOMPARE(source_removals.count(), 2);
  QCOMPARE(proxy_resets.count(), 0);
  QVERIFY(first_guard.isNull());
  QVERIFY(second_guard.isNull());
  QCOMPARE(account->getSubTreeFeeds().size(), 4);
  QVERIFY(view->selectionModel()->selectedRows().isEmpty());
  QVERIFY(view->selectedItem() == nullptr);
  // A stale loaded feed leaves cached articles behind and crashes on later rendering.
  QCOMPARE(component->messagesView()->model()->rowCount(), 0);
  const int remaining_rows = qApp->database()->worker()->read<int>([ = ](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.exec(QSL("SELECT COUNT(*) FROM Feeds WHERE account_id = %1;").arg(account_id));
    return query.next() ? query.value(0).toInt() : -1;
  });
  QCOMPARE(remaining_rows, 4);
  const int deleted_articles = qApp->database()->worker()->read<int>([ = ](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.exec(QSL("SELECT COUNT(*) FROM Messages WHERE feed IN (%1,%2);").arg(first_id).arg(second_id));
    return query.next() ? query.value(0).toInt() : -1;
  });
  QCOMPARE(deleted_articles, 0);

  for (auto* survivor : account->getSubTreeFeeds()) {
    const auto index = source->indexForItem(survivor);
    QVERIFY(index.isValid());
    QVERIFY(proxy->mapFromSource(index).isValid());
  }

  QCoreApplication::processEvents();
  QPixmap image(m_window->size());
  m_window->render(&image);
  QCOMPARE(inconsistentModelWarnings.load(), 0);
}

void TestFeedDeletion::changingFeedParentPreservesSiblingRows() {
  auto* view = m_window->tabWidget()->feedMessageViewer()->feedsView();
  auto* source = view->sourceModel();
  auto* proxy = view->model();
  RootItem* account = m_accounts.value(5);
  QVERIFY(account != nullptr);
  auto* folder = account->getSubTree(RootItem::Kind::Category).value(0);
  QVERIFY(folder != nullptr);

  view->sortByColumn(FDS_MODEL_TITLE_INDEX, Qt::AscendingOrder);
  const auto folder_index = proxy->mapFromSource(source->indexForItem(folder));
  QVERIFY(folder_index.isValid());
  const auto moving_index = proxy->index(1, FDS_MODEL_TITLE_INDEX, folder_index);
  QVERIFY(moving_index.isValid());
  auto* moving_feed = source->itemForIndex(proxy->mapToSource(moving_index));
  QCOMPARE(moving_feed->id(), 51);
  view->selectionModel()->setCurrentIndex(moving_index,
                                          QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  QCOMPARE(view->selectedItem(), moving_feed);

  QTimer::singleShot(0, view, [account]() {
    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    QVERIFY(dialog != nullptr);
    auto* parent = dialog->findChild<QComboBox*>(QSL("m_cmbParentCategory"));
    auto* buttons = dialog->findChild<QDialogButtonBox*>(QSL("m_buttonBox"));
    const int destination = parent == nullptr ? -1 : parent->findData(QVariant::fromValue(account));

    if (destination < 0 || buttons == nullptr) {
      dialog->reject();
      return;
    }

    parent->setCurrentIndex(destination);
    buttons->button(QDialogButtonBox::Ok)->click();

    if (dialog->result() != QDialog::Accepted) {
      dialog->reject();
    }
  });
  view->editSelectedItems();

  QCOMPARE(moving_feed->parent(), account);
  const auto sibling_ids = [&]() {
    const auto parent = proxy->mapFromSource(source->indexForItem(folder));
    QList<int> ids;

    for (int row = 0; row < proxy->rowCount(parent); ++row) {
      ids.append(source->itemForIndex(proxy->mapToSource(proxy->index(row, FDS_MODEL_TITLE_INDEX, parent)))->id());
    }

    return ids;
  };
  const QList<int> expected_ids{50, 52, 53};
  QCOMPARE(sibling_ids(), expected_ids);
  QCoreApplication::processEvents();
  QCOMPARE(sibling_ids(), expected_ids);
}

void TestFeedDeletion::delayedExpansionIgnoresRemovedItem() {
  auto* source = qApp->feedReader()->feedsModel();
  auto* view = m_window->tabWidget()->feedMessageViewer()->feedsView();
  auto* account = m_accounts.value(1);
  auto* folder = account->getSubTree(RootItem::Kind::Category).value(0);
  QVERIFY(folder != nullptr);
  const auto index = source->indexForItem(folder);
  QVERIFY(index.isValid());

  QVERIFY(QMetaObject::invokeMethod(view, "reloadItemExpandState", Qt::DirectConnection, Q_ARG(QModelIndex, index)));
  QPointer<RootItem> removed(folder);
  source->removeItem(folder, false);
  QVERIFY(removed.isNull());
  QCOMPARE(inconsistentModelWarnings.load(), 0);
  QVERIFY(QMetaObject::invokeMethod(view, "reloadDelayedExpansions", Qt::DirectConnection));
  QCOMPARE(inconsistentModelWarnings.load(), 0);
}

void TestFeedDeletion::cleanupTestCase() {
  if (m_window != nullptr) {
    // Deliver hide notifications while the main window is still fully alive.
    m_window->hide();
    QCoreApplication::processEvents();
    m_window.reset();
  }

  qInstallMessageHandler(previousMessageHandler);
}

int main(int argc, char* argv[]) {
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
  }

  QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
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
  Application application(QSL("rssguard-feed-deletion-test"), argc, argv, arguments);
  application.setQuitOnLastWindowClosed(false);
  application.setFeedReader(new FeedReader(&application));
  TestFeedDeletion tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "test_feeddeletion.moc"
