// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/messagepreviewer.h"

#include "database/databasefactory.h"
#include "database/databasequeries.h"
#include "gui/guiutilities.h"
#include "gui/itemdetails.h"
#include "gui/reusable/labelsmenu.h"
#include "gui/reusable/scrollablemenu.h"
#include "gui/webbrowser.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "services/abstract/feed.h"
#include "services/abstract/gui/custommessagepreviewer.h"
#include "services/abstract/label.h"
#include "services/abstract/labelsnode.h"
#include "services/abstract/serviceroot.h"

#include <QCheckBox>
#include <QGridLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QStackedLayout>
#include <QToolBar>
#include <QToolTip>

void MessagePreviewer::createConnections() {
  installEventFilter(this);

  connect(m_actionRevealFeed =
            m_toolBar->addAction(qApp->icons()->fromTheme(QSL("application-rss+xml"), QSL("go-jump")),
                                 tr("Reveal feed")),
          &QAction::triggered,
          this,
          &MessagePreviewer::revealFeed);

  m_toolBar->addSeparator();

  connect(m_actionMarkRead =
            m_toolBar->addAction(qApp->icons()->fromTheme(QSL("mail-mark-read")), tr("Mark article read")),
          &QAction::triggered,
          this,
          &MessagePreviewer::markMessageAsRead);
  connect(m_actionMarkUnread =
            m_toolBar->addAction(qApp->icons()->fromTheme(QSL("mail-mark-unread")), tr("Mark article unread")),
          &QAction::triggered,
          this,
          &MessagePreviewer::markMessageAsUnread);
  connect(m_actionSwitchImportance =
            m_toolBar->addAction(qApp->icons()->fromTheme(QSL("mail-mark-important")), tr("Switch article importance")),
          &QAction::triggered,
          this,
          &MessagePreviewer::switchMessageImportance);

  m_actionFetchFullContents =
    m_toolBar->addAction(qApp->icons()->fromTheme(QSL("download"), QSL("browser-download")), tr("Fetch full contents"));

  auto* fetch_formats = new QMenu(this);
  fetch_formats->addAction(tr("Readable HTML"), this, [this]() {
    fetchFullMessageContents(ArticleFetchFormat::ReadableHtml);
  });
  fetch_formats->addAction(tr("Plain text"), this, [this]() {
    fetchFullMessageContents(ArticleFetchFormat::PlainText);
  });
  fetch_formats->addAction(tr("Full page HTML"), this, [this]() {
    fetchFullMessageContents(ArticleFetchFormat::FullPageHtml);
  });
  m_actionFetchFullContents->setMenu(fetch_formats);
  qobject_cast<QToolButton*>(m_toolBar->widgetForAction(m_actionFetchFullContents))
  ->setPopupMode(QToolButton::ToolButtonPopupMode::InstantPopup);

  m_toolBar->addSeparator();

  m_actionShowAllLabels =
    m_toolBar->addAction(qApp->icons()->fromTheme(QSL("tag"), QSL("tag-edit")), tr("Show all labels"));

  m_actionShowAllLabels->setMenu(m_menuLabels = new LabelsMenu(this));
  qobject_cast<QToolButton*>(m_toolBar->widgetForAction(m_actionShowAllLabels))
  ->setPopupMode(QToolButton::ToolButtonPopupMode::InstantPopup);

  connect(m_menuLabels, &LabelsMenu::setModelArticleLabelIds, this, [this](const QList<Message>& msgs) {
    // Update live-object label assignment data when changed from labels menu.
    if (msgs.size() == 1 && m_message.m_id == msgs.constFirst().m_id) {
      m_message.m_assignedLabels = msgs.constFirst().m_assignedLabels;
    }
  });
}

MessagePreviewer::MessagePreviewer(QWidget* parent)
  : TabContent(parent), m_mainLayout(new QGridLayout(this)), m_viewerLayout(new QStackedLayout()),
  m_toolBar(new QToolBar(this)), m_msgBrowser(new WebBrowser(nullptr, this)), m_separator(nullptr),
  m_itemDetails(new ItemDetails(this)), m_toolbarVisible(true) {
  m_toolBar->setOrientation(Qt::Orientation::Vertical);

  /*
   #if defined(NDEBUG)
     m_msgBrowser->setLocationBoxVisible(false);
   #endif
   */

  // This layout holds the standard browser, item details and an optional custom previewer.
  m_viewerLayout->addWidget(m_msgBrowser);
  m_viewerLayout->addWidget(m_itemDetails);
  connect(m_viewerLayout, &QStackedLayout::currentChanged, this, &MessagePreviewer::webBrowserChanged);

  m_mainLayout->setContentsMargins(3, 3, 3, 3);
  m_mainLayout->addLayout(m_viewerLayout, 0, 1, 1, 1);
  m_mainLayout->addWidget(m_toolBar, 0, 0, -1, 1);

  setFocusProxy(m_msgBrowser);
  createConnections();

  m_actionSwitchImportance->setCheckable(true);
}

MessagePreviewer::~MessagePreviewer() {
  // Make sure that previewer does not delete any custom article
  // viewers as those are responsibility to free by their accounts.
  auto* wdg = m_viewerLayout->widget(INDEX_CUSTOM);

  if (wdg != nullptr) {
    wdg->setParent(nullptr);
    m_viewerLayout->removeWidget(wdg);
  }
}

void MessagePreviewer::reloadFontSettings() {
  m_msgBrowser->reloadFontSettings();
}

void MessagePreviewer::warmUpBrowser() {
  m_msgBrowser->setHtml(QSL("<!DOCTYPE html><html><body></body></html>"));
}

void MessagePreviewer::cleanupCache() {
  m_msgBrowser->cleanupCache();
}

void MessagePreviewer::setToolbarsVisible(bool visible) {
  m_toolbarVisible = visible;

  m_toolBar->setVisible(visible);
  m_msgBrowser->setToolBarVisible(visible);

  qApp->settings()->setValue(GROUP(GUI), GUI::MessageViewerToolbarsVisible, visible);
}

WebBrowser* MessagePreviewer::webBrowser() const {
  if (m_viewerLayout->currentIndex() == INDEX_DEFAULT) {
    return m_msgBrowser;
  }

  auto* custom_previewer = qobject_cast<CustomMessagePreviewer*>(m_viewerLayout->currentWidget());
  return custom_previewer != nullptr ? custom_previewer->webBrowser() : nullptr;
}

void MessagePreviewer::showEvent(QShowEvent* event) {
  TabContent::showEvent(event);
  emit webBrowserChanged();
}

void MessagePreviewer::hideEvent(QHideEvent* event) {
  TabContent::hideEvent(event);
  emit webBrowserChanged();
}

void MessagePreviewer::clear() {
  updateLabels(true);
  ensureDefaultBrowserVisible();
  m_msgBrowser->clear(false);
  hide();
  m_root.clear();
  m_feed.clear();
  m_message = Message();
}

void MessagePreviewer::showItemDetails(RootItem* item) {
  m_toolBar->setVisible(false);
  m_message = Message();
  m_root = item;
  m_feed.clear();

  ensureItemDetailsVisible();
  m_itemDetails->loadItemDetails(item);
  show();
}

void MessagePreviewer::loadMessage(const Message& message, RootItem* root, Feed* feed) {
  // The owner controls visibility, so loading a background tab must not show it.
  m_toolBar->setVisible(m_toolbarVisible);

  const bool article_changed = message.m_id != m_message.m_id;
  const bool same_message = !article_changed && message.m_contents == m_message.m_contents &&
    message.m_contentsKind == m_message.m_contentsKind && m_root == root;

  m_message = message;
  m_feed = feed;
  m_root = root;

  if (!m_root.isNull()) {
    updateButtons();
    updateLabels(false);

    if (!same_message) {
      Feed* article_feed = feed;

      if (article_feed == nullptr) {
        RootItem* feed_item = root->account()->getItemFromSubTree([message](const RootItem* item) {
          return item->kind() == RootItem::Kind::Feed && item->id() == message.m_feedId;
        });

        article_feed = feed_item == nullptr ? nullptr : feed_item->toFeed();
      }

      if (article_feed != nullptr && article_feed->openArticlesDirectly() && !message.m_url.isEmpty()) {
        ensureDefaultBrowserVisible();

        m_msgBrowser->setMediaEnclosures(message.m_enclosures);
        m_msgBrowser->setVerticalScrollBarPosition(0.0);
        m_msgBrowser->loadArticleUrl(message.m_url);
        return;
      }

      std::optional<Message> modified;
      auto* account = article_feed == nullptr ? nullptr : article_feed->account();

      if (article_changed && message.m_id > 0 && account != nullptr) {
        try {
          modified = account->modifyArticleOnOpen(*article_feed, message);

          if (modified && (modified->m_id != message.m_id || modified->m_feedId != message.m_feedId ||
                           modified->m_accountId != message.m_accountId ||
                           modified->m_customId != message.m_customId)) {
            modified.reset();
          }
        }
        catch (const ApplicationException& ex) {
          qWarningNN << LOGSEC_GUI << "Cannot modify opened article:" << QUOTE_W_SPACE_DOT(ex.message());
        }
      }

      if (modified) {
        m_message = *modified;
        updateButtons();
        updateLabels(false);
      }

      const Message& display_message = modified ? *modified : message;
      CustomMessagePreviewer* custom_previewer = root->account()->customMessagePreviewer();

      if (custom_previewer != nullptr) {
        connect(custom_previewer,
                &CustomMessagePreviewer::articleTweaked,
                this,
                &MessagePreviewer::articleTweaked,
                Qt::ConnectionType::UniqueConnection);

        auto* current_custom_previewer = m_viewerLayout->widget(INDEX_CUSTOM);

        if (current_custom_previewer != nullptr) {
          if (current_custom_previewer != custom_previewer) {
            m_viewerLayout->removeWidget(current_custom_previewer);
            m_viewerLayout->addWidget(custom_previewer);
          }
        }
        else {
          m_viewerLayout->addWidget(custom_previewer);
        }

        m_viewerLayout->setCurrentIndex(INDEX_CUSTOM);
        custom_previewer->loadMessage(display_message, root, feed);
      }
      else {
        ensureDefaultBrowserVisible();
        m_msgBrowser->loadMessage({display_message}, root, feed);
      }

      if (modified) {
        emit articleTweaked(*modified);
      }
    }
  }
}

void MessagePreviewer::markMessageAsRead() {
  markMessageAsReadUnread(RootItem::ReadStatus::Read);
}

void MessagePreviewer::markMessageAsUnread() {
  markMessageAsReadUnread(RootItem::ReadStatus::Unread);
}

void MessagePreviewer::markMessageAsReadUnread(RootItem::ReadStatus read) {
  if (!m_root.isNull()) {
    m_message.m_isRead = read == RootItem::ReadStatus::Read;

    m_root->account()->onBeforeSetMessagesRead(m_root.data(), {m_message.m_customId}, read);

    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::markMessagesReadUnread(db, {QString::number(m_message.m_id)}, read);
    });

    m_root->account()->onAfterSetMessagesRead(m_root.data(), {m_message}, read);
    emit markMessageRead(m_message.m_id, read);

    updateButtons();
  }
}

void MessagePreviewer::switchMessageImportance(bool checked) {
  if (!m_root.isNull()) {
    auto ch = RootItem::ImportanceChange(m_message,
                                         m_message.m_isImportant ? RootItem::Importance::NotImportant
                                                                 : RootItem::Importance::Important);

    m_message.m_isImportant = checked;

    m_root->account()->onBeforeSwitchMessageImportance(m_root.data(), {ch});

    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::switchMessagesImportance(db, {QString::number(m_message.m_id)});
    });

    m_root->account()->onAfterSwitchMessageImportance(m_root.data(), {ch});
    emit markMessageImportant(m_message.m_id,
                              checked ? RootItem::Importance::Important : RootItem::Importance::NotImportant);
  }
}

void MessagePreviewer::fetchFullMessageContents(ArticleFetchFormat format) {
  if (m_message.m_url.trimmed().isEmpty()) {
    return;
  }

  Message msg_new(m_message);

  try {
    msg_new.setFetchedContents(FeedReader::getFullArticle(m_feed, msg_new.m_url, format), format);
    loadMessage(msg_new, m_root, m_feed);
    emit articleTweaked(msg_new);
  }
  catch (const ApplicationException& ex) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Fetching failed"),
                                    tr("Article cannot be fetched: %1.").arg(ex.message()),
                                    QSystemTrayIcon::MessageIcon::Critical),
                         GuiMessageDestination(true, true),
                         {GuiUtilities::openArticleInBrowserAction(msg_new.m_url)});
  }
}

void MessagePreviewer::updateButtons() {
  m_actionSwitchImportance->setChecked(m_message.m_isImportant);
  m_actionMarkRead->setEnabled(!m_message.m_isRead);
  m_actionMarkUnread->setEnabled(m_message.m_isRead);
}

void MessagePreviewer::updateLabels(bool only_clear) {
  for (auto& lbl : m_btnLabels) {
    m_toolBar->removeAction(lbl);
  }

  m_btnLabels.clear();

  if (m_separator != nullptr) {
    m_toolBar->removeAction(m_separator);
    m_separator->deleteLater();
    m_separator = nullptr;
  }

  QList<Message> messages;
  QList<Label*> labels;

  if (!only_clear && !m_root.isNull()) {
    messages.append(m_message);
    labels = m_root.data()->account()->labelsNode()->labels();
  }

  // Reset the popup target and contents even when there are no labels.
  m_menuLabels->setMessages(messages);
  m_menuLabels->setLabels(labels);

  if (labels.isEmpty()) {
    return;
  }

  m_separator = m_toolBar->addSeparator();

  for (auto* act : m_menuLabels->labelActions()) {
    m_toolBar->addAction(act);
    m_btnLabels.append(act);
  }
}

void MessagePreviewer::ensureItemDetailsVisible() {
  if (m_viewerLayout->count() > INDEX_CUSTOM) {
    m_viewerLayout->removeWidget(m_viewerLayout->widget(INDEX_CUSTOM));
  }

  m_viewerLayout->setCurrentIndex(INDEX_ITEMS);
}

void MessagePreviewer::ensureDefaultBrowserVisible() {
  if (m_viewerLayout->count() > INDEX_CUSTOM) {
    m_viewerLayout->removeWidget(m_viewerLayout->widget(INDEX_CUSTOM));
  }

  m_viewerLayout->setCurrentIndex(INDEX_DEFAULT);
}

LabelsMenu* MessagePreviewer::menuLabels() const {
  return m_menuLabels;
}
