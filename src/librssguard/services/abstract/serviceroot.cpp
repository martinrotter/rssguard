// For license of this file, see <project-root-folder>/LICENSE.md.

#include "services/abstract/serviceroot.h"

#include "core/messagesmodel.h"
#include "database/databasequeries.h"
#include "definitions/globals.h"
#include "exceptions/applicationexception.h"
#include "gui/actionmetadata.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/iconfactory.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "qtlinq/qtlinq.h"
#include "services/abstract/cacheforserviceroot.h"
#include "services/abstract/category.h"
#include "services/abstract/feed.h"
#include "services/abstract/gui/custommessagepreviewer.h"
#include "services/abstract/gui/formaccountdetails.h"
#include "services/abstract/gui/formaddeditlabel.h"
#include "services/abstract/gui/formaddeditprobe.h"
#include "services/abstract/gui/formcategorydetails.h"
#include "services/abstract/gui/formfeeddetails.h"
#include "services/abstract/importantnode.h"
#include "services/abstract/labelsnode.h"
#include "services/abstract/recyclebin.h"
#include "services/abstract/search.h"
#include "services/abstract/searchsnode.h"
#include "services/abstract/unreadnode.h"

#include <algorithm>
#include <exception>
#include <utility>

#include <QAction>
#include <QSet>
#include <QThreadPool>
#include <QtConcurrent>

ServiceRoot::ServiceRoot(RootItem* parent) : ServiceRoot(true, parent) {}

ServiceRoot::ServiceRoot(bool create_common_nodes, RootItem* parent)
  : RootItem(parent), m_recycleBin(create_common_nodes ? new RecycleBin(this) : nullptr),
    m_importantNode(create_common_nodes ? new ImportantNode(this) : nullptr),
    m_labelsNode(create_common_nodes ? new LabelsNode(this) : nullptr),
    m_probesNode(create_common_nodes ? new SearchsNode(this) : nullptr),
    m_unreadNode(create_common_nodes ? new UnreadNode(this) : nullptr), m_accountId(NO_PARENT_CATEGORY),
    m_networkProxy(QNetworkProxy()), m_nodeShowUnread(true), m_nodeShowImportant(true), m_nodeShowLabels(true),
    m_nodeShowProbes(true), m_syncInRunning(false) {
  setKind(RootItem::Kind::ServiceRoot);

  if (create_common_nodes) {
    appendCommonNodes();
  }

  connect(this, &ServiceRoot::syncInFinished, this, &ServiceRoot::onSyncInFinished);
}

ServiceRoot::~ServiceRoot() {
  waitForSyncInFinished();
}

void ServiceRoot::deleteItem() {
  if (syncInRunning()) {
    return;
  }

  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::deleteAccount(db, this);
  });

  auto* settings = qApp->settings();
  auto pins = settings->value(GROUP(GUI), GUI::CommandPalettePins).toStringList();
  const QString prefix = code() + QLatin1Char('/') + QString::number(accountId()) + QLatin1Char('/');
  const auto removed = std::remove_if(pins.begin(), pins.end(), [&prefix](const QString& pin) {
    return pin.startsWith(prefix);
  });
  if (removed != pins.end()) {
    pins.erase(removed, pins.end());
    settings->setValue(GROUP(GUI), GUI::CommandPalettePins, pins);
    settings->sync();
  }

  if (CacheForServiceRoot* cache = toCache(); cache != nullptr) {
    cache->clearCachedData();
  }

  stop();
  requestItemRemoval(this, false);
}

void ServiceRoot::updateItemTitle(RootItem* item, const QString& new_title) {
  Q_UNUSED(item)
  Q_UNUSED(new_title)
}

void ServiceRoot::editItems(const QList<RootItem*>& items) {
  // Feed editing.
  auto feeds = qlinq::from(items).ofType<Feed*>();

  if (!feeds.isEmpty()) {
    QScopedPointer<FormFeedDetails> form_pointer(new FormFeedDetails(this, qApp->mainFormWidget()));
    form_pointer->addEditFeed<Feed>(feeds.toList());
    return;
  }

  // Category editing.
  auto categories = qlinq::from(items).ofType<Category*>();

  if (!categories.isEmpty()) {
    QScopedPointer<FormCategoryDetails> form_pointer(new FormCategoryDetails(this, nullptr, qApp->mainFormWidget()));
    form_pointer->addEditCategory<Category>(categories.toList());
    return;
  }

  // Label editing.
  auto labels = qlinq::from(items).ofType<Label*>();

  if (labels.size() == 1) {
    // Support editing labels one by one.
    FormAddEditLabel form(qApp->mainFormWidget());
    Label* lbl = labels.first();

    if (form.execForEdit(lbl)) {
      try {
        qApp->database()->worker()->write([&](const QSqlDatabase& db) {
          DatabaseQueries::updateLabel(qApp->icons(), db, lbl);
        });
        itemChanged({lbl});
      }
      catch (const ApplicationException& ex) {
        qCriticalNN << LOGSEC_CORE << "Failed to update label:" << NONQUOTE_W_SPACE_DOT(ex.message());
        qApp->showGuiMessage(Notification::Event::GeneralEvent,
                             GuiMessage(tr("Cannot update label"),
                                        tr("Failed to update label with new information: %1.").arg(ex.message()),
                                        QSystemTrayIcon::MessageIcon::Critical),
                             GuiMessageDestination(true, true));
      }
    }

    return;
  }

  // Probe editing.
  auto probes = qlinq::from(items).ofType<Search*>();

  if (probes.size() == 1) {
    // Support editing probes one by one.
    FormAddEditProbe form(qApp->mainFormWidget());
    Search* probe = probes.first();

    if (form.execForEdit(probe)) {
      try {
        qApp->database()->worker()->write([&](const QSqlDatabase& db) {
          DatabaseQueries::updateProbe(db, probe);
        });
        itemChanged({probe});
      }
      catch (const ApplicationException& ex) {
        qCriticalNN << LOGSEC_CORE << "Failed to update probe:" << NONQUOTE_W_SPACE_DOT(ex.message());
        qApp->showGuiMessage(Notification::Event::GeneralEvent,
                             GuiMessage(tr("Cannot update probe item"),
                                        tr("Failed to update selected probe: %1.").arg(ex.message()),
                                        QSystemTrayIcon::MessageIcon::Critical),
                             GuiMessageDestination(true, true));
      }
    }

    return;
  }

  qApp->showGuiMessage(Notification::Event::GeneralEvent,
                       {tr("Unsupported"), tr("This is not supported (yet)."), QSystemTrayIcon::MessageIcon::Critical});
}

void ServiceRoot::markAsReadUnread(RootItem::ReadStatus status) {
  executeMessagesReadUnreadChange(status, [this, status](const QSqlDatabase& db) {
    DatabaseQueries::markAccountReadUnread(db, accountId(), status);
  });
}

void ServiceRoot::cleanMessages(bool clean_read_only) {
  cleanFeeds(getSubTreeFeeds(), clean_read_only);
}

QList<QAction*> ServiceRoot::addItemMenu() {
  return QList<QAction*>();
}

RecycleBin* ServiceRoot::recycleBin() const {
  return m_recycleBin;
}

QList<QAction*> ServiceRoot::feedContextActions(const QList<RootItem*>& selected_items,
                                              RootItem* focused_item,
                                              QObject& action_owner) {
  Q_UNUSED(focused_item)
  Q_UNUSED(action_owner)

  auto items_linq = qlinq::from(selected_items);
  auto kinds = items_linq
                 .select([](RootItem* it) {
                   return it->kind();
                 })
                 .distinct();

  if (kinds.count() == 1) {
    switch (selected_items.first()->kind()) {
      case RootItem::Kind::ServiceRoot:
        return serviceMenu();

      case RootItem::Kind::Probes: {
        if (m_contextMenuProbes.isEmpty()) {
          auto* probe_new = new QAction(qApp->icons()->fromTheme(QSL("system-search")), tr("New query"), m_probesNode);

          connect(probe_new, &QAction::triggered, m_probesNode, &SearchsNode::createProbe);
          m_contextMenuProbes.append(probe_new);
        }

        return m_contextMenuProbes;
      }

      case RootItem::Kind::Bin: {
        if (m_contextMenuBin.isEmpty()) {
          QAction* restore_action =
            new QAction(qApp->icons()->fromTheme(QSL("view-refresh")), tr("Restore recycle bin"), this);
          QAction* empty_action =
            new QAction(qApp->icons()->fromTheme(QSL("edit-clear")), tr("Empty recycle bin"), this);
          ActionMetadata::set(*empty_action,
                              {QSL("empty-recycle-bin"),
                               {},
                               {tr("trash"), tr("delete permanently")},
                               ActionCategory::Articles,
                               ActionScope::FeedSelection,
                               ActionTone::Destructive});

          connect(restore_action, &QAction::triggered, m_recycleBin, &RecycleBin::restore);
          connect(empty_action, &QAction::triggered, m_recycleBin, &RecycleBin::empty);
          m_contextMenuBin.append(restore_action);
          m_contextMenuBin.append(empty_action);
        }

        return m_contextMenuBin;
      }

      case RootItem::Kind::Labels: {
        if (m_contextMenuLabels.isEmpty()) {
          // Initialize it all.
          auto* label_new = new QAction(qApp->icons()->fromTheme(QSL("tag-new")), tr("New label"), this);

          connect(label_new, &QAction::triggered, m_labelsNode, &LabelsNode::createLabel);
          m_contextMenuLabels.append(label_new);
        }

        return m_contextMenuLabels;
      }

      default:
        return {};
    }
  }

  return {};
}

QList<QAction*> ServiceRoot::messageContextActions(const QList<Message>& selected_messages, QObject& action_owner) {
  Q_UNUSED(selected_messages)
  Q_UNUSED(action_owner)

  return {};
}

QList<QAction*> ServiceRoot::serviceMenu() {
  if (m_serviceMenu.isEmpty()) {
    if (isSyncable()) {
      auto* act_sync_tree =
        new QAction(qApp->icons()->fromTheme(QSL("view-refresh")), tr("Synchronize folders && other items"), this);
      ActionMetadata::set(*act_sync_tree,
                          {QSL("sync-folders"),
                           {},
                           {tr("sync"), tr("refresh folders")},
                           ActionCategory::Accounts,
                           ActionScope::Account});

      connect(act_sync_tree, &QAction::triggered, this, &ServiceRoot::requestSyncIn);
      m_serviceMenu.append(act_sync_tree);

      auto* cache = toCache();

      if (cache != nullptr) {
        auto* act_sync_cache =
          new QAction(qApp->icons()->fromTheme(QSL("view-refresh")), tr("Synchronize article cache"), this);
        ActionMetadata::set(*act_sync_cache,
                            {QSL("sync-article-cache"),
                             {},
                             {tr("sync"), tr("save cached articles")},
                             ActionCategory::Accounts,
                             ActionScope::Account});

        connect(act_sync_cache, &QAction::triggered, this, [cache]() {
          cache->saveAllCachedData();
        });

        m_serviceMenu.append(act_sync_cache);
      }
    }
  }

  return m_serviceMenu;
}

bool ServiceRoot::isSyncable() const {
  return false;
}

void ServiceRoot::start(bool freshly_activated) {
  Q_UNUSED(freshly_activated)
}

void ServiceRoot::stop() {}

std::optional<Message> ServiceRoot::modifyArticleOnOpen(Feed&, const Message&) {
  return std::nullopt;
}

CustomMessagePreviewer* ServiceRoot::customMessagePreviewer() {
  return nullptr;
}

void ServiceRoot::updateCounts() {
  QList<Feed*> feeds;
  auto str = getSubTree<RootItem>();

  for (RootItem* child : std::as_const(str)) {
    if (child->kind() == RootItem::Kind::Feed) {
      feeds.append(child->toFeed());
    }
    else if (child->kind() != RootItem::Kind::Label && child->kind() != RootItem::Kind::Category &&
             child->kind() != RootItem::Kind::ServiceRoot && child->kind() != RootItem::Kind::Probe) {
      child->updateCounts();
    }
  }

  if (feeds.isEmpty()) {
    return;
  }

  auto counts = qApp->database()->worker()->read<QMap<int, ArticleCounts>>([&](const QSqlDatabase& db) {
    return DatabaseQueries::getMessageCountsForFeeds(db, textualFeedIds(feeds));
  });

  for (Feed* feed : std::as_const(feeds)) {
    if (counts.contains(feed->id())) {
      feed->setCountOfUnreadMessages(counts.value(feed->id()).m_unread);
      feed->setCountOfAllMessages(counts.value(feed->id()).m_total);
    }
    else {
      feed->setCountOfUnreadMessages(0);
      feed->setCountOfAllMessages(0);
    }
  }
}

bool ServiceRoot::canBeDeleted() const {
  return !syncInRunning();
}

void ServiceRoot::completelyRemoveAllData() {
  // Purge old data from SQL and clean all model items.
  cleanAllItemsFromModel(true);

  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::deleteAccountData(db, accountId(), true, true);
  });

  updateCounts();
  itemChanged({this});
  informOthersAboutDataChange(this, FeedsModel::ExternalDataChange::DatabaseCleaned);
}

void ServiceRoot::cleanAllItemsFromModel(bool clean_labels_too) {
  auto chi = childItems();

  for (RootItem* top_level_item : std::as_const(chi)) {
    if (top_level_item->kind() != RootItem::Kind::Bin && top_level_item->kind() != RootItem::Kind::Important &&
        top_level_item->kind() != RootItem::Kind::Unread && top_level_item->kind() != RootItem::Kind::Probes &&
        top_level_item->kind() != RootItem::Kind::Labels) {
      requestItemRemoval(top_level_item, false);
    }
  }

  if (labelsNode() != nullptr && clean_labels_too) {
    auto lbl_chi = labelsNode()->childItems();

    for (RootItem* lbl : std::as_const(lbl_chi)) {
      requestItemRemoval(lbl, false);
    }
  }
}

void ServiceRoot::appendCommonNodes() {
  if (recycleBin() != nullptr && !childItems().contains(recycleBin())) {
    appendChild(recycleBin());
  }

  if (importantNode() != nullptr && !childItems().contains(importantNode())) {
    appendChild(importantNode());
  }

  if (unreadNode() != nullptr && !childItems().contains(unreadNode())) {
    appendChild(unreadNode());
  }

  if (labelsNode() != nullptr && !childItems().contains(labelsNode())) {
    appendChild(labelsNode());
  }

  if (probesNode() != nullptr && !childItems().contains(probesNode())) {
    appendChild(probesNode());
  }
}

void ServiceRoot::cleanFeeds(const QList<Feed*>& items, bool clean_read_only) {
  ServiceRoot* service = account();

  service->onBeforeMessagesDelete(this, {});

  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::cleanFeeds(db, textualFeedIds(items), clean_read_only);
  });

  service->onAfterMessagesDelete(this, {});
  service->informOthersAboutDataChange(this, FeedsModel::ExternalDataChange::DatabaseCleaned);
}

bool ServiceRoot::supportsFeedAdding() const {
  return false;
}

bool ServiceRoot::supportsCategoryAdding() const {
  return false;
}

ServiceRoot::LabelOperation ServiceRoot::supportedLabelOperations() const {
  return LabelOperation::Adding | LabelOperation::Editing | LabelOperation::Deleting;
}

QString ServiceRoot::additionalTooltip() const {
  return tr("Number of feeds: %1\n"
            "Number of folders: %2\n"
            "Number of disabled feeds: %3")
    .arg(QString::number(getSubTreeFeeds().size()),
         QString::number(getSubTreeCategories().size()),
         QString::number(getSubTree<RootItem>([](const RootItem* ri) {
                           return ri->kind() == RootItem::Kind::Feed && ri->toFeed()->isSwitchedOff();
                         }).size()));
}

void ServiceRoot::saveAccountDataToDatabase() {
  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::createOverwriteAccount(db, this);
  });
}

QVariantHash ServiceRoot::customDatabaseData() const {
  return {{QSL("show_node_unread"), m_nodeShowUnread},
          {QSL("show_node_important"), m_nodeShowImportant},
          {QSL("show_node_labels"), m_nodeShowLabels},
          {QSL("show_node_probes"), m_nodeShowProbes}};
}

void ServiceRoot::setCustomDatabaseData(const QVariantHash& data) {
  m_nodeShowUnread = data.value(QSL("show_node_unread"), true).toBool();
  m_nodeShowImportant = data.value(QSL("show_node_important"), true).toBool();
  m_nodeShowLabels = data.value(QSL("show_node_labels"), true).toBool();
  m_nodeShowProbes = data.value(QSL("show_node_probes"), true).toBool();
}

bool ServiceRoot::wantsBaggedIdsOfExistingMessages() const {
  return false;
}

bool ServiceRoot::displaysEnclosures() const {
  return true;
}

bool ServiceRoot::alwaysDetectsArticleContentChanges() const {
  return false;
}

void ServiceRoot::aboutToBeginFeedFetching(const QList<Feed*>& feeds,
                                           const QHash<QString, QHash<BagOfMessages, QStringList>>& stated_messages,
                                           const QHash<QString, QStringList>& tagged_messages) {
  Q_UNUSED(feeds)
  Q_UNUSED(stated_messages)
  Q_UNUSED(tagged_messages)
}

void ServiceRoot::itemChanged(const QList<RootItem*>& items) {
  emit dataChanged(items);
}

void ServiceRoot::informOthersAboutDataChange(RootItem* item, FeedsModel::ExternalDataChange change) {
  emit dataChangeNotificationTriggered(item, change);
}

void ServiceRoot::requestItemExpand(const QList<RootItem*>& items, bool expand) {
  emit itemExpandRequested(items, expand);
}

void ServiceRoot::requestItemReassignment(RootItem* item, RootItem* new_parent, bool blocking) {
  if (blocking) {
    emit itemBlockingReassignmentRequested(item, new_parent);
  }
  else {
    emit itemReassignmentRequested(item, new_parent);
  }
}

void ServiceRoot::requestItemsReassignment(const QList<RootItem*>& items, RootItem* new_parent) {
  for (RootItem* it : items) {
    requestItemReassignment(it, new_parent);
  }
}

void ServiceRoot::requestItemRemoval(RootItem* item, bool reload_counts) {
  emit itemRemovalRequested(item, reload_counts);
}

void ServiceRoot::addNewFeed(RootItem* selected_item, const QString& url) {
  Q_UNUSED(selected_item)
  Q_UNUSED(url)
}

void ServiceRoot::addNewCategory(RootItem* selected_item) {
  Q_UNUSED(selected_item)
}

QMap<QString, QVariantMap> ServiceRoot::storeCustomFeedsData() {
  QMap<QString, QVariantMap> custom_data;
  auto str = getSubTreeFeeds();

  for (const Feed* feed : std::as_const(str)) {
    QVariantMap feed_custom_data;

    feed_custom_data.insert(QSL("id"), feed->id());
    feed_custom_data.insert(QSL("auto_update_interval"), feed->autoUpdateInterval());
    feed_custom_data.insert(QSL("auto_update_type"), int(feed->autoUpdateType()));
    feed_custom_data.insert(QSL("msg_filters"), QVariant::fromValue(feed->messageFilters()));
    feed_custom_data.insert(QSL("is_off"), feed->isSwitchedOff());
    feed_custom_data.insert(QSL("is_quiet"), feed->isQuiet());
    feed_custom_data.insert(QSL("exclude_from_global_unread_count"), feed->excludesFromGlobalUnreadCount());
    feed_custom_data.insert(QSL("open_articles_directly"), feed->openArticlesDirectly());
    feed_custom_data.insert(QSL("is_rtl"), QVariant::fromValue(feed->rtlBehavior()));
    feed_custom_data.insert(QSL("article_limit_ignore"), QVariant::fromValue(feed->articleIgnoreLimit()));

    // NOTE: This is here specifically to be able to restore custom sort order.
    // Otherwise the information is lost when list of feeds/folders is refreshed from remote
    // service.
    feed_custom_data.insert(QSL("sort_order"), feed->sortOrder());

    custom_data.insert(feed->customId(), feed_custom_data);
  }

  return custom_data;
}

QMap<QString, QVariantMap> ServiceRoot::storeCustomCategoriesData() {
  QMap<QString, QVariantMap> custom_data;
  auto str = getSubTreeCategories();

  for (const Category* cat : std::as_const(str)) {
    QVariantMap cat_custom_data;

    cat_custom_data.insert(QSL("id"), cat->id());

    // NOTE: This is here specifically to be able to restore custom sort order.
    // Otherwise the information is lost when list of feeds/folders is refreshed from remote
    // service.
    cat_custom_data.insert(QSL("sort_order"), cat->sortOrder());

    custom_data.insert(cat->customId(), cat_custom_data);
  }

  return custom_data;
}

QMap<QString, QVariantMap> ServiceRoot::storeCustomLabelsData() {
  QMap<QString, QVariantMap> custom_data;
  QList<Label*> str = m_labelsNode == nullptr ? QList<Label*>() : m_labelsNode->labels();

  for (const Label* lbl : std::as_const(str)) {
    QVariantMap lbl_custom_data;

    lbl_custom_data.insert(QSL("id"), lbl->id());

    custom_data.insert(lbl->customId(), lbl_custom_data);
  }

  return custom_data;
}

void ServiceRoot::restoreCustomFeedsData(const QMap<QString, QVariantMap>& data, const QHash<QString, Feed*>& feeds) {
  QMapIterator<QString, QVariantMap> i(data);

  while (i.hasNext()) {
    i.next();
    const QString custom_id = i.key();

    if (feeds.contains(custom_id)) {
      Feed* feed = feeds.value(custom_id);
      QVariantMap feed_custom_data = i.value();

      feed->setId(feed_custom_data.value(QSL("id")).toInt());
      feed->setAutoUpdateInterval(feed_custom_data.value(QSL("auto_update_interval")).toInt());
      feed
        ->setAutoUpdateType(static_cast<Feed::AutoUpdateType>(feed_custom_data.value(QSL("auto_update_type")).toInt()));
      feed->setMessageFilters(feed_custom_data.value(QSL("msg_filters")).value<QList<QPointer<MessageFilter>>>());

      feed->setIsSwitchedOff(feed_custom_data.value(QSL("is_off")).toBool());
      feed->setIsQuiet(feed_custom_data.value(QSL("is_quiet")).toBool());
      feed->setExcludesFromGlobalUnreadCount(feed_custom_data.value(QSL("exclude_from_global_unread_count")).toBool());
      feed->setOpenArticlesDirectly(feed_custom_data.value(QSL("open_articles_directly")).toBool());
      feed->setRtlBehavior(feed_custom_data.value(QSL("is_rtl")).value<RtlBehavior>());

      feed
        ->setArticleIgnoreLimit(feed_custom_data.value(QSL("article_limit_ignore")).value<Feed::ArticleIgnoreLimit>());

      /*
      feed->setAddAnyDatetimeArticles(feed_custom_data.value(QSL("add_any_datetime_articles")).toBool());

      qint64 time_to_avoid = feed_custom_data.value(QSL("datetime_to_avoid")).value<qint64>();

      if (time_to_avoid > 10000) {
        feed->setDatetimeToAvoid(TextFactory::parseDateTime(time_to_avoid));
      }
      else {
        feed->setHoursToAvoid(time_to_avoid);
      }
      */
    }
  }
}

void ServiceRoot::restoreCustomCategoriesData(const QMap<QString, QVariantMap>& data,
                                              const QHash<QString, Category*>& cats) {
  Q_UNUSED(data)
  Q_UNUSED(cats)
}

void ServiceRoot::restoreCustomLabelsData(const QMap<QString, QVariantMap>& data, LabelsNode* labels) {
  if (data.isEmpty() || labels == nullptr) {
    return;
  }

  for (Label* lbl : labels->labels()) {
    if (data.contains(lbl->customId())) {
      QVariantMap lbl_custom_data = data.value(lbl->customId());

      lbl->setId(lbl_custom_data.value(QSL("id")).toInt());
    }
  }
}

bool ServiceRoot::syncInRunning() const {
  return m_syncInRunning;
}

void ServiceRoot::setSyncInRunning(bool running) {
  m_syncInRunning = running;
}

bool ServiceRoot::nodeShowProbes() const {
  return m_nodeShowProbes;
}

void ServiceRoot::setNodeShowProbes(bool enabled) {
  m_nodeShowProbes = enabled;
}

bool ServiceRoot::nodeShowLabels() const {
  return m_nodeShowLabels;
}

void ServiceRoot::setNodeShowLabels(bool enabled) {
  m_nodeShowLabels = enabled;
}

bool ServiceRoot::nodeShowImportant() const {
  return m_nodeShowImportant;
}

void ServiceRoot::setNodeShowImportant(bool enabled) {
  m_nodeShowImportant = enabled;
}

bool ServiceRoot::nodeShowUnread() const {
  return m_nodeShowUnread;
}

void ServiceRoot::setNodeShowUnread(bool enabled) {
  m_nodeShowUnread = enabled;
}

QNetworkProxy ServiceRoot::networkProxy() const {
  return m_networkProxy;
}

void ServiceRoot::setNetworkProxy(const QNetworkProxy& network_proxy) {
  m_networkProxy = network_proxy;

  emit proxyChanged(network_proxy);
}

ImportantNode* ServiceRoot::importantNode() const {
  return m_importantNode;
}

LabelsNode* ServiceRoot::labelsNode() const {
  return m_labelsNode;
}

SearchsNode* ServiceRoot::probesNode() const {
  return m_probesNode;
}

UnreadNode* ServiceRoot::unreadNode() const {
  return m_unreadNode;
}

FormAccountDetails* ServiceRoot::accountSetupDialog() const {
  return nullptr;
}

void ServiceRoot::onDatabaseCleanup() {}

void ServiceRoot::requestSyncIn() {
  m_syncInRunning = true;
  // QIcon original_icon = icon();

  // setIcon(qApp->icons()->fromTheme(QSL("view-refresh")));
  itemChanged({this});
}

void ServiceRoot::startSyncInTask(std::function<RootItem*()> task) {
  if (m_syncInRunning || (qApp->feedReader() != nullptr && qApp->feedReader()->isQuitting())) {
    return;
  }

  ServiceRoot::requestSyncIn();

  m_syncInFuture = QtConcurrent::run(QThreadPool::globalInstance(), [this, task = std::move(task)]() {
    try {
      emit syncInFinished(task());
    }
    catch (const ApplicationException& ex) {
      emit syncInFinished(ex);
    }
    catch (const std::exception& ex) {
      emit syncInFinished(ApplicationException(QString::fromUtf8(ex.what())));
    }
    catch (...) {
      emit syncInFinished(ApplicationException(tr("unknown synchronization error")));
    }
  });
}

void ServiceRoot::waitForSyncInFinished() {
  if (m_syncInFuture.isRunning()) {
    m_syncInFuture.waitForFinished();
  }
}

void ServiceRoot::onSyncInFinished(const SyncInResult& result) {
  try {
    if (auto ex = std::get_if<ApplicationException>(&result)) {
      throw *ex;
    }
    else if (auto new_tree_pointer = std::get_if<RootItem*>(&result)) {
      qDebugNN << LOGSEC_CORE << "New feed tree for sync-in obtained.";

      RootItem* new_tree = *new_tree_pointer;

      if (new_tree == nullptr) {
        throw ApplicationException(tr("no feed tree obtained"));
      }

      // Remove from feeds model, then from SQL but leave messages intact.
      bool uses_remote_labels = Globals::hasFlag(supportedLabelOperations(), LabelOperation::Synchronised);

      auto feed_custom_data = storeCustomFeedsData();
      auto categories_custom_data = storeCustomCategoriesData();
      auto label_custom_data = uses_remote_labels ? storeCustomLabelsData() : QMap<QString, QVariantMap>();

      // Remove stuff.
      cleanAllItemsFromModel(uses_remote_labels);

      // We have new feed, some feeds were maybe removed,
      // so remove leftover messages and filter assignments.
      qApp->database()->worker()->write([&](const QSqlDatabase& db) {
        // NOTE: We need these primary IDs because - all feed/article/label foreign keys
        // are realised via physical database ID (not custom ID, this is due to performance).
        // We need to re-use all existing IDs to retain proper foreign key relations to articles and labels.
        // So we need to make sure that temporarily vacant ID is not taken by newly created feed or label.
        int next_primary_id_feeds = DatabaseQueries::highestPrimaryIdFeeds(db) + 1;
        int next_primary_id_labels = DatabaseQueries::highestPrimaryIdLabels(db) + 1;

        qApp->database()->driver()->setForeignKeyChecksDisabled(db);

        DatabaseQueries::deleteAccountData(db, accountId(), false, uses_remote_labels);

        // Re-sort items to accomodate current sort order.
        resortAccountTree(new_tree, categories_custom_data, feed_custom_data);

        // Restore some local settings to feeds etc.
        restoreCustomCategoriesData(categories_custom_data, new_tree->getHashedSubTreeCategories());
        restoreCustomFeedsData(feed_custom_data, new_tree->getHashedSubTreeFeeds());
        restoreCustomLabelsData(label_custom_data,
                                dynamic_cast<LabelsNode*>(new_tree->getItemFromSubTree([](const RootItem* it) {
                                  return it->kind() == RootItem::Kind::Labels;
                                })));

        // Model is clean, now store new tree into DB and
        // set primary IDs of the items.
        DatabaseQueries::storeAccountTree(qApp->icons(),
                                          db,
                                          new_tree,
                                          next_primary_id_feeds,
                                          next_primary_id_labels,
                                          accountId());

        DatabaseQueries::purgeLeftoverMessages(db, accountId());
        DatabaseQueries::purgeLeftoverMessageFilterAssignments(db);
        DatabaseQueries::purgeLeftoverLabelAssignments(db);

        qApp->database()->driver()->setForeignKeyChecksEnabled(db);
      });

      auto chi = new_tree->childItems();

      for (RootItem* top_level_item : std::as_const(chi)) {
        if (top_level_item->kind() != Kind::Labels) {
          top_level_item->setParent(nullptr);
          requestItemReassignment(top_level_item, this);
        }
        else {
          // It seems that some labels got synced-in.
          if (labelsNode() != nullptr) {
            auto lbl_chi = top_level_item->childItems();

            for (RootItem* new_lbl : std::as_const(lbl_chi)) {
              new_lbl->setParent(nullptr);
              requestItemReassignment(new_lbl, labelsNode());
            }
          }
        }
      }

      new_tree->clearChildren();
      new_tree->deleteLater();

      updateCounts();
      informOthersAboutDataChange(this, FeedsModel::ExternalDataChange::AccountSyncedIn);
    }
    else {
      throw ApplicationException(tr("unknown data returned from sync-in"));
    }
  }
  catch (const ApplicationException& ex) {
    qCriticalNN << LOGSEC_CORE << "New feed tree for sync-in NOT obtained:" << QUOTE_W_SPACE_DOT(ex.message());

    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Error when fetching list of feeds"),
                                    tr("Feeds & folders for account '%1' were not fetched, error: %2")
                                      .arg(title(), ex.message()),
                                    QSystemTrayIcon::MessageIcon::Critical),
                         GuiMessageDestination(true, true));
  }

  // setIcon(original_icon);
  m_syncInRunning = false;
  itemChanged(getSubTree<RootItem>());
  requestItemExpand(getSubTree<RootItem>(), true);
}

void ServiceRoot::performInitialAssembly(const Assignment& categories,
                                         const Assignment& feeds,
                                         const QList<Label*>& labels,
                                         const QList<Search*>& probes) {
  assembleCategories(categories);
  assembleFeeds(feeds);
  labelsNode()->loadLabels(labels);
  probesNode()->loadProbes(probes);

  updateCounts();
}

QStringList ServiceRoot::customIDsOfMessagesForItem(RootItem* item, ReadStatus target_read) {
  if (item->account() != this) {
    // Not item from this account.
    return {};
  }
  else {
    QStringList list;

    switch (item->kind()) {
      case RootItem::Kind::Labels: {
        list = qApp->database()->worker()->read<QStringList>([&](const QSqlDatabase& db) {
          return DatabaseQueries::customIdsOfMessagesFromLabels(db, target_read, accountId());
        });
        break;
      }

      case RootItem::Kind::Probes: {
        auto chi = item->childItems();

        for (RootItem* child : std::as_const(chi)) {
          list.append(customIDsOfMessagesForItem(child, target_read));
        }

        break;
      }

      case RootItem::Kind::Label: {
        list = qApp->database()->worker()->read<QStringList>([&](const QSqlDatabase& db) {
          return DatabaseQueries::customIdsOfMessagesFromLabel(db, item->toLabel(), target_read);
        });
        break;
      }

      case RootItem::Kind::Probe: {
        list = qApp->database()->worker()->read<QStringList>([&](const QSqlDatabase& db) {
          return DatabaseQueries::customIdsOfMessagesFromProbe(db, item->toProbe(), target_read);
        });
        break;
      }

      case RootItem::Kind::ServiceRoot: {
        list = qApp->database()->worker()->read<QStringList>([&](const QSqlDatabase& db) {
          return DatabaseQueries::customIdsOfMessagesFromAccount(db, target_read, accountId());
        });
        break;
      }

      case RootItem::Kind::Bin: {
        list = qApp->database()->worker()->read<QStringList>([&](const QSqlDatabase& db) {
          return DatabaseQueries::customIdsOfMessagesFromBin(db, target_read, accountId());
        });
        break;
      }

      case RootItem::Kind::Category: {
        list = qApp->database()->worker()->read<QStringList>([&](const QSqlDatabase& db) {
          return DatabaseQueries::customIdsOfMessagesFromFeeds(db,
                                                               textualFeedIds(item->getSubTreeFeeds()),
                                                               target_read);
        });

        break;
      }

      case RootItem::Kind::Feed: {
        list = qApp->database()->worker()->read<QStringList>([&](const QSqlDatabase& db) {
          return DatabaseQueries::customIdsOfMessagesFromFeeds(db, {QString::number(item->id())}, target_read);
        });
        break;
      }

      case RootItem::Kind::Important: {
        list = qApp->database()->worker()->read<QStringList>([&](const QSqlDatabase& db) {
          return DatabaseQueries::customIdsOfImportantMessages(db, target_read, accountId());
        });
        break;
      }

      case RootItem::Kind::Unread: {
        list = qApp->database()->worker()->read<QStringList>([&](const QSqlDatabase& db) {
          return DatabaseQueries::customIdsOfUnreadMessages(db, accountId());
        });
        break;
      }

      default:
        break;
    }

    return list;
  }
}

QStringList ServiceRoot::textualFeedIds(const QList<Feed*>& feeds) const {
  QStringList stringy_ids;
  stringy_ids.reserve(feeds.size());

  for (const Feed* feed : feeds) {
    stringy_ids.append(QString::number(feed->id()));
  }

  return stringy_ids;
}

QStringList ServiceRoot::customIDsOfMessages(const QList<ImportanceChange>& changes) {
  QSet<QString> list;
  list.reserve(changes.size());

  for (const auto& change : changes) {
    list.insert(change.first.m_customId);
  }

  return list.values();
}

QStringList ServiceRoot::customIDsOfMessages(const QList<Message>& messages) {
  QSet<QString> list;
  list.reserve(messages.size());

  for (const Message& message : messages) {
    list.insert(message.m_customId);
  }

  return list.values();
}

int ServiceRoot::accountId() const {
  return m_accountId;
}

void ServiceRoot::setAccountId(int account_id) {
  m_accountId = account_id;

  auto* cache = dynamic_cast<CacheForServiceRoot*>(this);

  if (cache != nullptr) {
    cache->setUniqueId(account_id);
  }
}

bool ServiceRoot::loadMessagesForItem(RootItem* item, MessagesModel* model) {
  if (item->kind() == RootItem::Kind::Bin) {
    model->setFilter(DatabaseQueries::whereClauseBin(accountId()));
  }
  else if (item->kind() == RootItem::Kind::Important) {
    model->setFilter(DatabaseQueries::whereClauseImportantArticles(accountId()));
  }
  else if (item->kind() == RootItem::Kind::Unread) {
    model->setFilter(DatabaseQueries::whereClauseUnreadArticles(accountId()));
  }
  else if (item->kind() == RootItem::Kind::Probe) {
    model->setFilter(DatabaseQueries::whereClauseProbe(item->toProbe(), accountId()));
  }
  else if (item->kind() == RootItem::Kind::Label) {
    model->setFilter(DatabaseQueries::whereClauseLabel(item->id(), accountId()));
  }
  else if (item->kind() == RootItem::Kind::Labels) {
    model->setFilter(DatabaseQueries::whereClauseLabels(accountId()));
  }
  else if (item->kind() == RootItem::Kind::ServiceRoot) {
    model->setFilter(DatabaseQueries::whereClauseAccount(false, accountId()));
  }
  else if (item->kind() == RootItem::Kind::Probes) {
    model->setFilter(QSL(DEFAULT_SQL_MESSAGES_FILTER));

    qWarningNN << LOGSEC_CORE << "Showing of all queries combined is not supported.";
  }
  else {
    QList<Feed*> children = item->getSubTreeFeeds();
    QStringList feed_ids = textualFeedIds(children);

    model->setFilter(DatabaseQueries::whereClauseFeeds(feed_ids));
  }

  return true;
}

void ServiceRoot::onBeforeSetMessagesRead(RootItem* selected_item,
                                          const QStringList& message_custom_ids,
                                          ReadStatus read) {
  Q_UNUSED(selected_item)

  auto cache = dynamic_cast<CacheForServiceRoot*>(this);

  if (cache != nullptr) {
    cache->addMessageStatesToCache(message_custom_ids, read);
  }
}

void ServiceRoot::onBeforeSetMessagesRead(RootItem* selected_item,
                                          const QList<Message>& messages,
                                          RootItem::ReadStatus read) {
  Q_UNUSED(selected_item)

  auto cache = dynamic_cast<CacheForServiceRoot*>(this);

  if (cache != nullptr) {
    cache->addMessageStatesToCache(customIDsOfMessages(messages), read);
  }
}

void ServiceRoot::onBeforeSwitchMessageImportance(RootItem* selected_item, const QList<ImportanceChange>& changes) {
  Q_UNUSED(selected_item)

  auto cache = dynamic_cast<CacheForServiceRoot*>(this);

  if (cache != nullptr) {
    // Now, we need to separate the changes because of Nextcloud API limitations.
    QList<Message> mark_starred_msgs;
    QList<Message> mark_unstarred_msgs;

    for (const ImportanceChange& pair : changes) {
      if (pair.second == RootItem::Importance::Important) {
        mark_starred_msgs.append(pair.first);
      }
      else {
        mark_unstarred_msgs.append(pair.first);
      }
    }

    if (!mark_starred_msgs.isEmpty()) {
      cache->addMessageStatesToCache(mark_starred_msgs, RootItem::Importance::Important);
    }

    if (!mark_unstarred_msgs.isEmpty()) {
      cache->addMessageStatesToCache(mark_unstarred_msgs, RootItem::Importance::NotImportant);
    }
  }
}

void ServiceRoot::onAfterSwitchMessageImportance(RootItem* selected_item, const QList<ImportanceChange>& changes) {
  Q_UNUSED(selected_item)
  Q_UNUSED(changes)

  // NOTE: We know that some messages were marked as starred or unstarred. Starred count
  // is not displayed anywhere in feed list except "Important articles" item.
  auto in = importantNode();

  if (in != nullptr) {
    in->updateCounts();
    itemChanged({in});
  }
}

void ServiceRoot::onBeforeMessagesDelete(RootItem* selected_item, const QList<Message>& messages) {
  Q_UNUSED(selected_item)
  Q_UNUSED(messages)
}

void ServiceRoot::onBeforeLabelMessageAssignmentChanged(const QList<Label*>& labels,
                                                        const QList<Message>& messages,
                                                        bool assign) {
  auto cache = dynamic_cast<CacheForServiceRoot*>(this);

  if (cache != nullptr) {
    qlinq::from(labels).for_each([cache, messages, assign](Label* lbl) {
      cache->addLabelsAssignmentsToCache(messages, lbl, assign);
    });
  }
}

void ServiceRoot::onAfterLabelMessageAssignmentChanged(const QList<Label*>& labels,
                                                       const QList<Message>& messages,
                                                       bool assign) {
  Q_UNUSED(messages)
  Q_UNUSED(assign)

  for (Label* lbl : labels) {
    lbl->updateCounts();
  };

  auto list = qlinq::from(labels).ofType<RootItem*>();
  account()->itemChanged(list.toList());
}

void ServiceRoot::onBeforeMessagesRestoredFromBin(RootItem* selected_item, const QList<Message>& messages) {
  Q_UNUSED(selected_item)
  Q_UNUSED(messages)
}

void ServiceRoot::refreshAfterArticlesChange(const QList<Feed*>& feeds,
                                             const QList<Message>& messages,
                                             bool refresh_bin,
                                             bool refresh_only_bin) {
  Q_UNUSED(feeds)

  if (refresh_only_bin) {
    m_recycleBin->updateCounts();
    itemChanged({m_recycleBin});
  }
  else {
    auto feeds_hashed = getPrimaryIdHashedSubTreeFeeds();
    auto msgs_linq = qlinq::from(messages);
    auto feed_ids = msgs_linq
                      .select([](const Message& msg) {
                        return msg.m_feedId;
                      })
                      .distinct();

    if (feed_ids.isEmpty() || feed_ids.size() > 20) {
      updateCounts();
      itemChanged({getSubTree<RootItem>()});
    }
    else {
      QList<RootItem*> to_update;

      for (int feed_id : feed_ids) {
        auto* fd = feeds_hashed.value(feed_id);
        fd->updateCounts();

        to_update << fd;
      }

      if (m_importantNode != nullptr && msgs_linq.any([](const Message& msg) {
            return msg.m_isImportant;
          })) {
        m_importantNode->updateCounts();
        to_update << m_importantNode;
      }

      if (m_unreadNode != nullptr) {
        m_unreadNode->updateCounts();
        to_update << m_unreadNode;
      }

      if (m_labelsNode != nullptr) {
        auto msg_lbls = msgs_linq
                          .selectMany([](const Message& msg) {
                            return qlinq::from(msg.m_assignedLabels);
                          })
                          .distinct();

        for (Label* lbl : msg_lbls) {
          if (lbl != nullptr) {
            lbl->updateCounts();
            to_update << lbl;
          }
        }
      }

      if (refresh_bin) {
        m_recycleBin->updateCounts();
        to_update << m_recycleBin;
      }

      itemChanged(to_update);
    }
  }
}

void ServiceRoot::onAfterMessagesRestoredFromBin(RootItem* selected_item, const QList<Message>& messages) {
  refreshAfterArticlesChange({}, messages, true, false);
}

void ServiceRoot::onAfterMessagesDelete(RootItem* selected_item, const QList<Message>& messages) {
  refreshAfterArticlesChange({},
                             messages,
                             true,
                             selected_item != nullptr && selected_item->kind() == RootItem::Kind::Bin);
}

void ServiceRoot::onAfterSetMessagesRead(RootItem* selected_item,
                                         const QList<Message>& messages,
                                         RootItem::ReadStatus read) {
  refreshAfterArticlesChange({},
                             messages,
                             true,
                             selected_item != nullptr && selected_item->kind() == RootItem::Kind::Bin);
}

void ServiceRoot::onAfterFeedsPurged(const QList<Feed*>& feeds) {
  Q_UNUSED(feeds)

  refreshAfterArticlesChange({}, {}, false, false);
}

QNetworkProxy ServiceRoot::networkProxyForItem(RootItem* item) const {
  Q_UNUSED(item)

  return networkProxy();
}

CacheForServiceRoot* ServiceRoot::toCache() {
  return dynamic_cast<CacheForServiceRoot*>(this);
}

const CacheForServiceRoot* ServiceRoot::toCache() const {
  return dynamic_cast<const CacheForServiceRoot*>(this);
}

void ServiceRoot::resortAccountTree(RootItem* tree,
                                    const QMap<QString, QVariantMap>& custom_category_data,
                                    const QMap<QString, QVariantMap>& custom_feed_data) const {
  // Iterate tree and rearrange children.
  QList<RootItem*> traversable_items;

  traversable_items.append(tree);

  while (!traversable_items.isEmpty()) {
    auto* root = traversable_items.takeFirst();
    auto& chldr = root->childItems();

    // Sort children so that we are sure that feeds are sorted with sort order
    // other item types do not matter.
    std::sort(chldr.begin(), chldr.end(), [&](const RootItem* lhs, const RootItem* rhs) {
      if (lhs->kind() == RootItem::Kind::Feed && rhs->kind() == RootItem::Kind::Feed) {
        auto lhs_order = custom_feed_data[lhs->customId()].value(QSL("sort_order")).toInt();
        auto rhs_order = custom_feed_data[rhs->customId()].value(QSL("sort_order")).toInt();

        return lhs_order < rhs_order;
      }
      else if (lhs->kind() == RootItem::Kind::Category && rhs->kind() == RootItem::Kind::Category) {
        auto lhs_order = custom_category_data[lhs->customId()].value(QSL("sort_order")).toInt();
        auto rhs_order = custom_category_data[rhs->customId()].value(QSL("sort_order")).toInt();

        return lhs_order < rhs_order;
      }
      else {
        return lhs->kind() < rhs->kind();
      }
    });

    traversable_items.append(root->childItems());
  }
}

ServiceRoot::LabelOperation operator|(ServiceRoot::LabelOperation lhs, ServiceRoot::LabelOperation rhs) {
  return static_cast<ServiceRoot::LabelOperation>(static_cast<char>(lhs) | static_cast<char>(rhs));
}

ServiceRoot::LabelOperation operator&(ServiceRoot::LabelOperation lhs, ServiceRoot::LabelOperation rhs) {
  return static_cast<ServiceRoot::LabelOperation>(static_cast<char>(lhs) & static_cast<char>(rhs));
}

FeedFetchResult ServiceRoot::obtainNewMessagesForUpdate(Feed* feed,
                                                        const QHash<ServiceRoot::BagOfMessages, QStringList>&
                                                          stated_messages,
                                                        const QHash<QString, QStringList>& tagged_messages) {
  return {obtainNewMessages(feed, stated_messages, tagged_messages), {}};
}

MessageUpdateReport ServiceRoot::updateMessages(QList<Message>& messages,
                                                Feed* feed,
                                                bool recalculate_counts,
                                                MessageUpdateDetail detail) {
  MessageUpdateReport report;
  try {
    if (!messages.isEmpty()) {
      qDebugNN << LOGSEC_CORE << "Updating messages in DB.";
      report =
        DatabaseQueries::updateMessages(qApp->database(), qApp->settings(), messages, feed, false, false, detail);
      if (!report.succeeded()) {
        return report;
      }
    }
    else {
      qDebugNN << "No messages to be updated/added in DB for feed" << QUOTE_W_SPACE_DOT(feed->customId());
    }

    const auto removed_ids = feed->removeUnwantedArticles();
    const QSet<int> removed_id_set(removed_ids.cbegin(), removed_ids.cend());
    for (auto& article : report.m_results) {
      article.m_removedByCleanup = removed_id_set.contains(article.m_id);
    }

    if (recalculate_counts && (!removed_ids.isEmpty() || !report.m_all.isEmpty() || report.labelChanges() > 0)) {
      feed->updateCounts();
      if (recycleBin() != nullptr) {
        recycleBin()->updateCounts();
      }
      if (importantNode() != nullptr) {
        importantNode()->updateCounts();
      }
      if (unreadNode() != nullptr) {
        unreadNode()->updateCounts();
      }
      if (labelsNode() != nullptr) {
        labelsNode()->updateCounts();
      }
      if (probesNode() != nullptr) {
        probesNode()->updateCounts();
      }
    }

    report.m_all = qlinq::from(report.m_all)
                     .where([&](const Message& msg) {
                       return !removed_id_set.contains(msg.m_id);
                     })
                     .toList();
    report.m_unread = qlinq::from(report.m_unread)
                        .where([&](const Message& msg) {
                          return !removed_id_set.contains(msg.m_id);
                        })
                        .toList();
  }
  catch (...) {
    report.captureFailure();
  }

  // Model items are refreshed by the downloader or the manual-processing UI.
  return report;
}
