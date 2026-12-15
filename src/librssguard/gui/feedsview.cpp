// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/feedsview.h"

#include "core/feedsmodel.h"
#include "core/feedsproxymodel.h"
#include "definitions/definitions.h"
#include "gui/dialogs/formmain.h"
#include "gui/messagebox.h"
#include "gui/reusable/styleditemdelegate.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/mutex.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "miscellaneous/skinfactory.h"
#include "miscellaneous/textfactory.h"
#include "qtlinq/qtlinq.h"
#include "services/abstract/feed.h"
#include "services/abstract/gui/formaccountdetails.h"
#include "services/abstract/rootitem.h"
#include "services/abstract/serviceroot.h"

#include <algorithm>

#include <QClipboard>
#include <QContextMenuEvent>
#include <QHeaderView>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QScrollBar>
#include <QTimer>

FeedsView::FeedsView(QWidget* parent)
  : BaseTreeView(parent), m_dontSaveExpandState(false),
    m_delegate(new StyledItemDelegate(qApp->settings()->value(GROUP(GUI), SETTING(GUI::HeightRowFeeds)).toInt(),
                                      -1,
                                      this)),
    m_columnsAdjusted(false), m_ignoreItemSelectionChange(false) {
  setObjectName(QSL("FeedsView"));

  // Allocate models.
  m_sourceModel = qApp->feedReader()->feedsModel();
  m_proxyModel = qApp->feedReader()->feedsProxyModel();

  // Connections.
  connect(header(), &QHeaderView::geometriesChanged, this, &FeedsView::adjustColumns);
  connect(&m_expansionDelayer, &QTimer::timeout, this, &FeedsView::reloadDelayedExpansions);
  connect(m_sourceModel, &FeedsModel::itemExpandRequested, this, &FeedsView::onItemExpandRequested);
  connect(header(), &QHeaderView::sortIndicatorChanged, this, &FeedsView::saveSortState);
  connect(m_proxyModel,
          &FeedsProxyModel::requireItemValidationAfterDragDrop,
          this,
          &FeedsView::validateItemAfterDragDrop);
  connect(m_proxyModel, &FeedsProxyModel::indexNotFilteredOutAnymore, this, &FeedsView::reloadItemExpandState);
  connect(this, &FeedsView::expanded, this, &FeedsView::onIndexExpanded);
  connect(this, &FeedsView::collapsed, this, &FeedsView::onIndexCollapsed);

  m_searchExpansionDelayer.setSingleShot(true);
  m_searchExpansionDelayer.setInterval(200);
  connect(&m_searchExpansionDelayer, &QTimer::timeout, this, [this]() {
    if (m_proxyModel->filterRegularExpression().pattern().isEmpty()) {
      loadAllExpandStates();
    }
    else {
      m_dontSaveExpandState = true;
      expandAll();
      m_dontSaveExpandState = false;
    }

    const auto selected_rows = selectionModel()->selectedRows();
    if (!selected_rows.isEmpty()) {
      scrollTo(selected_rows.constFirst(),
               qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::KeepCursorInCenter)).toBool()
                 ? QAbstractItemView::ScrollHint::PositionAtCenter
                 : QAbstractItemView::ScrollHint::EnsureVisible);
    }
  });

  setModel(m_proxyModel);
  setupAppearance();
}

FeedsView::~FeedsView() {
  qDebugNN << LOGSEC_GUI << "Destroying FeedsView instance.";
}

void FeedsView::reloadFontSettings() {
  m_sourceModel->setupFonts();
  setUniformRowHeights(qApp->settings()->value(GROUP(GUI), SETTING(GUI::HeightRowFeeds)).toInt() > 0 ||
                       m_sourceModel->hasUniformFontHeights());
  scheduleDelayedItemsLayout();
}

void FeedsView::setSortingEnabled(bool enable) {
  disconnect(header(), &QHeaderView::sortIndicatorChanged, this, &FeedsView::saveSortState);
  QTreeView::setSortingEnabled(enable);
  connect(header(), &QHeaderView::sortIndicatorChanged, this, &FeedsView::saveSortState);
}

QList<Feed*> FeedsView::selectedFeeds(bool recursive) const {
  return qlinq::from(selectedItems())
    .selectMany([recursive](RootItem* it) {
      return it->getSubTreeFeeds(recursive);
    })
    .distinct()
    .toList();
}

RootItem* FeedsView::selectedItem() const {
  const QModelIndexList selected_rows = selectionModel()->selectedRows();
  const QModelIndex current_row = currentIndex();

  if (selected_rows.isEmpty()) {
    return nullptr;
  }
  else {
    RootItem* selected_item = m_sourceModel->itemForIndex(m_proxyModel->mapToSource(selected_rows.at(0)));

    if (selected_rows.size() == 1) {
      return selected_item;
    }

    auto selected_items = qlinq::from(selected_rows).select([this](const QModelIndex& idx) {
      return m_sourceModel->itemForIndex(m_proxyModel->mapToSource(idx));
    });

    RootItem* current_item = m_sourceModel->itemForIndex(m_proxyModel->mapToSource(current_row));

    if (std::find(selected_items.begin(), selected_items.end(), current_item) != selected_items.end()) {
      return current_item;
    }
    else {
      return selected_items.first();
    }
  }
}

QList<RootItem*> FeedsView::selectedItems() const {
  const QModelIndexList selected_rows = selectionModel()->selectedRows();

  return qlinq::from(selected_rows)
    .select([this](const QModelIndex& idx) {
      return m_sourceModel->itemForIndex(m_proxyModel->mapToSource(idx));
    })
    .toList();
}

void FeedsView::copyUrlOfSelectedFeeds() const {
  auto feeds = selectedFeeds(true);
  QStringList urls;

  for (const auto* feed : std::as_const(feeds)) {
    if (!feed->source().isEmpty()) {
      urls << feed->source();
    }
  }

  if (QGuiApplication::clipboard() != nullptr && !urls.isEmpty()) {
    QGuiApplication::clipboard()->setText(urls.join(TextFactory::newline()), QClipboard::Mode::Clipboard);
  }
}

void FeedsView::sortByColumn(int column, Qt::SortOrder order) {
  const int old_column = header()->sortIndicatorSection();
  const Qt::SortOrder old_order = header()->sortIndicatorOrder();

  if (column == old_column && order == old_order) {
    m_proxyModel->sort(column, order);
  }
  else {
    QTreeView::sortByColumn(column, order);
  }
}

void FeedsView::addFeedIntoSelectedAccount() {
  RootItem* selected = selectedItem();

  if (selected != nullptr) {
    ServiceRoot* root = selected->account();

    if (root->supportsFeedAdding()) {
      root->addNewFeed(selected, QGuiApplication::clipboard()->text(QClipboard::Mode::Clipboard));
    }
    else {
      qApp->showGuiMessage(Notification::Event::GeneralEvent,
                           {tr("Not supported by account"),
                            tr("Selected account does not support adding of new feeds."),
                            QSystemTrayIcon::MessageIcon::Warning});
    }
  }
}

void FeedsView::addCategoryIntoSelectedAccount() {
  RootItem* selected = selectedItem();

  if (selected != nullptr) {
    ServiceRoot* root = selected->account();

    if (root->supportsCategoryAdding()) {
      root->addNewCategory(selected);
    }
    else {
      qApp->showGuiMessage(Notification::Event::GeneralEvent,
                           {tr("Not supported by account"),
                            tr("Selected account does not support adding of new folders."),
                            QSystemTrayIcon::MessageIcon::Warning});
    }
  }
}

void FeedsView::expandCollapseCurrentItem(bool recursive) {
  if (selectionModel()->selectedRows().size() == 1) {
    QModelIndex index = selectionModel()->selectedRows().at(0);

    if (!model()->index(0, 0, index).isValid() && index.parent().isValid()) {
      setCurrentIndex(index.parent());
      index = index.parent();
    }

    if (recursive) {
      QList<QModelIndex> to_process = {index};
      bool expa = !isExpanded(index);

      while (!to_process.isEmpty()) {
        auto idx = to_process.takeFirst();

        if (idx.isValid()) {
          setExpanded(idx, expa);

          for (int i = 0; i < m_proxyModel->rowCount(idx); i++) {
            auto new_idx = m_proxyModel->index(i, 0, idx);

            if (new_idx.isValid()) {
              to_process << new_idx;
            }
          }
        }
        else {
          break;
        }
      }
    }
    else {
      isExpanded(index) ? collapse(index) : expand(index);
    }
  }
}

void FeedsView::updateSelectedItems() {
  auto sel_feeds = selectedFeeds(true);
  auto sel_items = selectedItems();
  bool one_specific_feed_selected = sel_items.size() == 1 && sel_items.constFirst()->kind() == RootItem::Kind::Feed;

  qApp->feedReader()->updateFeeds(sel_feeds, one_specific_feed_selected);
}

void FeedsView::clearSelectedItems() {
  if (MsgBox::show({},
                   QMessageBox::Icon::Question,
                   tr("Are you sure?"),
                   tr("Do you really want to clean all articles from selected items?"),
                   {},
                   {},
                   QMessageBox::StandardButton::Yes | QMessageBox::StandardButton::No,
                   QMessageBox::StandardButton::Yes,
                   QSL("clear_selected_feeds")) != QMessageBox::StandardButton::Yes) {
    return;
  }

  try {
    for (auto* it : selectedItems()) {
      m_sourceModel->markItemCleared(it, false);
    }
  }
  catch (const ApplicationException& ex) {
    qCriticalNN << LOGSEC_CORE << "Cannot clear items:" << NONQUOTE_W_SPACE_DOT(ex.message());
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Cannot clear items"),
                                    tr("Failed to clear items: %1.").arg(ex.message()),
                                    QSystemTrayIcon::MessageIcon::Critical),
                         GuiMessageDestination(true, true));
  }
}

void FeedsView::purgeSelectedFeeds() {
  if (MsgBox::show({},
                   QMessageBox::Icon::Question,
                   tr("Are you sure?"),
                   tr("Do you really want to purge all non-important articles from selected feeds?"),
                   {},
                   {},
                   QMessageBox::StandardButton::Yes | QMessageBox::StandardButton::No,
                   QMessageBox::StandardButton::Yes,
                   QSL("purge_selected_feeds")) != QMessageBox::StandardButton::Yes) {
    return;
  }

  try {
    m_sourceModel->purgeArticles(selectedFeeds(true));
  }
  catch (const ApplicationException& ex) {
    qCriticalNN << LOGSEC_CORE << "Cannot purge feeds:" << NONQUOTE_W_SPACE_DOT(ex.message());
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Cannot purge feeds"),
                                    tr("Failed to purge feeds: %1.").arg(ex.message()),
                                    QSystemTrayIcon::MessageIcon::Critical),
                         GuiMessageDestination(true, true));
  }
}

void FeedsView::enableDisableSelectedFeeds() {
  auto feeds = selectedFeeds(true);

  if (feeds.isEmpty()) {
    return;
  }

  auto resp = feeds.size() == 1 ? QMessageBox::StandardButton::Yes
                                : MsgBox::show({},
                                               QMessageBox::Icon::Question,
                                               tr("Enable or disable feeds"),
                                               tr("You selected multiple feeds to enable/disable them."),
                                               tr("Do you really want to enable or disable selected feeds?"),
                                               {},
                                               QMessageBox::StandardButton::Yes | QMessageBox::StandardButton::No,
                                               QMessageBox::StandardButton::Yes,
                                               QSL("enable_disable_feeds"));

  if (resp != QMessageBox::StandardButton::Yes) {
    return;
  }

  for (Feed* feed : std::as_const(feeds)) {
    feed->setIsSwitchedOff(!feed->isSwitchedOff());

    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::createOverwriteFeed(db, feed, feed->account()->accountId(), feed->parent()->id());
    });
  }

  m_sourceModel->reloadWholeLayout();
}

void FeedsView::clearAllItems() {
  if (MsgBox::show({},
                   QMessageBox::Icon::Question,
                   tr("Are you sure?"),
                   tr("Do you really want to clean all articles from selected items?"),
                   {},
                   {},
                   QMessageBox::StandardButton::Yes | QMessageBox::StandardButton::No,
                   QMessageBox::StandardButton::Yes,
                   QSL("clear_all_feeds")) != QMessageBox::StandardButton::Yes) {
    return;
  }

  try {
    m_sourceModel->markItemCleared(m_sourceModel->rootItem(), false);
  }
  catch (const ApplicationException& ex) {
    qCriticalNN << LOGSEC_CORE << "Cannot clear items:" << NONQUOTE_W_SPACE_DOT(ex.message());
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Cannot clear items"),
                                    tr("Failed to clear items: %1.").arg(ex.message()),
                                    QSystemTrayIcon::MessageIcon::Critical),
                         GuiMessageDestination(true, true));
  }
}

void FeedsView::editItems(const QList<RootItem*>& items) {
  if (!qApp->feedUpdateLock()->tryLock()) {
    // Lock was not obtained because
    // it is used probably by feed updater or application
    // is quitting.
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot edit item"),
                          tr("Selected item cannot be edited because another critical operation is ongoing."),
                          QSystemTrayIcon::MessageIcon::Warning});

    // Thus, cannot delete and quit the method.
    return;
  }

  if (items.isEmpty()) {
    qApp->feedUpdateLock()->unlock();
    return;
  }

  auto editable_items = qlinq::from(items)
                          .where([](RootItem* it) {
                            return it->canBeEdited();
                          })
                          .distinct();

  if (editable_items.isEmpty()) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot edit items"),
                          tr("Selected items cannot be edited. This is not supported (yet)."),
                          QSystemTrayIcon::MessageIcon::Critical});

    qApp->feedUpdateLock()->unlock();
    return;
  }

  // We also check if items are from single account, if not we end.
  auto distinct_accounts = editable_items
                             .select([](RootItem* it) {
                               return it->account();
                             })
                             .distinct();

  if (distinct_accounts.size() != 1) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot edit items"),
                          tr("%1 does not support batch editing of items from multiple accounts.").arg(QSL(APP_NAME)),
                          QSystemTrayIcon::MessageIcon::Critical});

    qApp->feedUpdateLock()->unlock();
    return;
  }

  auto distinct_types = editable_items
                          .select([](RootItem* it) {
                            return it->kind();
                          })
                          .distinct();

  if (distinct_types.size() != 1) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot edit items"),
                          tr("%1 does not support batch editing of items of varying types.").arg(QSL(APP_NAME)),
                          QSystemTrayIcon::MessageIcon::Critical});

    qApp->feedUpdateLock()->unlock();
    return;
  }

  if (editable_items.size() < items.size()) {
    // Some items are not editable.
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot edit some items"),
                          tr("Some of selected items cannot be edited. Proceeding to edit the rest."),
                          QSystemTrayIcon::MessageIcon::Warning});
  }

  distinct_accounts.first()->editItems(editable_items.toList());

  // Changes are done, unlock the update master lock.
  qApp->feedUpdateLock()->unlock();
}

void FeedsView::editChildFeeds() {
  auto items = selectedFeeds(false);

  if (!items.isEmpty()) {
    auto root_items = qlinq::from(items).ofType<RootItem*>().toList();

    editItems(root_items);
  }
}

void FeedsView::editRecursiveFeeds() {
  auto items = selectedFeeds(true);

  if (!items.isEmpty()) {
    auto root_items = qlinq::from(items).ofType<RootItem*>().toList();

    editItems(root_items);
  }
}

void FeedsView::changeFilter(FeedsProxyModel::FeedListFilter filter, FilteringProxyModel::FilterMatchMode mode) {
  m_proxyModel->setFeedListFilter(filter, mode);

  QTimer::singleShot(0, this, &FeedsView::loadAllExpandStates);

  QTimer::singleShot(1000, this, [this]() {
    if (!selectionModel()->selectedRows().isEmpty()) {
      scrollTo(selectionModel()->selectedRows().at(0),
               qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::KeepCursorInCenter)).toBool()
                 ? QAbstractItemView::ScrollHint::PositionAtCenter
                 : QAbstractItemView::ScrollHint::EnsureVisible);
    }
  });
}

void FeedsView::editSelectedItems() {
  editItems(selectedItems());
}

void FeedsView::deleteSelectedItem() {
  if (!qApp->feedUpdateLock()->tryLock()) {
    // Lock was not obtained because
    // it is used probably by feed updater or application
    // is quitting.
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot delete item"),
                          tr("Selected item cannot be deleted because another critical operation is ongoing."),
                          QSystemTrayIcon::MessageIcon::Warning});

    // Thus, cannot delete and quit the method.
    return;
  }

  /*
  if (!currentIndex().isValid()) {
    qApp->feedUpdateLock()->unlock();
    return;
  }
  */

  QList<RootItem*> selected_items = selectedItems();
  QList<RootItem*> deletable_items = qlinq::from(selected_items)
                                       .where([](RootItem* it) {
                                         return it->canBeDeleted();
                                       })
                                       .toList();

  if (deletable_items.isEmpty()) {
    qApp->feedUpdateLock()->unlock();
    return;
  }

  if (deletable_items.size() < selected_items.size()) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Some items won't be deleted"),
                                    tr("Some selected items will not be deleted, because they cannot be deleted."),
                                    QSystemTrayIcon::MessageIcon::Warning));
  }

  const auto item_kind_name = [](RootItem::Kind kind) {
    switch (kind) {
      case RootItem::Kind::Feed:
        return tr("feed");
      case RootItem::Kind::Category:
        return tr("category");
      case RootItem::Kind::ServiceRoot:
        return tr("account");
      case RootItem::Kind::Label:
        return tr("label");
      case RootItem::Kind::Probe:
        return tr("probe");
      default:
        return tr("item");
    }
  };

  // Only traverse top-level selections so that descendants selected together
  // with their parent are not counted more than once.
  QList<RootItem*> deletion_roots;

  for (RootItem* item : deletable_items) {
    const bool covered_by_selected_parent =
      std::any_of(deletable_items.cbegin(), deletable_items.cend(), [item](const RootItem* other) {
        return other != item && item->isChildOf(other);
      });

    if (!covered_by_selected_parent) {
      deletion_roots.append(item);
    }
  }

  int child_feed_count = 0;
  int child_category_count = 0;

  for (RootItem* root : std::as_const(deletion_roots)) {
    QList<RootItem*> descendants = root->childItems();

    while (!descendants.isEmpty()) {
      RootItem* descendant = descendants.takeLast();

      if (descendant->kind() == RootItem::Kind::Feed) {
        child_feed_count++;
      }
      else if (descendant->kind() == RootItem::Kind::Category) {
        child_category_count++;
      }

      descendants.append(descendant->childItems());
    }
  }

  QStringList deletion_details;

  if (deletable_items.size() == 1) {
    const RootItem* item = deletable_items.constFirst();

    deletion_details.append(tr("<li><b>Item:</b> %1</li>").arg(item->title().toHtmlEscaped()));
    deletion_details.append(tr("<li><b>Type:</b> %1</li>").arg(item_kind_name(item->kind())));
  }
  else {
    QList<RootItem::Kind> selected_kind_order;

    for (const RootItem* item : deletable_items) {
      if (!selected_kind_order.contains(item->kind())) {
        selected_kind_order.append(item->kind());
      }
    }

    QStringList selected_kinds;

    for (RootItem::Kind kind : std::as_const(selected_kind_order)) {
      const int kind_count =
        std::count_if(deletable_items.cbegin(), deletable_items.cend(), [kind](const RootItem* item) {
          return item->kind() == kind;
        });

      selected_kinds.append(QSL("%1 (%2)").arg(item_kind_name(kind)).arg(kind_count));
    }

    deletion_details.append(tr("<li><b>Selected items:</b> %1</li>").arg(deletable_items.size()));
    deletion_details.append(tr("<li><b>Types:</b> %1</li>").arg(selected_kinds.join(QSL(", "))));
  }

  deletion_details.append(tr("<li><b>Child feeds:</b> %1</li>").arg(child_feed_count));
  deletion_details.append(tr("<li><b>Child categories:</b> %1</li>").arg(child_category_count));

  const QString deletion_summary = tr("<p>You are about to completely delete the selected item(s).</p><ul>%1</ul>")
                                     .arg(deletion_details.join(QString()));

  // Ask user first.
  if (MsgBox::show({},
                   QMessageBox::Icon::Question,
                   tr("Deleting %n items", nullptr, int(deletable_items.size())),
                   deletion_summary,
                   tr("Are you sure?"),
                   QString(),
                   QMessageBox::StandardButton::Yes | QMessageBox::StandardButton::No,
                   QMessageBox::StandardButton::Yes,
                   QSL("delete_selected_items")) == QMessageBox::StandardButton::No) {
    // User refused.
    qApp->feedUpdateLock()->unlock();
    return;
  }

  auto pointed_items = qlinq::from(deletable_items)
                         .select([](RootItem* it) {
                           return QPointer<RootItem>(it);
                         })
                         .toList();

  try {
    /*
    FormProgressWorker worker(qApp->mainFormWidget());

    worker.doSingleWork(
      tr("Deleting %n items", nullptr, pointed_items.size()),
      true,
      [&](QFutureWatcher<void>& rprt) {
        int progress = 0;
        emit rprt.progressRangeChanged(0, pointed_items.size() - 1);
        for (const QPointer<RootItem>& pnt : pointed_items) {
          if (pnt.isNull()) {
            continue;
          }

          pnt->deleteItem();
          emit rprt.progressValueChanged(++progress);
        }
      },
      [](int progress) {
        return tr("Deleted %n items...", nullptr, progress);
      });
    */

    for (const QPointer<RootItem>& pnt : pointed_items) {
      if (pnt.isNull()) {
        continue;
      }

      pnt->deleteItem();
    }

    m_sourceModel->reloadCountsOfWholeModel();
  }
  catch (const ApplicationException& ex) {
    qCriticalNN << LOGSEC_CORE << "Failed to delete item:" << NONQUOTE_W_SPACE_DOT(ex.message());
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Cannot delete item"),
                                    tr("Failed to delete selected item: %1.").arg(ex.message()),
                                    QSystemTrayIcon::MessageIcon::Critical),
                         GuiMessageDestination(true, true));
  }

  // Changes are done, unlock the update master lock.
  qApp->feedUpdateLock()->unlock();
}

void FeedsView::moveSelectedItemUp() {
  auto its = qlinq::from(selectedItems()).orderBy([](RootItem* it) {
    return it->sortOrder();
  });

  for (RootItem* it : its) {
    m_sourceModel->changeSortOrder(it, false, false, it->sortOrder() - 1);
  }

  m_proxyModel->invalidate();
}

void FeedsView::moveSelectedItemDown() {
  auto its = qlinq::from(selectedItems()).orderByDescending([](RootItem* it) {
    return it->sortOrder();
  });

  for (RootItem* it : its) {
    m_sourceModel->changeSortOrder(it, false, false, it->sortOrder() + 1);
  }

  m_proxyModel->invalidate();
}

void FeedsView::moveSelectedItemTop() {
  for (RootItem* it : selectedItems()) {
    m_sourceModel->changeSortOrder(it, true, false);
  }

  m_proxyModel->invalidate();
}

void FeedsView::moveSelectedItemBottom() {
  for (RootItem* it : selectedItems()) {
    m_sourceModel->changeSortOrder(it, false, true);
  }

  m_proxyModel->invalidate();
}

void FeedsView::rearrangeCategoriesOfSelectedItem() {
  if (MsgBox::show({},
                   QMessageBox::Icon::Question,
                   tr("Rearrange subfolders alphabetically"),
                   tr("Do you really want to rearrange the subfolders of selected items alphabetically? "
                      "This action cannot be undone."),
                   {},
                   {},
                   QMessageBox::StandardButton::Yes | QMessageBox::StandardButton::No,
                   QMessageBox::StandardButton::No) != QMessageBox::StandardButton::Yes) {
    return;
  }

  for (RootItem* it : selectedItems()) {
    m_sourceModel->sortDirectDescendants(it, RootItem::Kind::Category);
  }

  m_proxyModel->invalidate();
}

void FeedsView::rearrangeFeedsOfSelectedItem() {
  if (MsgBox::show({},
                   QMessageBox::Icon::Question,
                   tr("Rearrange feeds alphabetically"),
                   tr("Do you really want to rearrange the feeds of selected items alphabetically? "
                      "This action cannot be undone."),
                   {},
                   {},
                   QMessageBox::StandardButton::Yes | QMessageBox::StandardButton::No,
                   QMessageBox::StandardButton::No) != QMessageBox::StandardButton::Yes) {
    return;
  }

  for (RootItem* it : selectedItems()) {
    m_sourceModel->sortDirectDescendants(it, RootItem::Kind::Feed);
  }

  m_proxyModel->invalidate();
}

void FeedsView::markSelectedItemReadStatus(RootItem::ReadStatus read) {
  try {
    for (RootItem* it : selectedItems()) {
      m_sourceModel->markItemRead(it, read);
    }
  }
  catch (const ApplicationException& ex) {
    qCriticalNN << LOGSEC_CORE << "Cannot mark item read unread:" << NONQUOTE_W_SPACE_DOT(ex.message());
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Cannot mark item read unread"),
                                    tr("Failed to mark item read or unread: %1.").arg(ex.message()),
                                    QSystemTrayIcon::MessageIcon::Critical),
                         GuiMessageDestination(true, true));
  }
}

void FeedsView::markSelectedItemRead() {
  markSelectedItemReadStatus(RootItem::ReadStatus::Read);
}

void FeedsView::markSelectedItemUnread() {
  markSelectedItemReadStatus(RootItem::ReadStatus::Unread);
}

void FeedsView::markAllItemsReadStatus(RootItem::ReadStatus read) {
  try {
    m_sourceModel->markItemRead(m_sourceModel->rootItem(), read);
  }
  catch (const ApplicationException& ex) {
    qCriticalNN << LOGSEC_CORE << "Cannot mark item read unread:" << NONQUOTE_W_SPACE_DOT(ex.message());
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Cannot mark item read unread"),
                                    tr("Failed to mark item read or unread: %1.").arg(ex.message()),
                                    QSystemTrayIcon::MessageIcon::Critical),
                         GuiMessageDestination(true, true));
  }
}

void FeedsView::markAllItemsRead() {
  auto res = MsgBox::show({},
                          QMessageBox::Icon::Question,
                          tr("Mark everything as read"),
                          tr("Do you really want to mark everything as read?"),
                          {},
                          {},
                          QMessageBox::StandardButton::Yes | QMessageBox::StandardButton::No,
                          QMessageBox::StandardButton::Yes,
                          QSL("mark_everything_read"));

  if (res != QMessageBox::StandardButton::Yes) {
    return;
  }

  markAllItemsReadStatus(RootItem::ReadStatus::Read);
}

void FeedsView::selectNextItem() {
  QModelIndex index_next = moveCursor(QAbstractItemView::CursorAction::MoveDown, Qt::KeyboardModifier::NoModifier);

  if (index_next.isValid()) {
    setCurrentIndex(index_next);
    // scrollTo(index_next, QAbstractItemView::ScrollHint::EnsureVisible);
  }

  setFocus();
}

void FeedsView::selectPreviousItem() {
  QModelIndex index_previous = moveCursor(QAbstractItemView::CursorAction::MoveUp, Qt::KeyboardModifier::NoModifier);

  if (index_previous.isValid()) {
    setCurrentIndex(index_previous);
    // scrollTo(index_previous, QAbstractItemView::ScrollHint::EnsureVisible);
  }

  setFocus();
}

QList<QPersistentModelIndex> FeedsView::unreadItemsAfter(const QModelIndex& start_index) const {
  QList<QPersistentModelIndex> before_start;
  QList<QPersistentModelIndex> after_start;
  bool passed_start = !start_index.isValid();
  const auto visit_children = [this, &start_index, &passed_start, &before_start, &after_start](
                                const auto& visit, const QModelIndex& parent) -> void {
    for (int row = 0; row < m_proxyModel->rowCount(parent); ++row) {
      const auto index = m_proxyModel->index(row, 0, parent);

      if (index == start_index) {
        passed_start = true;
      }

      if (m_proxyModel->hasChildren(index)) {
        visit(visit, index);
      }
      else if (index != start_index &&
               m_sourceModel->itemForIndex(m_proxyModel->mapToSource(index))->countOfUnreadMessages() > 0) {
        (passed_start ? after_start : before_start).append(QPersistentModelIndex(index));
      }
    }
  };

  visit_children(visit_children, {});
  after_start += before_start;
  return after_start;
}

void FeedsView::switchVisibility() {
  setVisible(!isVisible());
}

void FeedsView::drawBranches(QPainter* painter, const QRect& rect, const QModelIndex& index) const {
  if (!rootIsDecorated()) {
    painter->save();
    painter->setOpacity(0.0);
  }

  QTreeView::drawBranches(painter, rect, index);

  if (!rootIsDecorated()) {
    painter->restore();
  }
}

void FeedsView::searchItems(SearchLineEdit::SearchMode mode,
                            Qt::CaseSensitivity sensitivity,
                            int custom_criteria,
                            const QString& phrase) {
  qDebugNN << LOGSEC_GUI << "Running search of feeds with pattern" << QUOTE_W_SPACE_DOT(phrase);

  QString pattern;
  switch (mode) {
    case SearchLineEdit::SearchMode::Wildcard:
      pattern = phrase.isEmpty() ? QString() : QRegularExpression::wildcardToRegularExpression(phrase);
      break;

    case SearchLineEdit::SearchMode::RegularExpression:
      pattern = phrase;
      break;

    case SearchLineEdit::SearchMode::FixedString:
    default:
      pattern = QRegularExpression::escape(phrase);
      break;
  }

  const auto options = sensitivity == Qt::CaseInsensitive ? QRegularExpression::CaseInsensitiveOption
                                                          : QRegularExpression::NoPatternOption;
  m_proxyModel->setFilterRegularExpression(QRegularExpression(pattern, options));

  BaseToolBar::SearchFields where_search = BaseToolBar::SearchFields(custom_criteria);

  m_proxyModel->setFilterKeyColumn(where_search == BaseToolBar::SearchFields::SearchTitleOnly ? FDS_MODEL_TITLE_INDEX
                                                                                              : -1);

  m_searchExpansionDelayer.start();
}

void FeedsView::toggleFeedSortingMode(bool sort_alphabetically) {
  m_proxyModel->setSortAlphabetically(sort_alphabetically);
}

void FeedsView::onIndexExpanded(const QModelIndex& idx) {
  qDebugNN << LOGSEC_GUI << "Feed list item expanded - " << m_proxyModel->data(idx).toString();

  if (m_dontSaveExpandState) {
    qWarningNN << LOGSEC_GUI << "Don't saving expand state - " << m_proxyModel->data(idx).toString();
    return;
  }

  const RootItem* it = m_sourceModel->itemForIndex(m_proxyModel->mapToSource(idx));

  if (it != nullptr && (int(it->kind()) & int(RootItem::Kind::Category | RootItem::Kind::ServiceRoot |
                                              RootItem::Kind::Labels | RootItem::Kind::Probes)) > 0) {
    const QString setting_name = it->hashCode();

    qApp->settings()->setValue(GROUP(CategoriesExpandStates), setting_name, true);
  }
}

void FeedsView::onIndexCollapsed(const QModelIndex& idx) {
  qDebugNN << LOGSEC_GUI << "Feed list item collapsed - " << m_proxyModel->data(idx).toString();

  if (m_dontSaveExpandState) {
    qWarningNN << LOGSEC_GUI << "Don't saving collapse state - " << m_proxyModel->data(idx).toString();
    return;
  }

  RootItem* it = m_sourceModel->itemForIndex(m_proxyModel->mapToSource(idx));

  if (it != nullptr && (int(it->kind()) & int(RootItem::Kind::Category | RootItem::Kind::ServiceRoot |
                                              RootItem::Kind::Labels | RootItem::Kind::Probes)) > 0) {
    const QString setting_name = it->hashCode();

    qApp->settings()->setValue(GROUP(CategoriesExpandStates), setting_name, false);
  }
}

void FeedsView::reloadDelayedExpansions() {
  qDebugNN << LOGSEC_GUI << "Reloading delayed feed list expansions.";

  m_expansionDelayer.stop();
  m_dontSaveExpandState = true;

  auto expansions = m_delayedItemExpansions;

  for (const QPersistentModelIndex& idx : expansions) {
    loadExpandState(idx);
  }

  m_dontSaveExpandState = false;
  m_delayedItemExpansions.clear();
}

void FeedsView::loadAllExpandStates() {
  QList<RootItem*> expandable_items;

  expandable_items.append(sourceModel()->rootItem()->getSubTree(RootItem::Kind::Category | RootItem::Kind::ServiceRoot |
                                                                RootItem::Kind::Labels | RootItem::Kind::Probes));

  m_dontSaveExpandState = true;

  // Iterate all categories and restore their expand statuses.
  for (const RootItem* item : expandable_items) {
    loadExpandState(sourceModel()->indexForItem(item));
  }

  m_dontSaveExpandState = false;

  sortByColumn(qApp->settings()->value(GROUP(GUI), SETTING(GUI::DefaultSortColumnFeeds)).toInt(),
               static_cast<Qt::SortOrder>(qApp->settings()
                                            ->value(GROUP(GUI), SETTING(GUI::DefaultSortOrderFeeds))
                                            .toInt()));
}

void FeedsView::restoreLastSelectedItem() {
  if (!qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::RestoreLastSelectedItem)).toBool()) {
    return;
  }

  const QString hash_code = qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::LastSelectedItem)).toString();

  if (hash_code.isEmpty()) {
    return;
  }

  const QList<RootItem*> items = m_sourceModel->rootItem()->getSubTree<RootItem>([&hash_code](const RootItem* item) {
    return item->hashCode() == hash_code;
  });

  if (items.isEmpty()) {
    qWarningNN << LOGSEC_GUI << "Last selected feed list item" << QUOTE_W_SPACE(hash_code) << "was not found.";
    return;
  }

  RootItem* item = items.constFirst();
  const QModelIndex source_idx = m_sourceModel->indexForItem(item);
  if (!source_idx.isValid()) {
    return;
  }

  for (QModelIndex ancestor = source_idx; ancestor.isValid(); ancestor = ancestor.parent()) {
    if (m_proxyModel->isRowHiddenWithoutFilteringIndicator(ancestor)) {
      return;
    }
  }

  // Make sure that the item is not filtered out by active feed list filter.
  m_proxyModel->setSelectedItem(item);
  m_sourceModel->reloadChangedLayout({source_idx});

  const QModelIndex idx = m_proxyModel->mapFromSource(source_idx);

  if (!idx.isValid()) {
    qWarningNN << LOGSEC_GUI << "Last selected feed list item" << QUOTE_W_SPACE(hash_code) << "is filtered out.";
    return;
  }

  setCurrentIndex(idx);
  selectionModel()->select(idx,
                           QItemSelectionModel::SelectionFlag::Rows |
                             QItemSelectionModel::SelectionFlag::ClearAndSelect);
  scrollTo(idx, QAbstractItemView::ScrollHint::PositionAtCenter);
}

void FeedsView::loadExpandState(const QModelIndex& source_idx) {
  if (!source_idx.isValid()) {
    return;
  }

  const QModelIndex proxy_idx = model()->mapFromSource(source_idx);

  if (!proxy_idx.isValid()) {
    return;
  }

  const RootItem* item = sourceModel()->itemForIndex(source_idx);

  if (item == nullptr) {
    return;
  }

  const QString setting_name = item->hashCode();
  const bool expanded =
    qApp->settings()->value(GROUP(CategoriesExpandStates), setting_name, item->childCount() > 0).toBool();

  setExpanded(proxy_idx, expanded);
}

void FeedsView::reloadItemExpandState(const QModelIndex& source_idx) {
  //  Model requests to restore expansion state for items which are visible now
  //  but maybe were not visible before.
  if (!source_idx.isValid()) {
    return;
  }

  m_delayedItemExpansions.insert(source_idx);
  m_expansionDelayer.start(100);
}

void FeedsView::revealItem(RootItem* item) {
  auto idx = m_proxyModel->mapFromSource(m_sourceModel->indexForItem(item));

  if (idx.isValid()) {
    scrollTo(idx,
             qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::KeepCursorInCenter)).toBool()
               ? QAbstractItemView::ScrollHint::PositionAtCenter
               : QAbstractItemView::ScrollHint::EnsureVisible);
    m_ignoreItemSelectionChange = true;
    setCurrentIndex(idx);
    selectionModel()->select(idx,
                             QItemSelectionModel::SelectionFlag::Rows |
                               QItemSelectionModel::SelectionFlag::ClearAndSelect);
    m_ignoreItemSelectionChange = false;

    flashRow(idx, qApp->skins()->colorForModel(SkinEnums::PaletteColors::FgInteresting).value<QColor>());
  }
  else {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Feed filtered out"),
                                    tr("Your feed is probably filtered out and cannot be revealed."),
                                    QSystemTrayIcon::MessageIcon::Warning));
  }
}

void FeedsView::setupAppearance() {
  header()->setSectionsMovable(false);
  header()->setDefaultSectionSize(MESSAGES_VIEW_DEFAULT_COL);
  header()->setMinimumSectionSize(MESSAGES_VIEW_MINIMUM_COL);
  header()->setSectionResizeMode(FDS_MODEL_TITLE_INDEX, QHeaderView::ResizeMode::Stretch);

  setUniformRowHeights(qApp->settings()->value(GROUP(GUI), SETTING(GUI::HeightRowFeeds)).toInt() > 0 ||
                       m_sourceModel->hasUniformFontHeights());
  setAnimated(true);
  setSortingEnabled(true);
  setItemsExpandable(true);
  setAutoExpandDelay(800);
  setExpandsOnDoubleClick(true);
  setEditTriggers(QAbstractItemView::EditTrigger::DoubleClicked | QAbstractItemView::EditTrigger::EditKeyPressed);
  setIndentation(FEEDS_VIEW_INDENTATION);
  setAcceptDrops(true);
  viewport()->setAcceptDrops(true);
  setDragEnabled(true);
  setDropIndicatorShown(true);
  setDragDropMode(QAbstractItemView::DragDropMode::InternalMove);
  setRootIsDecorated(false);
  setSelectionMode(QAbstractItemView::SelectionMode::ExtendedSelection);
  setItemDelegate(m_delegate);
}

void FeedsView::selectionChanged(const QItemSelection& selected, const QItemSelection& deselected) {
  QTreeView::selectionChanged(selected, deselected);

  RootItem* selected_item = selectedItem();
  m_proxyModel->setSelectedItem(selected_item);

  if (selected_item != nullptr &&
      qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::RestoreLastSelectedItem)).toBool()) {
    qApp->settings()->setValue(GROUP(Feeds), Feeds::LastSelectedItem, selected_item->hashCode());
  }

  if (m_ignoreItemSelectionChange) {
    return;
  }

  emit itemSelected(selected_item);

  if (!selectedIndexes().isEmpty() &&
      qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::AutoExpandOnSelection)).toBool()) {
    expand(selectedIndexes().constFirst());
  }

  if (currentIndex().isValid() && qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::KeepCursorInCenter)).toBool()) {
    scrollTo(currentIndex(), QAbstractItemView::ScrollHint::PositionAtCenter);
  }
}

void FeedsView::keyPressEvent(QKeyEvent* event) {
  BaseTreeView::keyPressEvent(event);

  if (event->key() == Qt::Key::Key_Delete) {
    deleteSelectedItem();
  }
}

void FeedsView::contextMenuEvent(QContextMenuEvent* event) {
  const bool keyboard = event->reason() == QContextMenuEvent::Keyboard;
  const QModelIndex clicked_index = keyboard ? currentIndex() : indexAt(event->pos());

  if (clicked_index.isValid()) {
    const QPoint menu_position = keyboard ? viewport()->mapToGlobal(visualRect(clicked_index).center())
                                           : event->globalPos();
    auto* clicked_item = m_sourceModel->itemForIndex(m_proxyModel->mapToSource(clicked_index));

    if (!selectionModel()->isRowSelected(clicked_index.row(), clicked_index.parent())) {
      selectionModel()->setCurrentIndex(clicked_index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    }

    const auto items = selectedItems();

    if (items.isEmpty()) {
      return;
    }

    auto items_linq = qlinq::from(items);
    auto accounts = items_linq
                      .select([](RootItem* it) {
                        return it->account();
                      })
                      .distinct();

    if (accounts.count() > 1) {
      qApp->showGuiMessage(Notification::Event::GeneralEvent,
                           GuiMessage(tr("Not supported"),
                                      tr("Context menus with items from more than one account are not supported."),
                                      QSystemTrayIcon::MessageIcon::Critical),
                           GuiMessageDestination(true, true));
      return;
    }

    auto account = accounts.first();
    QMenu* base_menu = baseContextMenu(items);
    auto service_specific_items = account->feedContextActions(items, clicked_item, *base_menu);

    if (!service_specific_items.isEmpty()) {
      base_menu->addSeparator();
      base_menu->addActions(service_specific_items);
    }

    base_menu->exec(menu_position);
    base_menu->deleteLater();
  }
  else {
    BaseTreeView::contextMenuEvent(event);
  }
}

QMenu* FeedsView::baseContextMenu(const QList<RootItem*>& selected_items) {
  QMenu* menu = new QMenu(tr("Menu for feed list"), this);
  auto items_linq = qlinq::from(selected_items);
  ServiceRoot* account = selected_items.first()->account();
  auto kinds = items_linq
                 .select([](RootItem* it) {
                   return it->kind();
                 })
                 .distinct();
  auto cat_add = account->supportsCategoryAdding();
  auto feed_add = account->supportsFeedAdding();
  bool alphabetic_sort = qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::SortAlphabetically)).toBool();

  QMap<QString, QList<QAction*>> action_sections;

  if (kinds.all([](RootItem::Kind knd) {
        return knd == RootItem::Kind::ServiceRoot || knd == RootItem::Kind::Feed || knd == RootItem::Kind::Category;
      })) {
    // Accounts, categories, feeds can be fetched.
    action_sections[QSL("1")].append(qApp->mainForm()->m_ui->m_actionUpdateSelectedItems);

    if (cat_add) {
      action_sections[QSL("4")].append(qApp->mainForm()->m_ui->m_actionAddCategoryIntoSelectedItem);
    }

    if (feed_add) {
      action_sections[QSL("4")].append(qApp->mainForm()->m_ui->m_actionAddFeedIntoSelectedItem);
    }
  }

  if (items_linq.all([](RootItem* item) {
        return item->canBeEdited();
      })) {
    action_sections[QSL("2")].append(qApp->mainForm()->m_ui->m_actionEditSelectedItem);
  }

  if (items_linq.all([](RootItem* item) {
        return item->canBeDeleted();
      })) {
    action_sections[QSL("2")].append(qApp->mainForm()->m_ui->m_actionDeleteSelectedItem);
  }

  if (kinds.all([](RootItem::Kind knd) {
        return knd == RootItem::Kind::ServiceRoot || knd == RootItem::Kind::Category;
      })) {
    action_sections[QSL("3")].append({qApp->mainForm()->m_ui->m_actionEditChildFeeds,
                                      qApp->mainForm()->m_ui->m_actionEditChildFeedsRecursive});

    action_sections[QSL("5")].append({qApp->mainForm()->m_ui->m_actionRearrangeCategories,
                                      qApp->mainForm()->m_ui->m_actionRearrangeFeeds});
  }

  if (kinds.all([](RootItem::Kind knd) {
        return knd == RootItem::Kind::ServiceRoot || knd == RootItem::Kind::Feed || knd == RootItem::Kind::Category;
      })) {
    action_sections[QSL("2")].append(QList<QAction*>{qApp->mainForm()->m_ui->m_actionPurgeSelectedItems,
                                                     qApp->mainForm()->m_ui->m_actionCopyUrlSelectedFeed});
  }

  if (items_linq.all([](RootItem* item) {
        return item->childCount() > 0;
      })) {
    action_sections[QSL("6")].append(QList<QAction*>{
      qApp->mainForm()->m_ui->m_actionExpandCollapseItem,
      qApp->mainForm()->m_ui->m_actionExpandCollapseItemRecursively,
    });
  }

  action_sections[QSL("7")].append(QList<QAction*>{qApp->mainForm()->m_ui->m_actionMarkSelectedItemsAsRead,
                                                   qApp->mainForm()->m_ui->m_actionMarkSelectedItemsAsUnread});

  if (!alphabetic_sort && kinds.all([](RootItem::Kind knd) {
        return knd == RootItem::Kind::ServiceRoot || knd == RootItem::Kind::Feed || knd == RootItem::Kind::Category;
      })) {
    action_sections[QSL("5")].append({qApp->mainForm()->m_ui->m_actionFeedMoveUp,
                                      qApp->mainForm()->m_ui->m_actionFeedMoveDown,
                                      qApp->mainForm()->m_ui->m_actionFeedMoveTop,
                                      qApp->mainForm()->m_ui->m_actionFeedMoveBottom});
  }

  for (auto it = action_sections.cbegin(); it != action_sections.cend(); ++it) {
    menu->addActions(it.value());

    auto next = it;
    ++next;

    if (next != action_sections.cend()) {
      menu->addSeparator();
    }
  }

  return menu;
}

void FeedsView::mouseDoubleClickEvent(QMouseEvent* event) {
  QTreeView::mouseDoubleClickEvent(event);

  auto* it = selectedItem();

  if (it != nullptr && it->kind() == RootItem::Kind::Feed) {
    updateSelectedItems();
  }
}

void FeedsView::saveSortState(int column, Qt::SortOrder order) {
  qApp->settings()->setValue(GROUP(GUI), GUI::DefaultSortColumnFeeds, column);
  qApp->settings()->setValue(GROUP(GUI), GUI::DefaultSortOrderFeeds, order);
}

void FeedsView::validateItemAfterDragDrop(const QModelIndex& source_index) {
  const QModelIndex mapped = m_proxyModel->mapFromSource(source_index);

  if (mapped.isValid()) {
    expand(mapped);
    setCurrentIndex(mapped);
  }
}

void FeedsView::onItemExpandRequested(const QList<RootItem*>& items, bool exp) {
  for (const RootItem* item : items) {
    QModelIndex source_index = m_sourceModel->indexForItem(item);
    QModelIndex proxy_index = m_proxyModel->mapFromSource(source_index);

    setExpanded(proxy_index, exp);
  }
}

void FeedsView::drawRow(QPainter* painter, const QStyleOptionViewItem& options, const QModelIndex& index) const {
  auto opts = options;

  opts.decorationAlignment = Qt::AlignmentFlag::AlignLeft | Qt::AlignmentFlag::AlignVCenter;

  BaseTreeView::drawRow(painter, opts, index);
}

void FeedsView::adjustColumns() {
  qDebugNN << LOGSEC_GUI << "Feeds list header geometries changed.";

  if (header()->count() > 0 && !m_columnsAdjusted) {
    m_columnsAdjusted = true;

    hideColumn(FDS_MODEL_ID_INDEX);
  }
}
