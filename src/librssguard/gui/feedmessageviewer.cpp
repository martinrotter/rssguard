// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/feedmessageviewer.h"

#include "core/feedsproxymodel.h"
#include "core/messagesproxymodel.h"
#include "gui/dialogs/formmain.h"
#include "gui/feedsview.h"
#include "gui/guiutilities.h"
#include "gui/messagepreviewer.h"
#include "gui/messagesview.h"
#include "gui/reusable/labelsmenu.h"
#include "gui/toolbars/feedstoolbar.h"
#include "gui/toolbars/messagestoolbar.h"
#include "gui/webbrowser.h"
#include "miscellaneous/application.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "miscellaneous/templates.h"
#include "network-web/webfactory.h"
#include "services/abstract/feed.h"

#include <QAction>
#include <QDebug>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QProgressBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <QSystemTrayIcon>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>

namespace {

  void openFeedHomepage(const Feed* feed) {
    if (feed == nullptr) {
      return;
    }

    QUrl feed_url = QUrl::fromUserInput(qApp->web()->processFeedUriScheme(feed->source()));
    const QString feed_homepage_host = qApp->web()->urlToTld(feed_url);

    if (feed_homepage_host.isEmpty()) {
      qApp->showGuiMessage(Notification::Event::GeneralEvent,
                           GuiMessage(FeedMessageViewer::tr("Cannot open feed homepage"),
                                      FeedMessageViewer::tr("The feed does not have a valid homepage URL."),
                                      QSystemTrayIcon::MessageIcon::Warning),
                           GuiMessageDestination(true, true));
      return;
    }

    QUrl feed_homepage;

    feed_homepage.setScheme(feed_url.scheme().isEmpty() ? QSL("https") : feed_url.scheme());
    feed_homepage.setHost(feed_homepage_host);

    qApp->web()->openUrlInExternalBrowser(feed_homepage);
  }

} // namespace

FeedMessageViewer::FeedMessageViewer(QWidget* parent)
  : TabContent(parent), m_toolBarsEnabled(true), m_listHeadersEnabled(true),
    m_toolBarFeeds(new FeedsToolBar(tr("Toolbar for feeds"), this)),
    m_toolBarMessages(new MessagesToolBar(tr("Toolbar for articles"), this)), m_messagesView(new MessagesView(this)),
    m_feedsView(new FeedsView(this)), m_messagesBrowser(new MessagePreviewer(this)),
    m_splitterStateSaver(this, QSL("saveSplitterStates"), 5, 1) {
  initialize();
  initializeViews();
  createConnections();
}

FeedMessageViewer::~FeedMessageViewer() {
  // m_splitterStateSaver.saveIfNeccessary();

  qDebugNN << LOGSEC_GUI << "Destroying FeedMessageViewer instance.";
}

WebBrowser* FeedMessageViewer::webBrowser() const {
  return m_messagesBrowser->webBrowser();
}

void FeedMessageViewer::warmUpBrowser() {
  m_messagesBrowser->warmUpBrowser();
}

FeedsView* FeedMessageViewer::feedsView() const {
  return m_feedsView;
}

MessagesView* FeedMessageViewer::messagesView() const {
  return m_messagesView;
}

MessagesToolBar* FeedMessageViewer::messagesToolBar() const {
  return m_toolBarMessages;
}

FeedsToolBar* FeedMessageViewer::feedsToolBar() const {
  return m_toolBarFeeds;
}

void FeedMessageViewer::saveSize() {
  Settings* settings = qApp->settings();

  m_splitterStateSaver.saveIfNeccessary();
  // saveSplitterStates();

  settings->setValue(GROUP(GUI), GUI::FeedViewState, QString(m_feedsView->saveHeaderState().toBase64()));
  m_messagesView->saveActiveColumnProfile();

  // Store "visibility" of toolbars and list headers.
  settings->setValue(GROUP(GUI), GUI::ToolbarsVisible, m_toolBarsEnabled);
  settings->setValue(GROUP(GUI), GUI::ListHeadersVisible, m_listHeadersEnabled);
}

void FeedMessageViewer::loadSize() {
  const Settings* settings = qApp->settings();

  // Restore offsets of splitters.
  const auto feed_sizes = toList<int>(settings->value(GROUP(GUI), SETTING(GUI::SplitterFeeds)));
  if (feed_sizes.value(0) > 0) {
    m_feedSplitter->setSizes(feed_sizes);
  }

  if (settings->value(GROUP(GUI), SETTING(GUI::SplitterMessagesIsVertical)).toBool()) {
    m_messageSplitter->setSizes(toList<int>(settings->value(GROUP(GUI), SETTING(GUI::SplitterMessagesVertical))));
  }
  else {
    switchMessageSplitterOrientation();
  }

  QString settings_feed_header = settings->value(GROUP(GUI), SETTING(GUI::FeedViewState)).toString();

  if (!settings_feed_header.isEmpty()) {
    m_feedsView->restoreHeaderState(QByteArray::fromBase64(settings_feed_header.toLocal8Bit()));
  }

  m_messagesView->restoreInitialColumnProfile();
}

void FeedMessageViewer::loadMessageViewerFonts() {
  m_messagesBrowser->reloadFontSettings();
  m_messagesView->reloadFontSettings();
  m_feedsView->reloadFontSettings();
}

bool FeedMessageViewer::areToolBarsEnabled() const {
  return m_toolBarsEnabled;
}

bool FeedMessageViewer::areListHeadersEnabled() const {
  return m_listHeadersEnabled;
}

void FeedMessageViewer::normalizeToolbarHeights() {
  auto max_height = std::max(m_toolBarFeeds->height(), m_toolBarMessages->height());

  m_toolBarFeeds->setMinimumHeight(max_height);
  m_toolBarMessages->setMinimumHeight(max_height);
}

void FeedMessageViewer::onFeedSplitterResized() {
  scheduleSplitterStatesSave();
}

void FeedMessageViewer::onMessageSplitterResized() {
  scheduleSplitterStatesSave();
}

void FeedMessageViewer::saveSplitterStates() {
  saveFeedSplitterState();
  saveMessageSplitterState();
}

void FeedMessageViewer::scheduleSplitterStatesSave() {
  m_splitterStateSaver.changeOccurred();
}

void FeedMessageViewer::saveFeedSplitterState() {
  if (m_feedsWidget->isHidden()) {
    return;
  }

  const auto sizes = m_feedSplitter->sizes();
  if (sizes.value(0) > 0) {
    qApp->settings()->setValue(GROUP(GUI), GUI::SplitterFeeds, toVariant(sizes));
  }
}

void FeedMessageViewer::saveMessageSplitterState() {
  QList<int> sizes = m_messageSplitter->sizes();

  if (sizes.size() == 2 && (sizes[0] == 0 || sizes[1] == 0)) {
    qWarningNN << LOGSEC_GUI << "Some of splitter position is 0.";
    return;
  }

  QVariant siz = toVariant(sizes);

  if (m_messageSplitter->orientation() == Qt::Orientation::Vertical) {
    qApp->settings()->setValue(GROUP(GUI), GUI::SplitterMessagesVertical, siz);
  }
  else {
    qApp->settings()->setValue(GROUP(GUI), GUI::SplitterMessagesHorizontal, siz);
  }
}

void FeedMessageViewer::switchMessageSplitterOrientation() {
  if (m_messageSplitter->orientation() == Qt::Orientation::Vertical) {
    m_messageSplitter->setOrientation(Qt::Orientation::Horizontal);
    m_messageSplitter->setSizes(toList<int>(qApp->settings()->value(GROUP(GUI),
                                                                    SETTING(GUI::SplitterMessagesHorizontal))));
  }
  else {
    m_messageSplitter->setOrientation(Qt::Orientation::Vertical);
    m_messageSplitter->setSizes(toList<int>(qApp->settings()->value(GROUP(GUI),
                                                                    SETTING(GUI::SplitterMessagesVertical))));
  }

  qApp->settings()->setValue(GROUP(GUI),
                             GUI::SplitterMessagesIsVertical,
                             m_messageSplitter->orientation() == Qt::Orientation::Vertical);
}

void FeedMessageViewer::setToolBarsEnabled(bool enable) {
  m_toolBarsEnabled = enable;
  m_toolBarFeeds->setVisible(enable);
  m_toolBarMessages->setVisible(enable);
}

void FeedMessageViewer::setListHeadersEnabled(bool enable) {
  m_listHeadersEnabled = enable;
  m_feedsView->header()->setVisible(enable);
  m_messagesView->header()->setVisible(enable);
}

void FeedMessageViewer::switchFeedComponentVisibility() {
  const auto* action = qobject_cast<QAction*>(sender());
  const bool was_visible = m_feedsWidget->isVisible();
  const bool visible = action != nullptr ? action->isChecked() : !was_visible;

  if (was_visible && !visible) {
    saveFeedSplitterState();
  }
  m_feedsWidget->setVisible(visible);
}

void FeedMessageViewer::changeMessageFilter(MessagesProxyModel::MessageListFilter filter,
                                            FilteringProxyModel::FilterMatchMode mode) {
  m_messagesView->changeFilter(filter, mode);
}

void FeedMessageViewer::changeFeedFilter(FeedsProxyModel::FeedListFilter filter,
                                         FilteringProxyModel::FilterMatchMode mode) {
  m_feedsView->changeFilter(filter, mode);
}

void FeedMessageViewer::toggleShowFeedTreeBranches() {
  const QAction* origin = qobject_cast<QAction*>(sender());

  m_feedsView->setRootIsDecorated(origin->isChecked());
  qApp->settings()->setValue(GROUP(Feeds), Feeds::ShowTreeBranches, origin->isChecked());
}

void FeedMessageViewer::toggleItemsAutoExpandingOnSelection() {
  const QAction* origin = qobject_cast<QAction*>(sender());

  qApp->settings()->setValue(GROUP(Feeds), Feeds::AutoExpandOnSelection, origin->isChecked());
}

void FeedMessageViewer::alternateRowColorsInLists() {
  const QAction* origin = qobject_cast<QAction*>(sender());

  m_feedsView->setAlternatingRowColors(origin->isChecked());
  m_messagesView->setAlternatingRowColors(origin->isChecked());

  qApp->settings()->setValue(GROUP(GUI), GUI::AlternateRowColorsInLists, origin->isChecked());
}

void FeedMessageViewer::respondToMainWindowResizes() {
  connect(qApp->mainForm(), &FormMain::windowResized, this, &FeedMessageViewer::onMessageSplitterResized);
}

void FeedMessageViewer::openHomepageOfSelectedArticleFeed() {
  const QModelIndexList selected_articles = m_messagesView->selectionModel()->selectedRows();

  if (!selected_articles.isEmpty()) {
    QModelIndex target_index = m_messagesView->currentIndex();

    if (!target_index.isValid()) {
      target_index = selected_articles.first();
    }

    const QModelIndex source_index = m_messagesView->model()->mapToSource(target_index);
    const Message message = m_messagesView->sourceModel()->messageForRow(source_index.row());

    openFeedHomepage(m_messagesView->sourceModel()->feedById(message.m_feedId));
    return;
  }

  RootItem* selected_item = m_feedsView->selectedItem();

  if (selected_item != nullptr && selected_item->kind() == RootItem::Kind::Feed) {
    openFeedHomepage(selected_item->toFeed());
  }
}

void FeedMessageViewer::displayMessage(const Message& message, RootItem* selected_item, Feed* feed) {
  if (qApp->settings()->value(GROUP(Messages), SETTING(Messages::EnableMessagePreview)).toBool()) {
    if (selected_item != nullptr) {
      m_messagesBrowser->show();
    }

    m_messagesBrowser->loadMessage(message, selected_item, feed);
  }
  else if (m_articleViewerAlwaysVisible) {
    m_messagesBrowser->showItemDetails(selected_item);
  }
  else {
    m_messagesBrowser->clear();
  }
}

void FeedMessageViewer::loadMessageToFeedAndArticleList(Feed* feed, const Message& message) {
  auto idx_src = m_feedsView->sourceModel()->indexForItem(feed);
  auto idx_map = m_feedsView->model()->mapFromSource(idx_src);
  auto is_visible = !m_feedsView->isIndexHidden(idx_map);

  if (!idx_map.isValid() || !is_visible) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Filtered feed list"),
                                    tr("Cannot select article in article list as your feed is filtered out from feed "
                                       "list."),
                                    QSystemTrayIcon::MessageIcon::Warning),
                         GuiMessageDestination(true, true),
                         {GuiUtilities::openArticleInBrowserAction(message.m_url)});
    return;
  }

  m_feedsView->setExpanded(idx_map, true);
  m_feedsView->setCurrentIndex(idx_map);

  QCoreApplication::processEvents();

  auto idx_map_msg =
    m_messagesView->model()->mapFromSource(m_messagesView->sourceModel()->indexForMessage(message.m_id));
  auto msg_is_visible = !m_messagesView->isRowHidden(idx_map_msg.row(), QModelIndex());

  if (!idx_map_msg.isValid() || !msg_is_visible) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Filtered article list"),
                                    tr("Cannot select article as it seems your article list is filtered or the article "
                                       "was deleted."),
                                    QSystemTrayIcon::MessageIcon::Warning),
                         GuiMessageDestination(true, true),
                         {GuiUtilities::openArticleInBrowserAction(message.m_url)});
    return;
  }

  m_messagesView->setCurrentIndex(idx_map_msg);
  m_messagesView->scrollTo(idx_map_msg,
                           qApp->settings()->value(GROUP(Messages), SETTING(Messages::KeepCursorInCenter)).toBool()
                             ? QAbstractItemView::ScrollHint::PositionAtCenter
                             : QAbstractItemView::ScrollHint::EnsureVisible);
}

void FeedMessageViewer::onMessageRemoved(RootItem* root) {
  if (m_articleViewerAlwaysVisible) {
    m_messagesBrowser->showItemDetails(root);
  }
  else {
    m_messagesBrowser->clear();
  }
}

void FeedMessageViewer::createConnections() {
  m_toolBarFeeds->searchBox()->setListFilteredTooltip(tr("Some feeds are hidden by current search or filtering."));
  m_toolBarMessages->searchBox()
    ->setListFilteredTooltip(tr("Some articles are hidden by current search or filtering."));

  connect(m_feedsView->model(),
          &FeedsProxyModel::filteredOutItemsChanged,
          m_toolBarFeeds->searchBox(),
          &SearchLineEdit::setListFiltered);
  connect(m_messagesView->model(),
          &MessagesProxyModel::filteredOutItemsChanged,
          m_toolBarMessages->searchBox(),
          &SearchLineEdit::setListFiltered);

  m_toolBarFeeds->searchBox()->setListFiltered(m_feedsView->model()->hasFilteredOutItems());
  m_toolBarMessages->searchBox()->setListFiltered(m_messagesView->model()->hasFilteredOutItems());

  // Filtering & searching.
  connect(m_toolBarMessages, &MessagesToolBar::searchCriteriaChanged, m_messagesView, &MessagesView::searchMessages);
  connect(m_toolBarFeeds, &FeedsToolBar::searchCriteriaChanged, m_feedsView, &FeedsView::searchItems);
  connect(m_toolBarMessages,
          &MessagesToolBar::messageHighlighterChanged,
          m_messagesView,
          &MessagesView::highlightMessages);

  connect(m_toolBarMessages, &MessagesToolBar::messageFilterChanged, this, &FeedMessageViewer::changeMessageFilter);
  connect(m_toolBarFeeds, &FeedsToolBar::feedFilterChanged, this, &FeedMessageViewer::changeFeedFilter);

  connect(m_feedSplitter, &QSplitter::splitterMoved, this, &FeedMessageViewer::onFeedSplitterResized);
  connect(m_messageSplitter, &QSplitter::splitterMoved, this, &FeedMessageViewer::onMessageSplitterResized);

  connect(m_messagesBrowser,
          &MessagePreviewer::markMessageRead,
          m_messagesView->sourceModel(),
          &MessagesModel::setMessageReadById);
  connect(m_messagesBrowser,
          &MessagePreviewer::articleTweaked,
          m_messagesView->sourceModel(),
          &MessagesModel::updateSourceArticle);
  connect(m_messagesBrowser, &MessagePreviewer::revealFeed, m_messagesView, [this]() {
    m_messagesView->goToMotherFeed(false);
  });
  connect(m_messagesBrowser,
          &MessagePreviewer::markMessageImportant,
          m_messagesView->sourceModel(),
          &MessagesModel::setMessageImportantById);
  connect(m_messagesBrowser->menuLabels(),
          &LabelsMenu::setModelArticleLabelIds,
          m_messagesView->sourceModel(),
          &MessagesModel::setMessageLabelsById);

  connect(m_messagesView, &MessagesView::currentMessageRemoved, this, &FeedMessageViewer::onMessageRemoved);
  connect(m_messagesView, &MessagesView::currentMessageChanged, this, &FeedMessageViewer::displayMessage);

  // If user selects feeds, load their messages.
  connect(m_feedsView, &FeedsView::itemSelected, m_messagesView, &MessagesView::loadItem);

  connect(m_messagesView, &MessagesView::selectInFeedsView, m_feedsView, &FeedsView::revealItem);

  // State of many messages is changed, then we need
  // to reload selections.
  connect(m_feedsView->sourceModel(),
          &FeedsModel::dataChangeNotificationTriggered,
          m_messagesView,
          &MessagesView::reactOnExternalDataChange);
}

void FeedMessageViewer::selectNextUnreadArticle() {
  const auto select_article = [this](const QModelIndex& article) {
    m_messagesView->selectionModel()->setCurrentIndex(article,
                                                      QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    m_messagesView->setFocus();
  };

  const auto next = m_messagesView->nextUnreadArticle();
  if (next.isValid()) {
    select_article(next);
    return;
  }

  auto* articles = m_messagesView->sourceModel();
  auto* original_item = articles->loadedItem();
  const int original_row_count = articles->rowCount();
  const auto selected_article = m_messagesView->selectedArticle();
  const int original_article_id =
    selected_article.sibling(selected_article.row(), MSG_MDL_ID_INDEX).data(Qt::EditRole).toInt();
  QList<int> selected_ids;
  for (const auto& index : m_messagesView->selectionModel()->selectedRows(MSG_MDL_ID_INDEX)) {
    selected_ids.append(index.data(Qt::EditRole).toInt());
  }

  auto* feeds = m_feedsView->sourceModel();
  auto* feed_proxy = m_feedsView->model();
  const auto start = feed_proxy->mapFromSource(feeds->indexForItem(m_feedsView->selectedItem()));
  const auto candidates = m_feedsView->unreadItemsAfter(start);
  for (const auto& candidate : candidates) {
    if (!candidate.isValid()) {
      continue;
    }

    auto* item = feeds->itemForIndex(feed_proxy->mapToSource(candidate));
    if (item == original_item) {
      continue;
    }

    m_messagesView->loadItem(item);
    const auto article = m_messagesView->nextUnreadArticle(original_article_id);
    if (article.isValid()) {
      m_feedsView->scrollTo(candidate);
      {
        // The articles for this item are already loaded.
        const QSignalBlocker blocker(m_feedsView);
        m_feedsView->selectionModel()->setCurrentIndex(candidate,
                                                       QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
      }
      select_article(article);
      return;
    }
  }

  if (articles->loadedItem() != original_item) {
    m_messagesView->loadItem(original_item);
    if (articles->lazyLoading() && articles->rowCount() < original_row_count) {
      articles->fetchMoreArticles(original_row_count - articles->rowCount());
    }
    m_messagesView->restoreArticleSelection(selected_ids, original_article_id);
  }
}

void FeedMessageViewer::updateArticleViewerSettings() {
  m_articleViewerAlwaysVisible =
    qApp->settings()->value(GROUP(Messages), SETTING(Messages::AlwaysDisplayItemPreview)).toBool();

  if (m_messagesView->selectionModel()->selectedRows().isEmpty()) {
    onMessageRemoved(m_messagesView->sourceModel()->loadedItem());
  }
}

MessagePreviewer* FeedMessageViewer::messagesBrowser() const {
  return m_messagesBrowser;
}

void FeedMessageViewer::initialize() {
  // Initialize/populate toolbars.
  m_toolBarFeeds->setFloatable(false);
  m_toolBarFeeds->setMovable(false);
  m_toolBarFeeds->setAllowedAreas(Qt::ToolBarArea::TopToolBarArea);
  m_toolBarMessages->setFloatable(false);
  m_toolBarMessages->setMovable(false);
  m_toolBarMessages->setAllowedAreas(Qt::ToolBarArea::TopToolBarArea);

  updateArticleViewerSettings();

  // Now refresh visual setup.
  refreshVisualProperties();
}

void FeedMessageViewer::initializeViews() {
  m_feedsWidget = new QWidget(this);
  m_messagesWidget = new QWidget(this);
  m_feedSplitter = new QSplitter(Qt::Orientation::Horizontal, this);
  m_messageSplitter = new QSplitter(Qt::Orientation::Vertical, this);

  // Instantiate needed components.
  auto* central_layout = new QVBoxLayout(this);
  auto* feed_layout = new QVBoxLayout(m_feedsWidget);
  auto* message_layout = new QVBoxLayout(m_messagesWidget);

  // Set layout properties.
  central_layout->setContentsMargins({});
  feed_layout->setContentsMargins({});
  message_layout->setContentsMargins({});

  central_layout->setSpacing(0);
  feed_layout->setSpacing(0);
  message_layout->setSpacing(0);

  // Set views.
  m_feedsView->setFrameStyle(QFrame::Shape::NoFrame);
  m_messagesView->setFrameStyle(QFrame::Shape::NoFrame);

  // Setup message splitter.
  m_messageSplitter->setObjectName(QSL("m_messageSplitter"));
  m_messageSplitter->setHandleWidth(1);
  m_messageSplitter->setOpaqueResize(true);
  m_messageSplitter->setChildrenCollapsible(false);
  m_messageSplitter->addWidget(m_messagesView);
  m_messageSplitter->addWidget(m_messagesBrowser);

  // Assemble message-related components to single widget.
  message_layout->addWidget(m_toolBarMessages);
  message_layout->addWidget(m_messageSplitter);

  // Assemble feed-related components to another widget.
  feed_layout->addWidget(m_toolBarFeeds);
  feed_layout->addWidget(m_feedsView);

  // Assemble everything together.
  m_feedSplitter->setHandleWidth(1);
  m_feedSplitter->setOpaqueResize(true);
  m_feedSplitter->setChildrenCollapsible(false);
  m_feedSplitter->addWidget(m_feedsWidget);
  m_feedSplitter->addWidget(m_messagesWidget);

  // Add toolbar and main feeds/messages widget to main layout.
  central_layout->addWidget(m_feedSplitter);
  setTabOrder(m_feedsView, m_messagesView);
  setTabOrder(m_messagesView, m_toolBarFeeds);
  setTabOrder(m_toolBarFeeds, m_toolBarMessages);
  setTabOrder(m_toolBarMessages, m_messagesBrowser);

  // Set initial ratio of sizes.
  m_feedSplitter->setStretchFactor(0, 1);
  m_feedSplitter->setStretchFactor(1, 3);
}

void FeedMessageViewer::refreshVisualProperties() {
  const Qt::ToolButtonStyle button_style =
    static_cast<Qt::ToolButtonStyle>(qApp->settings()->value(GROUP(GUI), SETTING(GUI::ToolbarStyle)).toInt());

  m_toolBarFeeds->setToolButtonStyle(button_style);
  m_toolBarMessages->setToolButtonStyle(button_style);

  const int icon_size = qApp->settings()->value(GROUP(GUI), SETTING(GUI::ToolbarIconSize)).toInt();

  if (icon_size > 0) {
    m_toolBarFeeds->setIconSize({icon_size, icon_size});
  }
  else {
    m_toolBarFeeds->setIconSize({qApp->style()->pixelMetric(QStyle::PM_ToolBarIconSize),
                                 qApp->style()->pixelMetric(QStyle::PM_ToolBarIconSize)});
  }

  m_toolBarMessages->setIconSize(m_toolBarFeeds->iconSize());
}
