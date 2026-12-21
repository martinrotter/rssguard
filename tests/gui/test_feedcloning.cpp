// For license of this file, see <project-root-folder>/LICENSE.md.

#include "core/feedsmodel.h"
#include "core/feedsproxymodel.h"
#include "database/databasefactory.h"
#include "database/databasequeries.h"
#include "database/sqlquery.h"
#include "filtering/messagefilter.h"
#include "gui/dialogs/formmain.h"
#include "gui/feedmessageviewer.h"
#include "gui/feedsview.h"
#include "gui/reusable/lineeditwithstatus.h"
#include "gui/reusable/searchlistpopup.h"
#include "gui/reusable/texteditwithstatus.h"
#include "gui/tabwidget.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/mutex.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "services/abstract/feed.h"
#include "services/abstract/serviceentrypoint.h"
#include "services/abstract/serviceroot.h"

#include <algorithm>
#include <functional>
#include <memory>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QKeySequence>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QPluginLoader>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <QtConcurrentRun>

namespace {
  class OtherService : public ServiceRoot {
    public:
      QString code() const override {
        return QSL("clone-test-other");
      }

      QList<QAction*> serviceMenu() override {
        if (m_serviceMenu.isEmpty()) {
          m_serviceMenu.append(new QAction(QSL("Import feeds"), this));
        }

        return m_serviceMenu;
      }

      QList<Message> obtainNewMessages(Feed*,
                                       const QHash<BagOfMessages, QStringList>&,
                                       const QHash<QString, QStringList>&) override {
        return {};
      }
  };

  Feed* feedById(ServiceRoot* account, int id) {
    auto* item = account->getItemFromSubTree([id](const RootItem* candidate) {
      return candidate->kind() == RootItem::Kind::Feed && candidate->id() == id;
    });
    return item == nullptr ? nullptr : item->toFeed();
  }

  QAction* metadataAction(ServiceRoot* account, RootItem* item, QObject& owner) {
    const auto actions = account->feedContextActions({item}, item, owner);
    const auto title = QCoreApplication::translate("StandardServiceRoot", "Fetch metadata");
    const auto action = std::find_if(actions.cbegin(), actions.cend(), [&title](const QAction* candidate) {
      return candidate->text() == title;
    });
    return action == actions.cend() ? nullptr : *action;
  }
} // namespace

class TestFeedCloning : public QObject {
  Q_OBJECT

  private slots:
    void initTestCase();
    void loadedAccountCreatesCallerOwnedGuiActions();
    void actionTargetsSingleStandardFeed();
    void cloneAndEdit_data();
    void cloneAndEdit();
    void failedAssignmentRollsBack();
    void busyUpdateRefusesClone();
    void bulkEditArticleDownloadTiming();
    void commandPaletteUsesActiveAccountActions();
    void commandPaletteUsesSavedOpacity();
    void commandPaletteKeepsPinsInOrder();
    void metadataActionsKeepTheirSelection();
    void metadataActionSurvivesTargetRemoval();
    void metadataFetchSurvivesTargetRemoval();
    void deletingAccountRemovesItsPalettePins();
    void cleanupTestCase();

  private:
    FeedsView* view() const;
    QModelIndex proxyIndex(RootItem* item) const;
    void select(RootItem* item);
    bool openMenu(RootItem* item,
                  QContextMenuEvent::Reason reason = QContextMenuEvent::Mouse,
                  bool trigger_clone = false,
                  const std::function<void(QDialog*)>& edit = {});
    int savedFeedCount() const;

    QPluginLoader m_plugin;
    ServiceEntryPoint* m_service = nullptr;
    ServiceRoot* m_account = nullptr;
    Feed* m_otherFeed = nullptr;
    Feed* m_rootFeed = nullptr;
    Feed* m_nestedFeed = nullptr;
    MessageFilter* m_filter = nullptr;
    QString m_rssPath;
    QString m_editedRssPath;
    std::unique_ptr<FormMain> m_window;
};

void TestFeedCloning::initTestCase() {
  m_plugin.setFileName(QString::fromUtf8(TEST_STANDARD_PLUGIN));
  m_plugin.setLoadHints(QLibrary::PreventUnloadHint);
  m_service = qobject_cast<ServiceEntryPoint*>(m_plugin.instance());
  QVERIFY2(m_service != nullptr, qPrintable(m_plugin.errorString()));

  m_rssPath = QDir(qApp->userDataFolder()).filePath(QSL("clone-source.xml"));
  m_editedRssPath = QDir(qApp->userDataFolder()).filePath(QSL("edited-source.xml"));
  QFile rss(m_rssPath);
  QVERIFY(rss.open(QIODevice::WriteOnly));
  QVERIFY(rss.write(
            R"(<rss version="2.0"><channel><title>Clone test</title>
    <link>https://example.invalid/</link><description>Clone test</description>
    <item><title>Same article</title><guid isPermaLink="false">stable-guid</guid>
    <description>A local fixture</description></item></channel></rss>)")
          > 0);
  rss.close();
  QVERIFY(QFile::copy(m_rssPath, m_editedRssPath));

  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.exec(QSL("INSERT INTO Accounts (id, ordr, type) VALUES (1, 0, 'std-rss');"));
    query.exec(QSL("INSERT INTO Categories (id, ordr, parent_id, title, account_id, custom_id) "
                   "VALUES (1, 0, -1, 'Clone folder', 1, 'folder');"));

    for (int id : {11, 12}) {
      query.prepare(QSL("INSERT INTO Feeds (id, ordr, title, description, category, source, update_type, "
                        "update_interval, is_quiet, keep_article_customize, keep_article_count, "
                        "exclude_global_unread, account_id, custom_id) "
                        "VALUES (:id, 0, :title, 'Fixture description', :parent, :source, 1, 3760, 1, 1, 42, 1, 1, :custom);"));
      query.bindValue(QSL(":id"), id);
      query.bindValue(QSL(":title"), id == 11 ? QSL("Root source") : QSL("Nested source"));
      query.bindValue(QSL(":parent"), id == 11 ? NO_PARENT_CATEGORY : 1);
      query.bindValue(QSL(":source"), m_rssPath);
      query.bindValue(QSL(":custom"), QSL("original-%1").arg(id));
      query.exec();
      DatabaseQueries::storeCustomData(db,
                                       QSL("Feeds"),
                                       id,
                                       {{QSL("source_type"), 2},
                                         {QSL("type"), 1},
                                         {QSL("encoding"), QSL("UTF-8")},
                                         {QSL("ignore_cookies"), true},
                                         {QSL("use_account_proxy"), true},
                                         {QSL("update_timeout"), 4500},
                                         {QSL("content_format"), id == 12 ? 3 : 0},
                                         {QSL("article_download_timing"), id == 12 ? 1 : 0},
                                         {QSL("http_headers"), QVariantHash{{QSL("X-Clone-Test"), QSL("copied")}}},
                                         {QSL("mediawiki"), QVariantHash{{QSL("backfill"), QSL("old cursor")}}}});
      query.exec(QSL("INSERT INTO Messages (feed, title, date_created, account_id, custom_id) "
                     "VALUES (%1, 'Old article', 1700000000000, 1, 'old');")
                 .arg(id));
    }
  });

  // Keep the load off the GUI thread even if Qt runs a pending database job in the caller.
  QSemaphore load_started;
  auto load = QtConcurrent::run([&]() {
    load_started.release();
    return m_service->initializeSubtree();
  });
  load_started.acquire();
  const auto accounts = load.result();
  QCOMPARE(accounts.size(), 1);
  m_account = accounts.constFirst();
  auto* reader = qApp->feedReader();
  QVERIFY(reader->feedsModel()->addServiceAccount(m_account, false));
  m_rootFeed = feedById(m_account, 11);
  m_nestedFeed = feedById(m_account, 12);
  QVERIFY(m_rootFeed != nullptr);
  QVERIFY(m_nestedFeed != nullptr);
  QCOMPARE(m_rootFeed->countOfAllMessages(), 1);
  QCOMPARE(m_nestedFeed->countOfAllMessages(), 1);

  m_filter = reader->addMessageFilter(QSL("Shared clone fixture filter"), QSL("return Msg.Accept;"));
  QVERIFY(m_filter != nullptr);
  reader->assignMessageFilterToFeed(m_rootFeed, m_filter);
  reader->assignMessageFilterToFeed(m_nestedFeed, m_filter);

  auto* other = new OtherService();
  other->setTitle(QSL("Other test service"));
  other->setAccountId(2);
  m_otherFeed = new Feed(QSL("Other service feed"), QSL("other"), {}, other);
  m_otherFeed->setId(99);
  other->appendChild(m_otherFeed);
  QVERIFY(reader->feedsModel()->addServiceAccount(other, false));

  m_window = std::make_unique<FormMain>();
  m_window->resize(1000, 700);
  m_window->show();
  view()->expandAll();
  QTRY_VERIFY(m_window->isVisible());
}

FeedsView* TestFeedCloning::view() const {
  return m_window->tabWidget()->feedMessageViewer()->feedsView();
}

QModelIndex TestFeedCloning::proxyIndex(RootItem* item) const {
  return view()->model()->mapFromSource(view()->sourceModel()->indexForItem(item));
}

void TestFeedCloning::select(RootItem* item) {
  view()->selectionModel()->setCurrentIndex(proxyIndex(item),
                                            QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
}

bool TestFeedCloning::openMenu(RootItem* item,
                               QContextMenuEvent::Reason reason,
                               bool trigger_clone,
                               const std::function<void(QDialog*)>& edit) {
  const auto index = proxyIndex(item);
  view()->scrollTo(index);
  const QPoint position = view()->visualRect(index).center();
  bool menu_opened = false;
  bool found = false;
  QTimer popup_timer;
  popup_timer.setSingleShot(true);
  connect(&popup_timer, &QTimer::timeout, this, [&]() {
    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());

    if (menu == nullptr) {
      return;
    }

    const auto close_menu = qScopeGuard([menu]() {
      if (menu->isVisible()) {
        menu->close();
      }
    });

    menu_opened = true;
    auto* action = menu->findChild<QAction*>(QSL("m_actionCloneFeed"));
    found = action != nullptr && menu->actions().contains(action);

    if (found && trigger_clone) {
      QSignalSpy triggered(action, &QAction::triggered);
      QTimer dialog_timer;
      dialog_timer.setSingleShot(true);
      connect(&dialog_timer, &QTimer::timeout, this, [&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());

        if (dialog != nullptr) {
          if (dialog->findChild<LineEditWithStatus*>(QSL("m_txtTitle")) != nullptr) {
            if (edit) {
              edit(dialog);
            }
            else {
              QTest::qFail("The clone editor opened after a failed clone", __FILE__, __LINE__);
            }
          }

          if (dialog->isVisible()) {
            dialog->reject();
          }
        }
      });
      dialog_timer.start(0);
      menu->setActiveAction(action);
      QTest::keyClick(menu, Qt::Key_Return);
      QCOMPARE(triggered.count(), 1);
    }
  });
  popup_timer.start(0);
  QContextMenuEvent event(reason, position, view()->viewport()->mapToGlobal(position));
  QApplication::sendEvent(view()->viewport(), &event);

  if (!menu_opened) {
    QTest::qFail("The feed context menu did not open", __FILE__, __LINE__);
  }

  return found;
}

int TestFeedCloning::savedFeedCount() const {
  return qApp->database()->worker()->read<int>([](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.exec(QSL("SELECT COUNT(*) FROM Feeds WHERE account_id = 1;"));
    return query.next() ? query.value(0).toInt() : -1;
  });
}

void TestFeedCloning::loadedAccountCreatesCallerOwnedGuiActions() {
  QCOMPARE(m_account->thread(), qApp->thread());

  for (auto* item : m_account->childItems()) {
    if (item->kind() != RootItem::Kind::Feed && item->kind() != RootItem::Kind::Category) {
      QCOMPARE(item->thread(), qApp->thread());
    }
  }

  QPointer<QAction> metadata;
  {
    QObject owner;
    metadata = metadataAction(m_account, m_rootFeed, owner);
    QVERIFY(!metadata.isNull());
    QCOMPARE(metadata->thread(), qApp->thread());
    QCOMPARE(metadata->parent(), &owner);
    QVERIFY(owner.findChild<QAction*>(QSL("m_actionCloneFeed")) != nullptr);
  }
  QVERIFY(metadata.isNull());
}

void TestFeedCloning::actionTargetsSingleStandardFeed() {
  QVERIFY(openMenu(m_rootFeed));
  QVERIFY(!openMenu(m_account));
  QVERIFY(!openMenu(m_nestedFeed->parent()));
  QVERIFY(!openMenu(m_account->getItemFromSubTree([](const RootItem* item) {
    return item->kind() == RootItem::Kind::Unread;
  })));
  QVERIFY(!openMenu(m_otherFeed));

  select(m_rootFeed);
  view()->selectionModel()->setCurrentIndex(proxyIndex(m_nestedFeed), QItemSelectionModel::Select |
                                            QItemSelectionModel::Rows);
  QCOMPARE(view()->selectionModel()->selectedRows().size(), 2);
  QVERIFY(!openMenu(m_nestedFeed));
  QCOMPARE(savedFeedCount(), 2);
}

void TestFeedCloning::cloneAndEdit_data() {
  QTest::addColumn<bool>("save_edits");
  QTest::newRow("right-click-root-and-cancel") << false;
  QTest::newRow("keyboard-nested-and-save") << true;
}

void TestFeedCloning::cloneAndEdit() {
  QFETCH(bool, save_edits);
  auto* original = save_edits ? m_nestedFeed : m_rootFeed;
  QVERIFY(!qApp->feedUpdateLock()->isLocked());
  const QString original_title = original->title();
  const auto siblings_before = original->parent()->childItems();
  const int feed_count = savedFeedCount();
  original->setStatus(Feed::Status::NetworkError, QSL("Original error"));
  select(m_nestedFeed);

  Feed* clone = nullptr;
  const auto reason = save_edits ? QContextMenuEvent::Keyboard : QContextMenuEvent::Mouse;
  QVERIFY(openMenu(m_rootFeed, reason, true, [&](QDialog* dialog) {
    const auto siblings = original->parent()->childItems();
    QCOMPARE(siblings.size(), siblings_before.size() + 1);

    for (auto* item : siblings) {
      if (!siblings_before.contains(item) && item->kind() == RootItem::Kind::Feed) {
        clone = item->toFeed();
        break;
      }
    }

    QVERIFY(clone != nullptr);
    QCOMPARE(savedFeedCount(), feed_count + 1);
    QCOMPARE(clone->parent(), original->parent());
    QVERIFY(clone->id() > 0 && clone->id() != original->id());
    QVERIFY(clone->customId() != original->customId());
    QVERIFY(proxyIndex(clone).isValid());
    QCOMPARE(clone->countOfAllMessages(), 0);
    QCOMPARE(clone->countOfUnreadMessages(), 0);
    QCOMPARE(clone->status(), Feed::Status::Normal);
    QCOMPARE(clone->messageFilters().size(), 1);
    QCOMPARE(clone->messageFilters().constFirst().data(), m_filter);

    auto* title = dialog->findChild<LineEditWithStatus*>(QSL("m_txtTitle"))->lineEdit();
    auto* source = dialog->findChild<TextEditWithStatus*>(QSL("m_txtSource"));
    QVERIFY(source != nullptr);
    QCOMPARE(title->text(), clone->title());
    QVERIFY(title->text().contains(original_title));
    QVERIFY(title->text() != original_title);
    QCOMPARE(source->textEdit()->toPlainText(), m_rssPath);

    auto* content_format = dialog->findChild<QComboBox*>(QSL("m_cmbContentFormat"));
    QVERIFY(content_format != nullptr);
    QCOMPARE(content_format->count(), 4);
    QCOMPARE(content_format->currentData().toInt(), save_edits ? 3 : 0); // Plain text or Original.
    auto* download_timing = dialog->findChild<QComboBox*>(QSL("m_cmbArticleDownloadTiming"));
    QVERIFY(download_timing != nullptr);
    QCOMPARE(download_timing->count(), 2);
    QCOMPARE(download_timing->isEnabled(), save_edits);
    QCOMPARE(download_timing->currentData().toInt(), save_edits ? 1 : 0);

    if (save_edits) {
      content_format->setCurrentIndex(content_format->findData(0)); // Original.
      QVERIFY(!download_timing->isEnabled());
      QCOMPARE(download_timing->currentData().toInt(), 1); // On open.
      content_format->setCurrentIndex(content_format->findData(2)); // Full page HTML.
      QVERIFY(download_timing->isEnabled());
      QCOMPARE(download_timing->currentData().toInt(), 1);
      download_timing->setCurrentIndex(download_timing->findData(0)); // During refresh.
      title->setText(QSL("Edited copy"));
      source->textEdit()->setPlainText(m_editedRssPath);
      auto* buttons = dialog->findChild<QDialogButtonBox*>();
      QVERIFY(buttons != nullptr && buttons->button(QDialogButtonBox::Ok) != nullptr);
      buttons->button(QDialogButtonBox::Ok)->click();
      QCOMPARE(dialog->result(), int(QDialog::Accepted));
    }
  }));
  QVERIFY(clone != nullptr);
  QCOMPARE(original->title(), original_title);
  QCOMPARE(original->source(), m_rssPath);
  QCOMPARE(clone->source(), save_edits ? m_editedRssPath : m_rssPath);

  if (save_edits) {
    QCOMPARE(clone->title(), QSL("Edited copy"));
  }

  const auto reloaded = m_service->initializeSubtree();
  const auto cleanup = qScopeGuard([&]() {
    qDeleteAll(reloaded);
  });
  QCOMPARE(reloaded.size(), 1);
  auto* account = reloaded.constFirst();
  account->start(false);
  auto* stored = feedById(account, clone->id());
  QVERIFY(stored != nullptr);
  QCOMPARE(stored->parent()->id(), original->parent()->id());
  QCOMPARE(stored->customId(), clone->customId());
  QCOMPARE(stored->title(), clone->title());
  QCOMPARE(stored->source(), clone->source());
  QCOMPARE(stored->description(), original->description());
  QCOMPARE(stored->autoUpdateType(), original->autoUpdateType());
  QCOMPARE(stored->autoUpdateInterval(), original->autoUpdateInterval());
  QCOMPARE(stored->isQuiet(), original->isQuiet());
  QCOMPARE(stored->excludesFromGlobalUnreadCount(), original->excludesFromGlobalUnreadCount());
  QCOMPARE(stored->articleIgnoreLimit().m_keepCountOfArticles, original->articleIgnoreLimit().m_keepCountOfArticles);
  QCOMPARE(stored->messageFilters().size(), 1);
  QCOMPARE(stored->messageFilters().constFirst().data(), m_filter);
  QCOMPARE(stored->countOfAllMessages(), 0);

  const auto settings = stored->customDatabaseData();
  const auto original_settings = original->customDatabaseData();

  for (const auto& key : {QSL("source_type"), QSL("type"), QSL("encoding"), QSL("http_headers"),
                          QSL("ignore_cookies"), QSL("use_account_proxy"), QSL("update_timeout")}) {
    QCOMPARE(settings.value(key), original_settings.value(key));
  }

  QCOMPARE(settings.value(QSL("content_format")).toInt(), save_edits ? 2 : 0);
  QCOMPARE(settings.value(QSL("article_download_timing"), -1).toInt(), 0);
  QVERIFY(original_settings.contains(QSL("mediawiki")));
  QVERIFY(!settings.contains(QSL("mediawiki")));

  if (!save_edits) {
    auto first = m_account->obtainNewMessages(original, {}, {});
    auto second = m_account->obtainNewMessages(clone, {}, {});
    QCOMPARE(first.size(), 1);
    QCOMPARE(second.size(), 1);
    QCOMPARE(first.constFirst().m_customId, second.constFirst().m_customId);
    const auto original_result = DatabaseQueries::updateMessages(qApp->database(), qApp->settings(), first,
                                                                 original, false, false);
    const auto clone_result = DatabaseQueries::updateMessages(qApp->database(), qApp->settings(), second,
                                                              clone, false, false);
    original_result.throwIfFailed();
    clone_result.throwIfFailed();
    QCOMPARE(original_result.m_all.size(), 1);
    QCOMPARE(clone_result.m_all.size(), 1);
    const int clone_article_id = clone_result.m_all.constFirst().m_id;
    QVERIFY(clone_article_id > 0 && clone_article_id != original_result.m_all.constFirst().m_id);
    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::markMessagesReadUnread(db, {QString::number(clone_article_id)}, RootItem::ReadStatus::Read);
    });
    original->updateCounts();
    clone->updateCounts();
    QCOMPARE(original->countOfAllMessages(), 2);
    QCOMPARE(original->countOfUnreadMessages(), 2);
    QCOMPARE(clone->countOfAllMessages(), 1);
    QCOMPARE(clone->countOfUnreadMessages(), 0);
  }
}

void TestFeedCloning::failedAssignmentRollsBack() {
  qApp->database()->worker()->write([](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.exec(QSL("CREATE TRIGGER fail_clone_assignment BEFORE INSERT ON MessageFiltersInFeeds "
                   "BEGIN SELECT RAISE(ABORT, 'Forced filter assignment failure'); END;"));
  });
  const auto drop_trigger = qScopeGuard([]() {
    qApp->database()->worker()->write([](const QSqlDatabase& db) {
      SqlQuery query(db);
      query.exec(QSL("DROP TRIGGER fail_clone_assignment;"));
    });
  });
  const int original_count = savedFeedCount();
  QSignalSpy rows_inserted(view()->sourceModel(), &QAbstractItemModel::rowsInserted);
  QSignalSpy locks(qApp->feedUpdateLock(), &Mutex::locked);
  QVERIFY(openMenu(m_rootFeed, QContextMenuEvent::Mouse, true));
  QCOMPARE(locks.count(), 1);
  QCOMPARE(savedFeedCount(), original_count);
  QCOMPARE(rows_inserted.count(), 0);
  QVERIFY(!qApp->feedUpdateLock()->isLocked());
}

void TestFeedCloning::busyUpdateRefusesClone() {
  QVERIFY(qApp->feedUpdateLock()->tryLock());
  const auto unlock = qScopeGuard([]() {
    qApp->feedUpdateLock()->unlock();
  });
  const int original_count = savedFeedCount();
  QVERIFY(openMenu(m_nestedFeed, QContextMenuEvent::Mouse, true));
  QCOMPARE(savedFeedCount(), original_count);
}

void TestFeedCloning::bulkEditArticleDownloadTiming() {
  const auto apply_timing = [this](int timing) {
    QTimer::singleShot(0, this, [timing]() {
      auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
      QVERIFY(dialog != nullptr);
      const auto close_dialog = qScopeGuard([dialog]() {
        if (dialog->isVisible()) {
          dialog->reject();
        }
      });

      auto* format_opt_in = dialog->findChild<QCheckBox*>(QSL("m_mcbContentFormat"));
      auto* content_format = dialog->findChild<QComboBox*>(QSL("m_cmbContentFormat"));
      auto* timing_opt_in = dialog->findChild<QCheckBox*>(QSL("m_mcbArticleDownloadTiming"));
      auto* download_timing = dialog->findChild<QComboBox*>(QSL("m_cmbArticleDownloadTiming"));
      QVERIFY(format_opt_in != nullptr && content_format != nullptr);
      QVERIFY(timing_opt_in != nullptr && download_timing != nullptr);
      QVERIFY(!format_opt_in->isChecked());
      QVERIFY(!download_timing->isEnabled());
      timing_opt_in->setChecked(true);
      QVERIFY(download_timing->isEnabled());

      format_opt_in->setChecked(true);
      content_format->setCurrentIndex(content_format->findData(0)); // Original for both feeds.
      QVERIFY(!download_timing->isEnabled());
      format_opt_in->setChecked(false); // Keep the existing mix of formats.
      timing_opt_in->setChecked(true);
      QVERIFY(download_timing->isEnabled());
      download_timing->setCurrentIndex(download_timing->findData(timing));

      auto* buttons = dialog->findChild<QDialogButtonBox*>();
      QVERIFY(buttons != nullptr && buttons->button(QDialogButtonBox::Ok) != nullptr);
      buttons->button(QDialogButtonBox::Ok)->click();
      QCOMPARE(dialog->result(), int(QDialog::Accepted));
    });
    m_account->editItems({m_rootFeed, m_nestedFeed});

    QVariantHash root_settings;
    QVariantHash nested_settings;
    qApp->database()->worker()->read([&](const QSqlDatabase& db) {
      root_settings = DatabaseQueries::loadFeedCustomData(db, m_rootFeed);
      nested_settings = DatabaseQueries::loadFeedCustomData(db, m_nestedFeed);
    });
    QCOMPARE(root_settings.value(QSL("content_format"), -1).toInt(), 0);
    QCOMPARE(root_settings.value(QSL("article_download_timing"), -1).toInt(), 0);
    QCOMPARE(nested_settings.value(QSL("content_format"), -1).toInt(), 3);
    QCOMPARE(nested_settings.value(QSL("article_download_timing"), -1).toInt(), timing);
  };

  apply_timing(0); // Change the nested feed to during refresh.
  apply_timing(1); // Change it back to on open, leaving the Original feed's timing at refresh.
}

void TestFeedCloning::commandPaletteUsesActiveAccountActions() {
  select(m_rootFeed);
  qApp->loadDynamicShortcuts();
  QApplication::setActiveWindow(m_window.get());
  view()->setFocus();
  QTRY_VERIFY(view()->hasFocus());
  auto* opener = m_window->findChild<QAction*>(QSL("m_actionCommandPalette"));
  QVERIFY(opener != nullptr);
  QCOMPARE(opener->shortcut().toString(QKeySequence::PortableText), QSL("Ctrl+Shift+P"));
  QTest::keyClick(view(), Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);

  QPointer<SearchListPopup> popup = m_window->findChild<SearchListPopup*>();
  const auto close_popup = qScopeGuard([&popup]() {
    if (popup) {
      popup->hide();
    }
  });
  QTRY_VERIFY(popup && popup->isVisible());
  auto* editor = popup->findChild<QLineEdit*>();
  auto* results = popup->findChild<QListView*>();
  QVERIFY(editor != nullptr && results != nullptr);

  const auto search = [editor](const QString& query) {
    editor->clear();
    QTest::keyClicks(editor, query);
  };
  const auto find_rows = [results](const QString& title) {
    QList<QModelIndex> matches;
    const auto* model = results->model();

    for (int row = 0; row < model->rowCount(); ++row) {
      const auto index = model->index(row, 0);

      if (index.data(Qt::DisplayRole).toString() == title) {
        matches.append(index);
      }
    }

    return matches;
  };

  search(QSL("fetch all feeds"));
  QCOMPARE(find_rows(QSL("Fetch all feeds")).size(), 1);
  search(QSL("command palette"));
  QVERIFY(find_rows(opener->text()).isEmpty());
  // The selected account's add commands are the main ones, which show their shortcuts.
  struct AddCommand {
    QString query;
    QString mainActionName;
    QString mainTitle;
    QString accountTitle;
  };

  for (const auto& command :
       {AddCommand{QSL("add feed"), QSL("m_actionAddFeedIntoSelectedItem"), QSL("Add new feed"), QSL("Add feed")},
        AddCommand{QSL("add folder"),
                   QSL("m_actionAddCategoryIntoSelectedItem"),
                   QSL("Add new folder"),
                   QSL("Add folder")}}) {
    auto* main_action = m_window->findChild<QAction*>(command.mainActionName);
    QVERIFY(main_action != nullptr && !main_action->shortcut().isEmpty());
    search(command.query);
    QVERIFY(find_rows(command.accountTitle).isEmpty());
    const auto main_rows = find_rows(command.mainTitle);
    QCOMPARE(main_rows.size(), 1);
    QVERIFY(main_rows.first()
            .data(Qt::AccessibleDescriptionRole)
            .toString()
            .contains(main_action->shortcut().toString(QKeySequence::NativeText)));
  }

  search(QSL("import feeds"));
  const auto imports = find_rows(QSL("Import feeds"));
  QCOMPARE(imports.size(), 2);
  auto* other_account = m_otherFeed->account();
  const auto belongs_to_other = [other_account](const QModelIndex& index) {
    return index.data(Qt::AccessibleDescriptionRole).toString().contains(other_account->title());
  };
  const auto other_result = std::find_if(imports.cbegin(), imports.cend(), belongs_to_other);
  QVERIFY(other_result != imports.cend());
  const auto standard_result = other_result == imports.cbegin() ? imports.last() : imports.first();
  QVERIFY(standard_result.data(Qt::AccessibleDescriptionRole).toString().contains(m_account->title()));

  auto* other_import = other_account->serviceMenu().constFirst();
  QSignalSpy activation(other_import, &QAction::triggered);
  results->setCurrentIndex(*other_result);
  QVERIFY(popup->selectedId().has_value());
  QTest::keyClick(editor, Qt::Key_Return);
  QCOMPARE(activation.count(), 1);
  QVERIFY(!popup->isVisible());

  opener->trigger();
  QTRY_VERIFY(popup->isVisible());
  select(m_nestedFeed);
  QTRY_VERIFY(!popup->isVisible());
  QCOMPARE(activation.count(), 1);

  // The account hook and the selection hook both provide this action when its root is selected.
  select(other_account);
  QCoreApplication::processEvents();
  opener->trigger();
  QTRY_VERIFY(popup->isVisible());

  // Accounts outside the selection keep their own add commands.
  search(QSL("add feed"));
  const auto add_feed = find_rows(QSL("Add feed"));
  QCOMPARE(add_feed.size(), 1);
  QVERIFY(add_feed.first().data(Qt::AccessibleDescriptionRole).toString().contains(m_account->title()));

  search(QSL("import feeds"));
  const auto account_import = [&find_rows, &belongs_to_other]() {
    const auto rows = find_rows(QSL("Import feeds"));
    const auto row = std::find_if(rows.cbegin(), rows.cend(), belongs_to_other);
    return row == rows.cend() ? QModelIndex() : *row;
  };
  QVERIFY(account_import().flags().testFlag(Qt::ItemIsEnabled));

  QVERIFY(qApp->feedUpdateLock()->tryLock());
  const auto unlock = qScopeGuard([]() {
    qApp->feedUpdateLock()->unlock();
  });
  QTRY_VERIFY(account_import().isValid() && !account_import().flags().testFlag(Qt::ItemIsEnabled));
  const auto disabled_import = account_import();
  results->scrollTo(disabled_import);
  const auto hit = results->visualRect(disabled_import);
  QVERIFY(hit.isValid());
  QTest::mouseClick(results->viewport(), Qt::LeftButton, Qt::NoModifier, hit.center());
  QCOMPARE(activation.count(), 1);
}

void TestFeedCloning::commandPaletteUsesSavedOpacity() {
  auto* opener = m_window->findChild<QAction*>(QSL("m_actionCommandPalette"));
  auto* settings_action = m_window->findChild<QAction*>(QSL("m_actionSettings"));
  auto* popup = m_window->findChild<SearchListPopup*>();
  QVERIFY(opener != nullptr && settings_action != nullptr && popup != nullptr);
  const auto restore = qScopeGuard([popup]() {
    popup->hide();
    qApp->settings()->remove(GROUP(GUI), GUI::CommandPaletteOpacity);
  });

  opener->trigger();
  QTRY_VERIFY(popup->isVisible());
  QCOMPARE(popup->windowOpacity(), 1.0);
  popup->hide();

  QTimer::singleShot(0, m_window.get(), []() {
    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    QVERIFY(dialog != nullptr);
    const auto dismiss = qScopeGuard([dialog]() {
      if (dialog->isVisible()) {
        dialog->done(QDialog::Rejected);
      }
    });
    auto* sections = dialog->findChild<QListWidget*>(QSL("m_listSettings"));
    auto* buttons = dialog->findChild<QDialogButtonBox*>(QSL("m_buttonBox"));
    QVERIFY(sections != nullptr && buttons != nullptr);
    const auto interface_sections = sections->findItems(QSL("User interface"), Qt::MatchExactly);
    QCOMPARE(interface_sections.size(), 1);
    sections->setCurrentItem(interface_sections.constFirst());
    auto* opacity = dialog->findChild<QSpinBox*>(QSL("m_spinCommandPaletteOpacity"));
    QVERIFY(opacity != nullptr && opacity->isEnabled());
    QCOMPARE(opacity->value(), 100);
    opacity->setValue(80);
    buttons->button(QDialogButtonBox::Ok)->click();
  });
  settings_action->trigger();
  QCOMPARE(qApp->settings()->value(GROUP(GUI), GUI::CommandPaletteOpacity).toInt(), 80);

  opener->trigger();
  QTRY_VERIFY(popup->isVisible());
  QCOMPARE(popup->windowOpacity(), 0.8);
  popup->hide();

  qApp->settings()->setValue(GROUP(GUI), GUI::CommandPaletteOpacity, 100);
  opener->trigger();
  QTRY_VERIFY(popup->isVisible());
  QCOMPARE(popup->windowOpacity(), 1.0);
}

void TestFeedCloning::commandPaletteKeepsPinsInOrder() {
  auto* opener = m_window->findChild<QAction*>(QSL("m_actionCommandPalette"));
  auto* popup = m_window->findChild<SearchListPopup*>();
  QVERIFY(opener != nullptr && popup != nullptr);
  auto* editor = popup->findChild<QLineEdit*>();
  auto* results = popup->findChild<QListView*>();
  QVERIFY(editor != nullptr && results != nullptr);
  const auto cleanup = qScopeGuard([popup]() {
    popup->hide();
    qApp->settings()->remove(GROUP(GUI), GUI::CommandPalettePins);
  });
  opener->trigger();
  QTRY_VERIFY(popup->isVisible());

  editor->setText(QSL("fetch all feeds"));
  QCOMPARE(results->currentIndex().data().toString(), QSL("Fetch all feeds"));
  QTest::keyClick(editor, Qt::Key_Return, Qt::ShiftModifier);
  QVERIFY(popup->isVisible());

  editor->setText(QSL("import feeds"));
  const auto* model = results->model();
  QCOMPARE(model->rowCount(), 2);
  const auto first = model->index(0, 0);
  const auto standard_import = first.data(Qt::AccessibleDescriptionRole).toString().contains(m_account->title())
    ? first : model->index(1, 0);
  results->setCurrentIndex(standard_import);
  QTest::keyClick(editor, Qt::Key_Return, Qt::ShiftModifier);
  QVERIFY(popup->isVisible());
  QVERIFY(results->currentIndex().data(Qt::AccessibleDescriptionRole).toString().endsWith(QSL(", Pinned")));

  const QStringList expected{QSL("m_actionUpdateAllItems"), QSL("std-rss/1/import-feeds")};
  QFile profile(qApp->settings()->fileName());
  QVERIFY(profile.open(QIODevice::ReadOnly));
  QTemporaryFile snapshot;
  QVERIFY(snapshot.open());
  QVERIFY(snapshot.write(profile.readAll()) > 0);
  snapshot.close();
  profile.close();
  QSettings saved(snapshot.fileName(), QSettings::IniFormat);
  saved.beginGroup(GROUP(GUI));
  QCOMPARE(saved.value(GUI::CommandPalettePins).toStringList(), expected);

  popup->hide();
  opener->trigger();
  QTRY_VERIFY(popup->isVisible());
  QCOMPARE(model->index(0, 0).data().toString(), QSL("Pinned"));
  QCOMPARE(model->index(1, 0).data().toString(), QSL("Fetch all feeds"));
  QCOMPARE(model->index(2, 0).data().toString(), QSL("Import feeds"));
  QCOMPARE(model->match(model->index(0, 0), Qt::DisplayRole, QSL("Fetch all feeds"), -1, Qt::MatchExactly).size(), 1);

  {
    QVERIFY(qApp->feedUpdateLock()->tryLock());
    const auto unlock = qScopeGuard([]() {
      qApp->feedUpdateLock()->unlock();
    });
    QTRY_VERIFY(model->match(model->index(0, 0), Qt::DisplayRole, QSL("Import feeds"), -1, Qt::MatchExactly).isEmpty());
    QCOMPARE(qApp->settings()->value(GROUP(GUI), GUI::CommandPalettePins).toStringList(), expected);
  }
  QTRY_COMPARE(model->index(2, 0).data().toString(), QSL("Import feeds"));

  const QRect pin_row = results->visualRect(model->index(2, 0));
  QTest::mouseClick(results->viewport(),
                    Qt::LeftButton,
                    Qt::NoModifier,
                    QPoint(pin_row.right() - 8, pin_row.center().y()));
  QVERIFY(popup->isVisible());
  QCOMPARE(qApp->settings()->value(GROUP(GUI), GUI::CommandPalettePins).toStringList(), QStringList{expected.first()});
}

void TestFeedCloning::metadataActionsKeepTheirSelection() {
  QTemporaryFile source;
  QVERIFY(source.open());
  QVERIFY(source.write("<rss version=\"2.0\"><channel><title>Local metadata</title></channel></rss>") > 0);
  source.close();
  m_rootFeed->setSource(source.fileName());

  QObject first_owner;
  QObject second_owner;
  auto* first = metadataAction(m_account, m_rootFeed, first_owner);
  auto* second = metadataAction(m_account, m_nestedFeed, second_owner);
  QVERIFY(first != nullptr && second != nullptr);
  QVERIFY(first != second);

  const QString nested_title = m_nestedFeed->title();
  first->trigger();
  QCOMPARE(m_rootFeed->title(), QSL("Local metadata"));
  QCOMPARE(m_nestedFeed->title(), nested_title);
  QVERIFY(!qApp->feedUpdateLock()->isLocked());
}

void TestFeedCloning::metadataActionSurvivesTargetRemoval() {
  QObject owner;
  auto* action = metadataAction(m_account, m_nestedFeed, owner);
  QVERIFY(action != nullptr);

  const QPointer<Feed> target(m_nestedFeed);
  qApp->feedReader()->feedsModel()->removeItem(m_nestedFeed, false);
  m_nestedFeed = nullptr;
  QVERIFY(target.isNull());

  action->trigger();
  QVERIFY(!qApp->feedUpdateLock()->isLocked());
}

void TestFeedCloning::metadataFetchSurvivesTargetRemoval() {
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));

  auto settings = m_rootFeed->customDatabaseData();
  settings[QSL("source_type")] = 0; // URL
  m_rootFeed->setCustomDatabaseData(settings);
  m_rootFeed->setSource(QSL("http://127.0.0.1:%1/feed.xml").arg(server.serverPort()));
  const QPointer<Feed> target(m_rootFeed);
  const int feed_id = target->id();
  const QString original_title = target->title();
  connect(&server, &QTcpServer::newConnection, &server, [&]() {
    auto* socket = server.nextPendingConnection();
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    connect(socket, &QTcpSocket::readyRead, socket, [&, socket]() {
      if (!socket->peek(socket->bytesAvailable()).contains("\r\n\r\n")) {
        return;
      }

      socket->readAll();

      if (target != nullptr) {
        qApp->feedReader()->feedsModel()->removeItem(target, false);
        m_rootFeed = nullptr;
      }

      const QByteArray body =
        "<rss version=\"2.0\"><channel><title>Late metadata</title><description>Test</description>"
        "<item><title>Test</title><description>Test</description></item></channel></rss>";
      socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/rss+xml\r\nConnection: close\r\nContent-Length: " +
                    QByteArray::number(body.size()) + "\r\n\r\n" + body);
      socket->disconnectFromHost();
    });
  });

  QObject owner;
  auto* action = metadataAction(m_account, target, owner);
  QVERIFY(action != nullptr);
  action->trigger();
  QVERIFY(target.isNull());
  QVERIFY(!qApp->feedUpdateLock()->isLocked());

  const auto saved_title = qApp->database()->worker()->read<QString>([feed_id](const QSqlDatabase& db) {
    SqlQuery query(db);
    query.exec(QSL("SELECT title FROM Feeds WHERE id = %1;").arg(feed_id));
    return query.next() ? query.value(0).toString() : QString();
  });
  QCOMPARE(saved_title, original_title);
}

void TestFeedCloning::deletingAccountRemovesItsPalettePins() {
  auto* settings = qApp->settings();
  const QStringList remaining{QSL("m_actionSettings"), QSL("std-rss/11/import-feeds")};
  settings->setValue(GROUP(GUI), GUI::CommandPalettePins, remaining + QStringList{QSL("std-rss/1/import-feeds")});
  const QPointer<ServiceRoot> account(m_account);
  m_account->deleteItem();
  QVERIFY(account.isNull());
  QCOMPARE(settings->value(GROUP(GUI), GUI::CommandPalettePins).toStringList(), remaining);
}

void TestFeedCloning::cleanupTestCase() {
  if (m_window != nullptr) {
    m_window->hide();
    QCoreApplication::processEvents();
    m_window.reset();
  }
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

  QDir().mkpath(directory.filePath(QSL(APP_CFG_PATH)));
  QSettings settings(directory.filePath(QSL(APP_CFG_PATH) + QL1C('/') + QSL(APP_CFG_FILE)), QSettings::IniFormat);
  settings.setValue(GROUP(General) + QL1C('/') + General::Language, QSL("en_US"));
  settings.setValue(GROUP(General) + QL1C('/') + General::ShowSplashScreen, false);
  settings.setValue(GROUP(General) + QL1C('/') + General::UpdateOnStartup, false);
  settings.setValue(GROUP(GUI) + QL1C('/') + GUI::UseTrayIcon, false);
  settings.setValue(GROUP(GUI) + QL1C('/') + GUI::UseToastNotifications, false);
  settings.setValue(GROUP(Feeds) + QL1C('/') + Feeds::FeedsUpdateOnStartup, false);
  settings.setValue(GROUP(Feeds) + QL1C('/') + Feeds::AutoUpdateEnabled, false);
  settings.sync();
  const QStringList arguments{QString::fromLocal8Bit(argv[0]),
                              QSL("--data"),
                              directory.path(),
                              QSL("--no-single-instance"),
                              QSL("--force-text-browser")};
  Application application(QSL("rssguard-feed-cloning-test"), argc, argv, arguments);
  application.setQuitOnLastWindowClosed(false);
  application.setFeedReader(new FeedReader(&application));
  TestFeedCloning tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "test_feedcloning.moc"
