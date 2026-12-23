// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/messagesview.h"

#include "core/feedsmodel.h"
#include "core/messagesmodel.h"
#include "core/messagesproxymodel.h"
#include "definitions/definitions.h"
#include "gui/dialogs/formcopyarticledata.h"
#include "gui/dialogs/formmain.h"
#include "gui/messagebox.h"
#include "gui/reusable/labelsmenu.h"
#include "gui/reusable/styleditemdelegate.h"
#include "gui/reusable/treeviewcolumnsmenu.h"
#include "gui/toolbars/messagestoolbar.h"
#include "miscellaneous/application.h"
#include "miscellaneous/externaltool.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/iconfactory.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "network-web/webfactory.h"
#include "qnamespace.h"
#include "qtlinq/qtlinq.h"
#include "services/abstract/labelsnode.h"
#include "services/abstract/serviceroot.h"

#include <QClipboard>
#include <QFileInfo>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMenu>
#include <QProcess>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTimer>

MessagesView::MessagesView(QWidget* parent)
  : BaseTreeView(parent), m_contextMenu(nullptr), m_columnsAdjusted(false), m_processingAnyMouseButton(false),
  m_processingRightMouseButton(false), m_currentColumnProfile(ColumnProfile::Default) {
  m_sourceModel = qApp->feedReader()->messagesModel();
  m_proxyModel = qApp->feedReader()->messagesProxyModel();
  m_sourceModel->setView(this);

  // Forward count changes to the view.
  createConnections();
  setModel(m_proxyModel);
  setupAppearance();
  m_defaultColumnProfileState = saveHeaderState();
  setupArticleMarkingPolicy();

  reloadFontSettings();
}

MessagesView::~MessagesView() {
  qDebugNN << LOGSEC_GUI << "Destroying MessagesView instance.";
}

void MessagesView::reloadFontSettings() {
  m_sourceModel->setupFonts();
  const bool fixed_height = qApp->settings()->value(GROUP(GUI), SETTING(GUI::HeightRowMessages)).toInt() > 0;

  setUniformRowHeights(fixed_height || (!wordWrap() && m_sourceModel->hasUniformFontHeights()));
  scheduleDelayedItemsLayout();
}

void MessagesView::setupArticleMarkingPolicy() {
  cancelDelayedArticleMarking();

  m_articleMarkingPolicy =
    ArticleMarkingPolicy(qApp->settings()->value(GROUP(Messages), SETTING(Messages::ArticleMarkOnSelection)).toInt());
  m_articleMarkingDelay =
    qApp->settings()->value(GROUP(Messages), SETTING(Messages::ArticleMarkOnSelectionDelay)).toInt();

  m_delayedArticleMarker.setSingleShot(true);
  m_delayedArticleMarker.setInterval(m_articleMarkingDelay);
}

void MessagesView::saveActiveColumnProfile() {
  qApp->settings()->setValue(GROUP(GUI),
                             columnProfileSettingsKey(columnProfilesEnabled() ? m_currentColumnProfile
                                                                              : ColumnProfile::Default),
                             QString(saveHeaderState().toBase64()));
}

void MessagesView::restoreInitialColumnProfile() {
  m_currentColumnProfile = ColumnProfile::Default;
  restoreColumnProfile(m_currentColumnProfile);
}

BaseTreeView::ColumnSortStates MessagesView::columnSortStates() const {
  SortColumnsAndOrders orders = m_sourceModel->sortColumnAndOrders();
  ColumnSortStates states;

  for (int i = 0; i < orders.m_columns.size(); i++) {
    states.append(QPair<int, Qt::SortOrder>(orders.m_columns.at(i), orders.m_orders.at(i)));
  }

  return states;
}

void MessagesView::restoreColumnSortStates(const ColumnSortStates& states) {
  const ColumnSortStates restored_states =
    states.isEmpty() ? ColumnSortStates{{MSG_MDL_DCREATED_INDEX, Qt::SortOrder::DescendingOrder},
    {MSG_MDL_TITLE_INDEX, Qt::SortOrder::AscendingOrder}}
                     : states;

  m_sourceModel->clearSortStates();

  for (int i = qMin(int(restored_states.size()), MAX_MULTICOLUMN_SORT_STATES) - 1; i >= 0; i--) {
    m_sourceModel->addSortState(restored_states.at(i).first, restored_states.at(i).second, true);
  }

  updateSortIndicator();
}

void MessagesView::fetchFullSelectedArticles() {
  const QModelIndexList selected_indexes = selectionModel()->selectedRows();

  if (selected_indexes.isEmpty()) {
    return;
  }

  const QModelIndexList mapped_indexes = m_proxyModel->mapListToSource(selected_indexes);

  m_sourceModel->fetchFullArticleContents(mapped_indexes);

  const QModelIndex current_index = selectionModel()->currentIndex();

  if (current_index.isValid() && selected_indexes.size() == 1) {
    requestArticleDisplay(m_sourceModel->messageForRow(m_proxyModel->mapToSource(current_index).row()));
  }
  else {
    requestArticleHiding();
  }
}

void MessagesView::goToMotherFeed(bool edit_feed_also) {
  if (selectionModel()->selectedRows().size() == 1) {
    const Message message =
      m_sourceModel->messageForRow(m_proxyModel->mapToSource(selectionModel()->selectedRows().at(0)).row());

    Feed* feed = m_sourceModel->feedById(message.m_feedId);

    if (feed != nullptr) {
      emit selectInFeedsView(feed);
    }

    if (edit_feed_also) {
      m_sourceModel->editFeedOfMessage(message);
    }
  }
}

void MessagesView::editFeedOfSelectedMessage() {
  goToMotherFeed(true);
}

void MessagesView::copyDataOfSelectedArticles() const {
  copyDataOfSelectedArticlesImpl(true);
}

void MessagesView::copyDataOfSelectedArticlesWithoutDialog() const {
  copyDataOfSelectedArticlesImpl(false);
}

void MessagesView::copyDataOfSelectedArticlesImpl(bool show_dialog) const {
  const QModelIndexList selected_indexes = selectionModel()->selectedRows();

  if (selected_indexes.isEmpty()) {
    return;
  }

  const QModelIndexList mapped_indexes = m_proxyModel->mapListToSource(selected_indexes);
  std::optional<PatternDecision> pattern;

  if (show_dialog) {
    FormCopyArticleData ask(m_sourceModel, qApp->mainFormWidget());

    pattern = ask.pattern();
  }
  else {
    pattern = PatternDecision{
      qApp->settings()->value(GROUP(Messages), SETTING(Messages::CopyArticlePattern)).toString(),
      qApp->settings()->value(GROUP(Messages), SETTING(Messages::CopyArticleEscapeCsv)).toBool()};
  }

  if (!pattern.has_value()) {
    return;
  }

  const auto dta = m_sourceModel->formattedDataOfArticles(pattern->m_pattern, pattern->m_escapeCsv, mapped_indexes);

  if (QGuiApplication::clipboard() != nullptr && !dta.isEmpty()) {
    QGuiApplication::clipboard()->setText(dta, QClipboard::Mode::Clipboard);
  }
}

void MessagesView::updateSortIndicator() {
  const ColumnSortStates states = columnSortStates();
  const QSignalBlocker blocker(header());

  if (!states.isEmpty()) {
    header()->setSortIndicator(states.constFirst().first, states.constFirst().second);
  }
}

void MessagesView::reselectArticle(bool ensure_article_reviewed, bool do_not_modify_selection, int article_id) {
  if (article_id <= 0) {
    if (ensure_article_reviewed) {
      requestArticleHiding();
    }

    return;
  }

  QModelIndex idx = m_sourceModel->indexForMessage(article_id);
  QModelIndex idx_to_select;

  if (!idx.isValid()) {
    // Nothing to select because the source article is no longer available in the
    // source model.
  }
  else {
    idx_to_select = m_proxyModel->mapFromSource(idx);
  }

  if (idx_to_select.isValid()) {
    auto msg_is_read = m_sourceModel->messageForRow(idx.row()).m_isRead;

    if (!msg_is_read) {
      m_processingRightMouseButton = true;
    }

    setCurrentIndex(idx_to_select);

    if (!msg_is_read) {
      m_processingRightMouseButton = false;
    }

    if (!do_not_modify_selection) {
      reselectIndexes({idx_to_select});
    }

    if (ensure_article_reviewed) {
      scrollTo(idx_to_select,
               !m_processingAnyMouseButton &&
               qApp->settings()->value(GROUP(Messages), SETTING(Messages::KeepCursorInCenter)).toBool()
                 ? QAbstractItemView::ScrollHint::PositionAtCenter
                 : QAbstractItemView::ScrollHint::EnsureVisible);

      requestArticleDisplay(m_sourceModel->messageForRow(idx.row()));
    }
  }
  else {
    // The article is no longer available in the proxy or source models.
    requestArticleHiding();
  }
}

void MessagesView::onSortIndicatorChanged(int column, Qt::SortOrder order) {
  if (QApplication::queryKeyboardModifiers().testFlag(Qt::KeyboardModifier::ControlModifier)) {
    const ColumnSortStates states = columnSortStates();

    // The header shows the primary key, so Qt cannot toggle secondary keys itself.
    for (int i = 1; i < states.size(); i++) {
      if (states.at(i).first == column) {
        order = states.at(i).second == Qt::SortOrder::AscendingOrder ? Qt::SortOrder::DescendingOrder
                                                                     : Qt::SortOrder::AscendingOrder;
        break;
      }
    }
  }

  m_sourceModel->addSortState(column, order, false);
  updateSortIndicator();
  m_sourceModel->sortArticles();
  reselectArticle(true, false, m_sourceModel->additionalArticleId());
}

void MessagesView::reactOnExternalDataChange(RootItem* item, FeedsModel::ExternalDataChange cause) {
  if (m_sourceModel->loadedItem() == nullptr) {
    qWarningNN << LOGSEC_MESSAGEMODEL << "Not reacting on external article data change because nothing is selected.";
    return;
  }

  if (item != nullptr && item->account() != m_sourceModel->loadedItem()->account()) {
    qWarningNN << LOGSEC_MESSAGEMODEL
               << "Not reacting on external article data change because different account is selected.";
    return;
  }

  switch (cause) {
    case FeedsModel::ExternalDataChange::MarkedRead:
    case FeedsModel::ExternalDataChange::MarkedUnread: {
      // We refresh model data (no DB writes) to make sure the user
      // sees latest article versions.
      //
      // Only changed portions of the model are changed, all selections are retained.
      m_sourceModel->markArticleDataReadUnread(cause == FeedsModel::ExternalDataChange::MarkedRead);
      break;
    }

    case FeedsModel::ExternalDataChange::ListFilterChanged:
      reselectArticle(true, false, m_sourceModel->additionalArticleId());
      break;

    case FeedsModel::ExternalDataChange::AccountSyncedIn:
    case FeedsModel::ExternalDataChange::DatabaseCleaned:
    case FeedsModel::ExternalDataChange::RecycleBinRestored:
    case FeedsModel::ExternalDataChange::FeedFetchFinished:
    case FeedsModel::ExternalDataChange::MarkedAllReadFromNotification:
    default: {
      bool articles_could_be_removed = cause == FeedsModel::ExternalDataChange::AccountSyncedIn ||
        cause == FeedsModel::ExternalDataChange::DatabaseCleaned ||
        cause == FeedsModel::ExternalDataChange::RecycleBinRestored;

      // With these external changes, some articles might actually be
      // removed. We do data re-fetch here, selection will be lost
      // but we try to re-select the same article as before.
      m_sourceModel->loadMessages(m_sourceModel->loadedItem(), !articles_could_be_removed);
      reselectArticle(true, false, m_sourceModel->additionalArticleId());
      break;
    }
  }
}

void MessagesView::createConnections() {
  connect(&m_delayedArticleMarker, &QTimer::timeout, this, &MessagesView::markSelectedMessagesReadDelayed);
  connect(this, &MessagesView::doubleClicked, this, &MessagesView::openSelectedSourceMessagesExternally);

  // Adjust columns when layout gets changed.
  connect(header(), &QHeaderView::geometriesChanged, this, &MessagesView::adjustColumns);
  connect(header(), &QHeaderView::sortIndicatorChanged, this, &MessagesView::onSortIndicatorChanged);
  connect(header(), &QHeaderView::sectionResized, this, [this](int column, int old_size, int new_size) {
    if (column == MSG_MDL_TITLE_INDEX && old_size != new_size && wordWrap() && !uniformRowHeights()) {
      scheduleDelayedItemsLayout();
    }
  });
}

void MessagesView::keyboardSearch(const QString& search) {
  // WARNING: This is quite hacky way how to force selection of next item even
  // with extended selection enabled.
  setSelectionMode(QAbstractItemView::SelectionMode::SingleSelection);
  QTreeView::keyboardSearch(search);
  setSelectionMode(QAbstractItemView::SelectionMode::ExtendedSelection);
}

void MessagesView::setupAppearance() {
  if (qApp->settings()->value(GROUP(Messages), SETTING(Messages::MultilineArticleList)).toBool()) {
    // Enable some word wrapping for multiline list items.
    //
    // NOTE: If user explicitly changed height of rows, then respect this even if he enabled multiline support.
    setUniformRowHeights(qApp->settings()->value(GROUP(GUI), SETTING(GUI::HeightRowMessages)).toInt() > 0);
    setWordWrap(true);
    setTextElideMode(Qt::TextElideMode::ElideNone);
  }
  else {
    setUniformRowHeights(qApp->settings()->value(GROUP(GUI), SETTING(GUI::HeightRowMessages)).toInt() > 0 ||
                         m_sourceModel->hasUniformFontHeights());
    setWordWrap(false);
    setTextElideMode(Qt::TextElideMode::ElideRight);
  }

  setFocusPolicy(Qt::FocusPolicy::StrongFocus);
  setAcceptDrops(false);
  setDragEnabled(false);
  setDragDropMode(QAbstractItemView::DragDropMode::NoDragDrop);
  setExpandsOnDoubleClick(false);
  setRootIsDecorated(false);
  setEditTriggers(QAbstractItemView::EditTrigger::NoEditTriggers);
  setItemsExpandable(false);
  setSortingEnabled(true);
  setSelectionMode(QAbstractItemView::SelectionMode::ExtendedSelection);
  setItemDelegate(new StyledItemDelegate(qApp->settings()->value(GROUP(GUI), SETTING(GUI::HeightRowMessages)).toInt(),
                                         qApp->settings()
                                         ->value(GROUP(Messages), SETTING(Messages::ArticleListPadding))
                                         .toInt(),
                                         this,
                                         MSG_MDL_TITLE_INDEX));

  header()->setDefaultSectionSize(MESSAGES_VIEW_DEFAULT_COL);
  header()->setMinimumSectionSize(MESSAGES_VIEW_MINIMUM_COL);
  header()->setFirstSectionMovable(true);
  header()->setSectionResizeMode(MSG_MDL_TITLE_INDEX, QHeaderView::ResizeMode::Stretch);

  adjustColumns();
}

void MessagesView::switchColumnProfileForItem(RootItem* item, bool save_current_profile) {
  if (!columnProfilesEnabled()) {
    if (save_current_profile) {
      saveActiveColumnProfile();
    }

    m_currentColumnProfile = ColumnProfile::Default;
    return;
  }

  const ColumnProfile new_profile = columnProfileForItem(item);

  if (new_profile == m_currentColumnProfile) {
    if (save_current_profile) {
      saveActiveColumnProfile();
    }

    return;
  }

  if (save_current_profile) {
    saveActiveColumnProfile();
  }

  restoreColumnProfile(new_profile);
  m_currentColumnProfile = new_profile;
}

bool MessagesView::addColumnsContextMenuItems(TreeViewColumnsMenu* menu, int highlighted_section) {
  Q_UNUSED(highlighted_section)

  QAction* act_column_profiles =
    menu->addAction(qApp->icons()->fromTheme(QSL("view-list-details")), tr("Use source-specific article list columns"));

  act_column_profiles->setCheckable(true);
  act_column_profiles->setChecked(columnProfilesEnabled());
  connect(act_column_profiles, &QAction::triggered, this, &MessagesView::setColumnProfilesEnabled);

  return true;
}

void MessagesView::restoreColumnProfile(ColumnProfile profile) {
  const QString state = qApp->settings()->value(GROUP(GUI), columnProfileSettingsKey(profile)).toString();
  const QSignalBlocker blocker(header());

  if (state.isEmpty()) {
    applyDefaultColumnProfile(profile);
  }
  else {
    auto data = QByteArray::fromBase64(state.toLocal8Bit());
    auto saved_header = QJsonDocument::fromJson(data).object();

    if (saved_header.value(QSL("header_count")).toInt() == MSG_MDL_CONTENTS_KIND &&
        header()->count() == MSG_MDL_CONTENTS_KIND + 1) {
      const auto prefix = QSL("header_%1_").arg(MSG_MDL_CONTENTS_KIND);
      saved_header[QSL("header_count")] = header()->count();
      saved_header[prefix + QSL("idx")] = MSG_MDL_CONTENTS_KIND;
      saved_header[prefix + QSL("size")] = header()->defaultSectionSize();
      saved_header[prefix + QSL("hidden")] = true;
      data = QJsonDocument(saved_header).toJson(QJsonDocument::Compact);
    }

    restoreHeaderState(data);
  }
}

void MessagesView::applyDefaultColumnProfile(ColumnProfile profile) {
  restoreHeaderState(m_defaultColumnProfileState);

  QList<int> visible_columns = {MSG_MDL_READ_INDEX,
                                MSG_MDL_IMPORTANT_INDEX,
                                MSG_MDL_TITLE_INDEX,
                                MSG_MDL_AUTHOR_INDEX,
                                MSG_MDL_DCREATED_INDEX,
                                MSG_MDL_DRETRIEVED_INDEX};

  switch (profile) {
    case ColumnProfile::Category:
    case ColumnProfile::Account:
      visible_columns.append(MSG_MDL_FEED_TITLE_INDEX);
      break;

    case ColumnProfile::Labels:
      visible_columns = {MSG_MDL_READ_INDEX,
                         MSG_MDL_IMPORTANT_INDEX,
                         MSG_MDL_TITLE_INDEX,
                         MSG_MDL_FEED_TITLE_INDEX,
                         MSG_MDL_LABELS,
                         MSG_MDL_DCREATED_INDEX,
                         MSG_MDL_DRETRIEVED_INDEX};
      break;

    case ColumnProfile::Label:
      visible_columns.append(MSG_MDL_FEED_TITLE_INDEX);
      break;

    case ColumnProfile::Probes:
    case ColumnProfile::Probe:
      visible_columns = {MSG_MDL_READ_INDEX,
                         MSG_MDL_IMPORTANT_INDEX,
                         MSG_MDL_DELETED_INDEX,
                         MSG_MDL_TITLE_INDEX,
                         MSG_MDL_FEED_TITLE_INDEX,
                         MSG_MDL_CONTENTS_INDEX,
                         MSG_MDL_DCREATED_INDEX,
                         MSG_MDL_DRETRIEVED_INDEX,
                         MSG_MDL_SCORE_INDEX};
      break;

    case ColumnProfile::Important:
      visible_columns.append(MSG_MDL_FEED_TITLE_INDEX);
      break;

    case ColumnProfile::Unread:
      visible_columns = {MSG_MDL_READ_INDEX,
                         MSG_MDL_TITLE_INDEX,
                         MSG_MDL_AUTHOR_INDEX,
                         MSG_MDL_FEED_TITLE_INDEX,
                         MSG_MDL_DCREATED_INDEX,
                         MSG_MDL_DRETRIEVED_INDEX};
      break;

    case ColumnProfile::Bin:
      visible_columns = {MSG_MDL_READ_INDEX,
                         MSG_MDL_IMPORTANT_INDEX,
                         MSG_MDL_DELETED_INDEX,
                         MSG_MDL_PDELETED_INDEX,
                         MSG_MDL_TITLE_INDEX,
                         MSG_MDL_FEED_TITLE_INDEX,
                         MSG_MDL_DCREATED_INDEX,
                         MSG_MDL_DRETRIEVED_INDEX};
      break;

    case ColumnProfile::Default:
    case ColumnProfile::Feed:
      break;
  }

  setColumnProfileVisibility(visible_columns);

  restoreColumnSortStates({});
}

void MessagesView::setColumnProfileVisibility(const QList<int>& visible_columns) {
  for (int i = 0; i < header()->count(); i++) {
    setColumnHidden(i, !visible_columns.contains(i));
  }
}

bool MessagesView::columnProfilesEnabled() const {
  return qApp->settings()->value(GROUP(Messages), SETTING(Messages::ArticleListColumnProfiles)).toBool();
}

void MessagesView::setColumnProfilesEnabled(bool enabled) {
  if (enabled == columnProfilesEnabled()) {
    return;
  }

  saveActiveColumnProfile();
  qApp->settings()->setValue(GROUP(Messages), Messages::ArticleListColumnProfiles, enabled);

  m_currentColumnProfile = enabled ? columnProfileForItem(m_sourceModel->loadedItem()) : ColumnProfile::Default;
  restoreColumnProfile(m_currentColumnProfile);
  m_sourceModel->fetchInitialArticles();
  reselectArticle(true, false, m_sourceModel->additionalArticleId());
}

MessagesView::ColumnProfile MessagesView::columnProfileForItem(const RootItem* item) const {
  if (item == nullptr) {
    return ColumnProfile::Default;
  }

  switch (item->kind()) {
    case RootItem::Kind::Feed:
      return ColumnProfile::Feed;

    case RootItem::Kind::Category:
      return ColumnProfile::Category;

    case RootItem::Kind::ServiceRoot:
      return ColumnProfile::Account;

    case RootItem::Kind::Labels:
      return ColumnProfile::Labels;

    case RootItem::Kind::Label:
      return ColumnProfile::Label;

    case RootItem::Kind::Probes:
      return ColumnProfile::Probes;

    case RootItem::Kind::Probe:
      return ColumnProfile::Probe;

    case RootItem::Kind::Important:
      return ColumnProfile::Important;

    case RootItem::Kind::Unread:
      return ColumnProfile::Unread;

    case RootItem::Kind::Bin:
      return ColumnProfile::Bin;

    case RootItem::Kind::Root:
      return ColumnProfile::Default;
  }

  return ColumnProfile::Default;
}

const QString& MessagesView::columnProfileSettingsKey(ColumnProfile profile) const {
  switch (profile) {
    case ColumnProfile::Feed:
      return GUI::MessageViewStateFeed;

    case ColumnProfile::Category:
      return GUI::MessageViewStateCategory;

    case ColumnProfile::Account:
      return GUI::MessageViewStateAccount;

    case ColumnProfile::Labels:
      return GUI::MessageViewStateLabels;

    case ColumnProfile::Label:
      return GUI::MessageViewStateLabel;

    case ColumnProfile::Probes:
      return GUI::MessageViewStateProbes;

    case ColumnProfile::Probe:
      return GUI::MessageViewStateProbe;

    case ColumnProfile::Important:
      return GUI::MessageViewStateImportant;

    case ColumnProfile::Unread:
      return GUI::MessageViewStateUnread;

    case ColumnProfile::Bin:
      return GUI::MessageViewStateBin;

    case ColumnProfile::Default:
      return GUI::MessageViewState;
  }

  return GUI::MessageViewState;
}

void MessagesView::focusInEvent(QFocusEvent* event) {
  QTreeView::focusInEvent(event);

  qDebugNN << LOGSEC_GUI << "Message list got focus with reason" << QUOTE_W_SPACE_DOT(event->reason());

  if ((event->reason() == Qt::FocusReason::TabFocusReason || event->reason() == Qt::FocusReason::BacktabFocusReason ||
       event->reason() == Qt::FocusReason::ShortcutFocusReason) &&
      currentIndex().isValid()) {
    selectionModel()->select(currentIndex(),
                             QItemSelectionModel::SelectionFlag::Select | QItemSelectionModel::SelectionFlag::Rows);
  }
}

void MessagesView::keyPressEvent(QKeyEvent* event) {
  BaseTreeView::keyPressEvent(event);

  if (event->key() == Qt::Key::Key_Delete) {
    deleteSelectedMessages();
  }
  else if (event->key() == Qt::Key::Key_Backspace) {
    restoreSelectedMessages();
  }
}

void MessagesView::contextMenuEvent(QContextMenuEvent* event) {
  const QModelIndex clicked_index = indexAt(event->pos());

  if (!clicked_index.isValid()) {
    BaseTreeView::contextMenuEvent(event);
  }
  else {
    // Context menu is not initialized, initialize.
    initializeContextMenu();
    m_contextMenu->exec(event->globalPos());
  }
}

QList<Message> MessagesView::selectedMessages() const {
  if (m_sourceModel->loadedItem() == nullptr) {
    return {};
  }

  const auto mapped_indexes = m_proxyModel->mapListToSource(selectionModel()->selectedRows());
  QList<int> rows;
  rows.reserve(mapped_indexes.size());

  for (const auto& index : mapped_indexes) {
    rows.append(index.row());
  }

  return m_sourceModel->messagesAt(rows);
}

void MessagesView::initializeContextMenu() {
  if (m_contextMenu == nullptr) {
    m_contextMenu = new QMenu(tr("Context menu for articles"), this);
  }

  m_contextMenu->clear();

  // A submenu owns its menu action and can retain the previous selection after clear().
  for (auto* submenu : m_contextMenu->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly)) {
    delete submenu;
  }

  const auto selected_messages = selectedMessages();

  // External tools.
  QMenu* menu_ext_tools = new QMenu(tr("Open with external tool"), m_contextMenu);
  auto tools = ExternalTool::toolsFromSettings(qApp->settings());

  menu_ext_tools->setIcon(qApp->icons()->fromTheme(QSL("document-open")));

  for (const ExternalTool& tool : std::as_const(tools)) {
    QAction* act_tool =
      new QAction(QFileInfo(tool.name().simplified().isEmpty() ? tool.executable() : tool.name().simplified())
                  .fileName(),
                  menu_ext_tools);

    act_tool->setIcon(tool.icon());
    act_tool->setToolTip(tool.executable());
    act_tool->setData(QVariant::fromValue(tool));
    menu_ext_tools->addAction(act_tool);

    connect(act_tool, &QAction::triggered, this, &MessagesView::openSelectedMessagesWithExternalTool);
  }

  if (menu_ext_tools->actions().isEmpty()) {
    QAction* act_not_tools =
      menu_ext_tools->addAction(qApp->icons()->fromTheme(QSL("dialog-information")), tr("No external tools activated"));

    act_not_tools->setEnabled(false);
  }

  // Labels.
  auto labels = m_sourceModel->loadedItem() != nullptr ? m_sourceModel->loadedItem()->account()->labelsNode()->labels()
                                                       : QList<Label*>();
  LabelsMenu* menu_labels_add = new LabelsMenu(m_contextMenu);

  menu_labels_add->setMessages(selected_messages);
  menu_labels_add->setLabels(labels);

  connect(menu_labels_add, &LabelsMenu::setModelArticleLabelIds, this, &MessagesView::onArticleLabelIdsChanged);

  // Rest.
  m_contextMenu->addMenu(menu_ext_tools);
  m_contextMenu->addMenu(menu_labels_add);
  m_contextMenu->addActions({qApp->mainForm()->m_ui->m_actionSendMessageViaEmail,
                             qApp->mainForm()->m_ui->m_actionOpenSelectedSourceArticlesExternally,
                             qApp->mainForm()->m_ui->m_actionOpenSelectedMessagesInternally,
                             qApp->mainForm()->m_ui->m_actionFetchFullSelectedArticles,
                             qApp->mainForm()->m_ui->m_actionGoToMotherFeed,
                             qApp->mainForm()->m_ui->m_actionOpenHomepageOfSelectedArticleFeed,
                             qApp->mainForm()->m_ui->m_actionEditFeedOfSelectedArticle,
                             qApp->mainForm()->m_ui->m_actionPlaySelectedArticlesInMediaPlayer});

#if defined(ENABLE_MEDIAPLAYER)

  if (selected_messages.size() == 1 && !selected_messages.constFirst().m_enclosures.isEmpty()) {
    QMenu* menu_attachments = new QMenu(tr("Play attachment"), m_contextMenu);

    menu_attachments->setIcon(qApp->icons()->fromTheme(QSL("mail-attachment")));

    for (const QSharedPointer<MessageEnclosure>& enclosure : selected_messages.constFirst().m_enclosures) {
      if (enclosure.isNull() || enclosure->url().isEmpty()) {
        continue;
      }

      QAction* action =
        menu_attachments->addAction(enclosure->displayName(menu_attachments->actions().size() + 1));

      action->setData(enclosure->url());
      action->setIcon(qApp->icons()->fromTheme(QSL("player_play"), QSL("media-playback-start")));
      action->setToolTip(enclosure->url());

      connect(action, &QAction::triggered, this, [this, action]() {
        emit playLinkInMediaPlayer(action->data().toString());
      });
    }

    if (!menu_attachments->isEmpty()) {
      m_contextMenu->addMenu(menu_attachments);
    }
  }

#endif

  m_contextMenu->addActions({qApp->mainForm()->m_ui->m_actionCopyDataOfSelectedArticles,
                             qApp->mainForm()->m_ui->m_actionCopyDataOfSelectedArticlesWithoutDialog,
                             qApp->mainForm()->m_ui->m_actionMarkSelectedMessagesAsRead,
                             qApp->mainForm()->m_ui->m_actionMarkSelectedMessagesAsUnread,
                             qApp->mainForm()->m_ui->m_actionSwitchImportanceOfSelectedMessages,
                             qApp->mainForm()->m_ui->m_actionDeleteSelectedMessages,
                             qApp->mainForm()->m_ui->m_actionRestoreSelectedMessages});

  if (m_sourceModel->loadedItem() != nullptr) {
    auto extra_context_menu =
      m_sourceModel->loadedItem()->account()->messageContextActions(selected_messages, *m_contextMenu);

    if (!extra_context_menu.isEmpty()) {
      m_contextMenu->addSeparator();
      m_contextMenu->addActions(extra_context_menu);
    }
  }
}

void MessagesView::mousePressEvent(QMouseEvent* event) {
  m_processingAnyMouseButton = true;
  m_processingRightMouseButton = event->button() == Qt::MouseButton::RightButton;

  QTreeView::mousePressEvent(event);

  m_processingAnyMouseButton = false;
  m_processingRightMouseButton = false;

  switch (event->button()) {
    case Qt::MouseButton::LeftButton: {
      // Make sure that message importance is switched when user
      // clicks the "important" column.
      const QModelIndex clicked_index = indexAt(event->pos());

      if (clicked_index.isValid()) {
        const QModelIndex mapped_index = m_proxyModel->mapToSource(clicked_index);

        if (mapped_index.column() == MSG_MDL_IMPORTANT_INDEX) {
          m_sourceModel->switchMessageImportance(mapped_index.row());
          requestArticleDisplay(m_sourceModel->messageForRow(mapped_index.row()));
        }
        else if (mapped_index.column() == MSG_MDL_READ_INDEX) {
          m_sourceModel->switchMessageReadUnread(mapped_index.row());
          requestArticleDisplay(m_sourceModel->messageForRow(mapped_index.row()));
        }
      }

      break;
    }

    case Qt::MouseButton::MiddleButton: {
      openSelectedMessagesInternally();
    }

    default:
      break;
  }
}

void MessagesView::mouseMoveEvent(QMouseEvent* event) {
  event->accept();
}

void MessagesView::selectionChanged(const QItemSelection& selected, const QItemSelection& deselected) {
  cancelDelayedArticleMarking();

  const int selected_row_count = selectedRowCount();
  const QModelIndex current_index = currentIndex();
  const QModelIndex mapped_current_index = m_proxyModel->mapToSource(current_index);

  qDebugNN << LOGSEC_GUI << "Current row changed - proxy" << QUOTE_W_SPACE(current_index) << "and source"
           << QUOTE_W_SPACE_DOT(mapped_current_index);

  if (mapped_current_index.isValid() && selected_row_count == 1) {
    Message message = m_sourceModel->messageForRow(m_proxyModel->mapToSource(current_index).row());

    // Set this message as read only if current item
    // wasn't changed by "mark selected messages unread" action.
    if (!m_processingRightMouseButton) {
      if (!message.m_isRead) {
        if (m_articleMarkingPolicy == ArticleMarkingPolicy::MarkImmediately) {
          qDebugNN << LOGSEC_GUI << "Marking article as read immediately.";

          m_sourceModel->setMessageRead(mapped_current_index.row(), RootItem::ReadStatus::Read);
          message.m_isRead = true;
        }
        else if (m_articleMarkingPolicy == ArticleMarkingPolicy::MarkWithDelay) {
          qDebugNN << LOGSEC_GUI << "(Re)Starting timer to mark article as read with a delay.";
          m_delayedArticleId = message.m_id;
          m_delayedArticleMarker.start();
        }
        else {
          // NOTE: Article can only be marked as read manually, so just change.
        }
      }
    }

    requestArticleDisplay(message);
  }
  else {
    requestArticleHiding();
  }

  if (selected_row_count > 1) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("%n selected article(s)", nullptr, selected_row_count),
                                    tr("%n selected article(s)", nullptr, selected_row_count)),
                         GuiMessageDestination(false, false, true));
  }
  else {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage({}, {}),
                         GuiMessageDestination(false, false, true));
  }

  if (selected_row_count == 0) {
    setCurrentIndex({});
  }

  if (!m_processingAnyMouseButton && currentIndex().isValid() &&
      qApp->settings()->value(GROUP(Messages), SETTING(Messages::KeepCursorInCenter)).toBool()) {
    scrollTo(currentIndex(), QAbstractItemView::ScrollHint::PositionAtCenter);
  }

  QTreeView::selectionChanged(selected, deselected);
}

void MessagesView::onArticleLabelIdsChanged(const QList<Message>& msgs) {
  m_sourceModel->setMessageLabelsById(msgs);
  QModelIndex current_index = selectionModel()->currentIndex();

  if (current_index.isValid()) {
    requestArticleDisplay(m_sourceModel->messageForRow(m_proxyModel->mapToSource(current_index).row()));
  }
  else {
    requestArticleHiding();
  }
}

void MessagesView::requestArticleDisplay(const Message& msg) {
  m_sourceModel->setAdditionalArticleId(msg.m_id);
  emit currentMessageChanged(msg, m_sourceModel->loadedItem(), m_sourceModel->feedById(msg.m_feedId));
}

void MessagesView::requestArticleHiding() {
  m_sourceModel->setAdditionalArticleId(0);
  emit currentMessageRemoved(m_sourceModel->loadedItem());
}

void MessagesView::cancelDelayedArticleMarking() {
  m_delayedArticleMarker.stop();
  m_delayedArticleId = 0;
}

void MessagesView::markSelectedMessagesReadDelayed() {
  qDebugNN << LOGSEC_GUI << "Delay has passed! Marking article as read NOW.";

  const int delayed_article_id = m_delayedArticleId;
  m_delayedArticleId = 0;

  const QModelIndex current_index = currentIndex();
  const QModelIndex mapped_current_index = m_proxyModel->mapToSource(current_index);

  if (delayed_article_id == 0 || selectedRowCount() != 1 || !mapped_current_index.isValid() ||
      !selectionModel()->isRowSelected(current_index.row(), current_index.parent()) || m_processingRightMouseButton ||
      m_articleMarkingPolicy != ArticleMarkingPolicy::MarkWithDelay) {
    return;
  }

  const Message message = m_sourceModel->messageForRow(mapped_current_index.row());

  if (message.m_id != delayed_article_id || message.m_isRead) {
    return;
  }

  m_sourceModel->setMessageRead(mapped_current_index.row(), RootItem::ReadStatus::Read);

  const QModelIndex new_current_index = m_proxyModel->mapToSource(currentIndex());

  if (selectedRowCount() == 1 && new_current_index.isValid() &&
      selectionModel()->isRowSelected(currentIndex().row(), currentIndex().parent())) {
    const Message current_message = m_sourceModel->messageForRow(new_current_index.row());

    if (current_message.m_id == delayed_article_id) {
      requestArticleDisplay(current_message);
    }
  }
}

void MessagesView::loadItem(RootItem* item) {
  switchColumnProfileForItem(item, true);
  cancelDelayedArticleMarking();

  scrollToTop();
  clearSelection();
  updateSortIndicator();

  m_sourceModel->loadMessages(item);

  bool switch_entire_rtl_list =
    qApp->settings()->value(GROUP(Messages), SETTING(Messages::SwitchArticleListRtl)).toBool();

  if (switch_entire_rtl_list && item != nullptr) {
    if (item->kind() == RootItem::Kind::Feed) {
      auto* fd = item->toFeed();
      setLayoutDirection((fd->rtlBehavior() == RtlBehavior::Everywhere ||
                          fd->rtlBehavior() == RtlBehavior::EverywhereExceptFeedList)
                           ? Qt::LayoutDirection::RightToLeft
                           : Qt::LayoutDirection::LayoutDirectionAuto);
    }
    else {
      auto fds = item->getSubTreeFeeds();
      bool all_feeds_rtl = !fds.isEmpty() && std::all_of(fds.begin(), fds.end(), [](Feed* fd) {
        return fd->rtlBehavior() == RtlBehavior::Everywhere ||
               fd->rtlBehavior() == RtlBehavior::EverywhereExceptFeedList;
      });

      setLayoutDirection(all_feeds_rtl ? Qt::LayoutDirection::RightToLeft : Qt::LayoutDirection::LayoutDirectionAuto);
    }
  }
  else {
    setLayoutDirection(Qt::LayoutDirection::LayoutDirectionAuto);
  }

  requestArticleHiding();
}

void MessagesView::changeFilter(MessagesProxyModel::MessageListFilter filter,
                                FilteringProxyModel::FilterMatchMode mode) {
  m_proxyModel->setMessageListFilter(filter, mode);

  // NOTE: Proxy model is normally not dynamically filtered, but when user changes filter
  // explicitly, then yes, we need to do something.
  m_proxyModel->invalidate();

  qApp->showGuiMessage(Notification::Event::GeneralEvent,
                       GuiMessage(tr("Filtering changed"),
                                  tr("%n article(s) left after filtering change", nullptr, m_proxyModel->rowCount())),
                       GuiMessageDestination(false, false, true));
  reactOnExternalDataChange(m_sourceModel->loadedItem(), FeedsModel::ExternalDataChange::ListFilterChanged);
}

void MessagesView::openSelectedSourceMessagesExternally() {
  auto rws = selectionModel()->selectedRows();
  QList<QUrl> links = qlinq::from(rws)
    .select([ = ](const QModelIndex& index) {
    return QUrl(m_sourceModel->messageForRow(m_proxyModel->mapToSource(index).row())
                .m_url.replace(QRegularExpression(QSL("[\\t\\n]")), QString()));
  })
    .toList();

  qApp->web()->openUrlInExternalBrowser(links, true, true);

  if (!selectionModel()->selectedRows().isEmpty() &&
      qApp->settings()->value(GROUP(Messages), SETTING(Messages::MarkReadAfterOpenedExtInt)).toBool()) {
    QTimer::singleShot(0, this, &MessagesView::markSelectedMessagesRead);
  }
}

#if defined(ENABLE_MEDIAPLAYER)
void MessagesView::playSelectedArticleInMediaPlayer() {
  auto rws = selectionModel()->selectedRows();

  if (!rws.isEmpty()) {
    auto msg = m_sourceModel->messageForRow(m_proxyModel->mapToSource(rws.first()).row());

    if (msg.m_url.isEmpty()) {
      qApp->showGuiMessage(Notification::Event::GeneralEvent,
                           GuiMessage(tr("No URL"),
                                      tr("Article cannot be played in media player as it has no URL"),
                                      QSystemTrayIcon::MessageIcon::Warning),
                           GuiMessageDestination(true, true));
    }
    else {
      emit playLinkInMediaPlayer(msg.m_url);
    }
  }
}
#endif

void MessagesView::openSelectedMessagesInternally() {
  auto rws = selectionModel()->selectedRows();

  if (!rws.isEmpty()) {
    if (qApp->settings()->value(GROUP(Messages), SETTING(Messages::MarkReadAfterOpenedExtInt)).toBool()) {
      markSelectedMessagesRead();
    }

    auto msg = m_sourceModel->messageForRow(m_proxyModel->mapToSource(rws.first()).row());

    emit openSingleMessageInNewTab(m_sourceModel->loadedItem(), msg, m_sourceModel->feedById(msg.m_feedId));
  }
}

void MessagesView::sendSelectedMessageViaEmail() {
  if (selectionModel()->selectedRows().size() == 1) {
    const Message message =
      m_sourceModel->messageForRow(m_proxyModel->mapToSource(selectionModel()->selectedRows().at(0)).row());

    if (!qApp->web()->sendMessageViaEmail(message)) {
      MsgBox::show(this,
                   QMessageBox::Critical,
                   tr("Problem with starting external e-mail client"),
                   tr("External e-mail client could not be started."));
    }
  }
}

void MessagesView::markSelectedMessagesRead() {
  setSelectedMessagesReadStatus(RootItem::ReadStatus::Read);
}

void MessagesView::markSelectedMessagesUnread() {
  setSelectedMessagesReadStatus(RootItem::ReadStatus::Unread);
}

void MessagesView::markArticlesFromToReadUnread(int row_from, int row_to, RootItem::ReadStatus read) {
  if (row_to < 0 || row_from >= m_proxyModel->rowCount()) {
    return;
  }

  QModelIndexList article_idxs;

  for (int i = row_from; i <= row_to; i++) {
    article_idxs.append(m_proxyModel->mapToSource(m_proxyModel->index(i, MSG_MDL_TITLE_INDEX)));
  }

  m_sourceModel->setBatchMessagesRead(article_idxs, read);
}

void MessagesView::markMessagesAboveRead() {
  if (selectionModel()->selectedRows().size() != 1) {
    return;
  }

  int row_from = 0;
  int row_to = selectionModel()->selectedRows().first().row() - 1;

  markArticlesFromToReadUnread(row_from, row_to, RootItem::ReadStatus::Read);
}

void MessagesView::markMessagesBelowRead() {
  if (selectionModel()->selectedRows().size() != 1) {
    return;
  }

  int row_from = selectionModel()->selectedRows().first().row() + 1;
  int row_to = m_proxyModel->rowCount() - 1;

  markArticlesFromToReadUnread(row_from, row_to, RootItem::ReadStatus::Read);
}

void MessagesView::markMessagesAboveUnread() {
  if (selectionModel()->selectedRows().size() != 1) {
    return;
  }

  int row_from = 0;
  int row_to = selectionModel()->selectedRows().first().row() - 1;

  markArticlesFromToReadUnread(row_from, row_to, RootItem::ReadStatus::Unread);
}

void MessagesView::markMessagesBelowUnread() {
  if (selectionModel()->selectedRows().size() != 1) {
    return;
  }

  int row_from = selectionModel()->selectedRows().first().row() + 1;
  int row_to = m_proxyModel->rowCount() - 1;

  markArticlesFromToReadUnread(row_from, row_to, RootItem::ReadStatus::Unread);
}

void MessagesView::toggleSelectedMessagesReadUnread() {
  cancelDelayedArticleMarking();

  const QModelIndexList selected_indexes = selectionModel()->selectedRows();

  if (selected_indexes.isEmpty()) {
    return;
  }

  const QModelIndexList mapped_indexes = m_proxyModel->mapListToSource(selected_indexes);

  m_sourceModel->switchBatchMessagesRead(mapped_indexes);
  QModelIndex current_index = selectionModel()->currentIndex();

  if (current_index.isValid() && selected_indexes.size() == 1) {
    requestArticleDisplay(m_sourceModel->messageForRow(m_proxyModel->mapToSource(current_index).row()));
  }
  else {
    requestArticleHiding();
  }
}

void MessagesView::setSelectedMessagesReadStatus(RootItem::ReadStatus read) {
  cancelDelayedArticleMarking();

  const QModelIndexList selected_indexes = selectionModel()->selectedRows();

  if (selected_indexes.isEmpty()) {
    return;
  }

  const QModelIndexList mapped_indexes = m_proxyModel->mapListToSource(selected_indexes);

  m_sourceModel->setBatchMessagesRead(mapped_indexes, read);
  QModelIndex current_index = selectionModel()->currentIndex();

  if (current_index.isValid() && selected_indexes.size() == 1) {
    requestArticleDisplay(m_sourceModel->messageForRow(m_proxyModel->mapToSource(current_index).row()));
  }
  else {
    requestArticleHiding();
  }
}

void MessagesView::deleteSelectedMessages() {
  const QModelIndexList selected_indexes = selectionModel()->selectedRows();

  if (selected_indexes.isEmpty()) {
    return;
  }

  const QModelIndexList mapped_indexes = m_proxyModel->mapListToSource(selected_indexes);

  if (!m_sourceModel->setBatchMessagesDeleted(mapped_indexes)) {
    return;
  }

  QModelIndex current_index =
    currentIndex().isValid() ? moveCursor(QAbstractItemView::CursorAction::MoveDown, Qt::KeyboardModifier::NoModifier)
                             : currentIndex();

  if (current_index.isValid() && selected_indexes.size() == 1) {
    setCurrentIndex(current_index);
  }
  else {
    requestArticleHiding();
  }
}

void MessagesView::restoreSelectedMessages() {
  QModelIndex current_index = selectionModel()->currentIndex();

  if (!current_index.isValid()) {
    return;
  }

  const QModelIndexList selected_indexes = selectionModel()->selectedRows();
  const QModelIndexList mapped_indexes = m_proxyModel->mapListToSource(selected_indexes);

  if (!m_sourceModel->setBatchMessagesRestored(mapped_indexes)) {
    return;
  }

  current_index = m_proxyModel->index(current_index.row(), current_index.column());

  if (current_index.isValid()) {
    requestArticleDisplay(m_sourceModel->messageForRow(m_proxyModel->mapToSource(current_index).row()));
  }
  else {
    requestArticleHiding();
  }
}

void MessagesView::switchSelectedMessagesImportance() {
  const QModelIndexList selected_indexes = selectionModel()->selectedRows();

  if (selected_indexes.isEmpty()) {
    return;
  }

  const QModelIndexList mapped_indexes = m_proxyModel->mapListToSource(selected_indexes);

  m_sourceModel->switchBatchMessageImportance(mapped_indexes);
  QModelIndex current_index = selectionModel()->currentIndex();

  if (current_index.isValid() && selected_indexes.size() == 1) {
    requestArticleDisplay(m_sourceModel->messageForRow(m_proxyModel->mapToSource(current_index).row()));
  }
  else {
    requestArticleHiding();
  }
}

void MessagesView::reselectIndexes(const QModelIndexList& indexes) {
  if (indexes.size() < RESELECT_MESSAGE_THRESSHOLD) {
    QItemSelection selection;

    for (const QModelIndex& index : indexes) {
      selection.merge(QItemSelection(index, index), QItemSelectionModel::Select);
    }

    selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  }
}

void MessagesView::selectNextItem() {
  selectItemWithCursorAction(QAbstractItemView::CursorAction::MoveDown);
}

void MessagesView::selectPreviousItem() {
  selectItemWithCursorAction(QAbstractItemView::CursorAction::MoveUp);
}

void MessagesView::selectItemWithCursorAction(CursorAction act) {
  const QModelIndex index_previous = moveCursor(act, Qt::KeyboardModifier::NoModifier);

  if (index_previous.isValid()) {
    setCurrentIndex(index_previous);
    setFocus();
  }
}

bool MessagesView::selectionHoldsWholeRows(const QItemSelection& selection) const {
  const int last_column = m_proxyModel->columnCount() - 1;

  for (const QItemSelectionRange& range : selection) {
    if (range.parent().isValid() || range.left() != 0 || range.right() != last_column) {
      return false;
    }
  }

  return true;
}

int MessagesView::selectedRowCount() const {
  const QItemSelection selection = selectionModel()->selection();

  if (!selectionHoldsWholeRows(selection)) {
    return selectionModel()->selectedRows().size();
  }

  // Rows are counted from the selected ranges, a row which is in more ranges counts once.
  QList<QPair<int, int> > row_ranges;

  row_ranges.reserve(selection.size());

  for (const QItemSelectionRange& range : selection) {
    row_ranges.append({range.top(), range.bottom()});
  }

  std::sort(row_ranges.begin(), row_ranges.end());

  int count = 0;
  int counted_up_to = -1;

  for (const QPair<int, int>& rows : std::as_const(row_ranges)) {
    const int from = qMax(rows.first, counted_up_to + 1);

    if (rows.second >= from) {
      count += rows.second - from + 1;
      counted_up_to = rows.second;
    }
  }

  return count;
}

void MessagesView::visitSelectedRows(const std::function<bool(const QModelIndex&)>& visitor) const {
  const QItemSelection selection = selectionModel()->selection();

  if (!selectionHoldsWholeRows(selection)) {
    const QModelIndexList selected_rows = selectionModel()->selectedRows();

    for (const QModelIndex& row : selected_rows) {
      if (!visitor(row)) {
        return;
      }
    }

    return;
  }

  for (const QItemSelectionRange& range : selection) {
    for (int row = range.top(); row <= range.bottom(); row++) {
      if (!visitor(m_proxyModel->index(row, 0))) {
        return;
      }
    }
  }
}

QModelIndex MessagesView::selectedArticle() const {
  const auto current = currentIndex();

  if (current.isValid() && selectionModel()->isRowSelected(current.row(), current.parent())) {
    return current;
  }

  return selectionModel()->selectedRows().value(0);
}

QModelIndex MessagesView::nextUnreadArticle(int excluded_article_id) const {
  return m_proxyModel->nextUnreadIndex(selectedArticle().row(), excluded_article_id);
}

void MessagesView::restoreArticleSelection(const QList<int>& selected_ids, int current_id) {
  m_sourceModel->setAdditionalArticleId(current_id);
  m_proxyModel->invalidate();

  QItemSelection selection;

  for (int id : selected_ids) {
    const auto index = m_proxyModel->mapFromSource(m_sourceModel->indexForMessage(id));

    if (index.isValid()) {
      selection.select(index, index);
    }
  }

  const auto current = m_proxyModel->mapFromSource(m_sourceModel->indexForMessage(current_id));
  const QScopedValueRollback<bool> suppress_marking(m_processingRightMouseButton, true);
  selectionModel()->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
  selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
}

void MessagesView::searchMessages(SearchLineEdit::SearchMode mode,
                                  Qt::CaseSensitivity sensitivity,
                                  int custom_criteria,
                                  const QString& phrase) {
  qDebugNN << LOGSEC_GUI << "Running search of messages with pattern" << QUOTE_W_SPACE_DOT(phrase);

  m_processingRightMouseButton = true;

  // Each of these changes filters the whole article list again, so only real changes are made,
  // and they are made before the phrase is set.
  const int key_column = BaseToolBar::SearchFields(custom_criteria) == BaseToolBar::SearchFields::SearchTitleOnly
                           ? MSG_MDL_TITLE_INDEX
                           : -1;

  if (m_proxyModel->filterKeyColumn() != key_column) {
    m_proxyModel->setFilterKeyColumn(key_column);
  }

  if (m_proxyModel->filterCaseSensitivity() != sensitivity) {
    m_proxyModel->setFilterCaseSensitivity(sensitivity);
  }

  switch (mode) {
    case SearchLineEdit::SearchMode::Wildcard:
      m_proxyModel->setFilterWildcard(phrase);
      break;

    case SearchLineEdit::SearchMode::RegularExpression:
      m_proxyModel->setFilterRegularExpression(phrase);
      break;

    case SearchLineEdit::SearchMode::FixedString:
    default:
      m_proxyModel->setFilterFixedString(phrase);
      break;
  }

  m_processingRightMouseButton = false;

  if (selectionModel()->selectedRows().isEmpty()) {
    requestArticleHiding();
  }
  else {
    auto sel_row = selectionModel()->selectedRows().at(0);
    auto sel_mapped = m_proxyModel->mapToSource(sel_row);
    auto msg = m_sourceModel->messageForRow(sel_mapped.row());
    auto msg_idx = m_proxyModel->mapFromSource(m_sourceModel->indexForMessage(msg.m_id));

    // Scroll to selected message, it could become scrolled out due to filter change.
    scrollTo(msg_idx,
             !m_processingAnyMouseButton &&
             qApp->settings()->value(GROUP(Messages), SETTING(Messages::KeepCursorInCenter)).toBool()
               ? QAbstractItemView::ScrollHint::PositionAtCenter
               : QAbstractItemView::ScrollHint::EnsureVisible);
  }

  qApp->showGuiMessage(Notification::Event::GeneralEvent,
                       GuiMessage(tr("Filtering changed"),
                                  tr("%n article(s) left after filtering change", nullptr, m_proxyModel->rowCount())),
                       GuiMessageDestination(false, false, true));
}

void MessagesView::highlightMessages(MessagesModel::MessageHighlighter highlighter) {
  m_sourceModel->highlightMessages(highlighter);
}

void MessagesView::openSelectedMessagesWithExternalTool() {
  auto* action = qobject_cast<QAction*>(sender());

  if (action == nullptr) {
    return;
  }

  auto tool = action->data().value<ExternalTool>();
  const auto rows = selectionModel()->selectedRows();
  bool tool_runs = true;

  for (const QModelIndex& index : rows) {
    const QString link =
      m_sourceModel->data(m_proxyModel->mapToSource(index).row(), MSG_MDL_URL_INDEX, Qt::ItemDataRole::EditRole)
      .toString()
      .replace(QRegularExpression(QSL("[\\t\\n]")), QString());

    if (!link.isEmpty() && !tool.run(link)) {
      tool_runs = false;
    }
  }

  if (!tool_runs) {
    QList<GuiAction> actions;

    if (auto* form = qApp->mainForm(); form != nullptr) {
      actions.append(GuiAction(tr("Open external tools settings…"), form, [form]() {
        form->display();
        form->showSettings(/*external_tools=*/ true);
      }));
    }

    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot run external tool"),
                          tr("External tool '%1' could not be started.").arg(tool.executable()),
                          QSystemTrayIcon::MessageIcon::Critical},
                         {},
                         actions);
  }
  else if (!rows.isEmpty() &&
           qApp->settings()->value(GROUP(Messages), SETTING(Messages::MarkReadAfterOpenedExtInt)).toBool()) {
    QTimer::singleShot(0, this, &MessagesView::markSelectedMessagesRead);
  }
}

void MessagesView::adjustColumns() {
  qDebugNN << LOGSEC_GUI << "Article list header geometries changed.";

  if (header()->count() > 0 && !m_columnsAdjusted) {
    m_columnsAdjusted = true;

    // Hide columns.
    hideColumn(MSG_MDL_ID_INDEX);
    hideColumn(MSG_MDL_DELETED_INDEX);
    hideColumn(MSG_MDL_URL_INDEX);
    hideColumn(MSG_MDL_CONTENTS_INDEX);
    hideColumn(MSG_MDL_PDELETED_INDEX);
    hideColumn(MSG_MDL_SCORE_INDEX);
    hideColumn(MSG_MDL_ACCOUNT_ID_INDEX);
    hideColumn(MSG_MDL_CUSTOM_ID_INDEX);
    hideColumn(MSG_MDL_CUSTOM_DATA_INDEX);
    hideColumn(MSG_MDL_FEED_ID_INDEX);
    hideColumn(MSG_MDL_FEED_TITLE_INDEX);
    hideColumn(MSG_MDL_HAS_ENCLOSURES);
    hideColumn(MSG_MDL_LABELS);
    hideColumn(MSG_MDL_CONTENTS_KIND);
  }
}

void MessagesView::verticalScrollbarValueChanged(int value) {
  if (value == verticalScrollBar()->maximum()) {
    emit reachedEndOfList();
  }

  QTreeView::verticalScrollbarValueChanged(value);
}
