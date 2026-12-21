// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/commandpalette.h"

#include "core/feedsmodel.h"
#include "core/message.h"
#include "core/messagesmodel.h"
#include "gui/actionmetadata.h"
#include "gui/commandsearch.h"
#include "gui/dialogs/formmain.h"
#include "gui/feedmessageviewer.h"
#include "gui/feedsview.h"
#include "gui/messagesview.h"
#include "gui/reusable/searchlistpopup.h"
#include "gui/tabwidget.h"
#include "gui/toolbars/feedstoolbar.h"
#include "gui/toolbars/messagestoolbar.h"
#include "gui/windowdimming.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/mutex.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "miscellaneous/skinfactory.h"
#include "services/abstract/serviceroot.h"

#include <algorithm>
#include <optional>
#include <utility>

#include <QAction>
#include <QHash>
#include <QItemSelectionModel>
#include <QLayout>
#include <QPointer>
#include <QRegion>
#include <QSet>
#include <QTimer>

namespace {
  enum class Source {
    BuiltIn,
    Account,
    AddItem,
    Feed,
    Article
  };

  QString categoryText(ActionCategory category) {
    switch (category) {
      case ActionCategory::Feeds:
        return CommandPalette::tr("Feeds");

      case ActionCategory::Articles:
        return CommandPalette::tr("Articles");

      case ActionCategory::Accounts:
        return CommandPalette::tr("Accounts");

      case ActionCategory::View:
        return CommandPalette::tr("View");

      case ActionCategory::Tabs:
        return CommandPalette::tr("Tabs");

      case ActionCategory::Browser:
        return CommandPalette::tr("Browser");

      case ActionCategory::Tools:
        return CommandPalette::tr("Tools");

      default:
        return CommandPalette::tr("RSS Guard");
    }
  }

  void restoreFocus(const QPointer<QWidget>& widget) {
    if (widget && widget->isVisible() && widget->isEnabled()) {
      widget->setFocus(Qt::PopupFocusReason);
    }
  }
} // namespace

struct CommandPalette::Context {
  QPointer<QWidget> tab;
  bool feedsTab = false;
  QList<QPointer<RootItem> > feeds;
  QPointer<RootItem> focusedFeed;
  QPointer<RootItem> loadedItem;
  QList<Message> messages;

  bool matches(const Context& current) const {
    return tab && tab == current.tab && focusedFeed == current.focusedFeed && feeds == current.feeds &&
           loadedItem == current.loadedItem && messages == current.messages &&
           std::all_of(feeds.cbegin(),
                       feeds.cend(),
                       [](const QPointer<RootItem>& item) {
      return item && !item->deleting();
    }) &&
           (!loadedItem || !loadedItem->deleting());
  }
};

struct CommandPalette::Entry {
  QPointer<QAction> action;
  QPointer<ServiceRoot> account;
  Source source = Source::BuiltIn;
  ActionCategory fallbackCategory = ActionCategory::Unspecified;
  ActionMetadata metadata;
  QString stableKey;
  SearchListPopup::Row row;
  int contextPriority = 0;
};

struct CommandPalette::Session {
  QObject actionOwner;
  QPointer<QWidget> previousFocus;
  Context context;
  QList<ServiceRoot*> accounts;
  QVector<Entry> entries;
  CommandSearch::Index index;
  bool refreshPending = false;
  bool contextualDataChanged = false;
  std::unique_ptr<QObject> observer;
  std::optional<WindowDimming::Request> dimming;
};

CommandPalette::CommandPalette(FormMain& form, QAction& opener)
  : m_form(form), m_opener(opener), m_popup(new SearchListPopup(&form)) {
  m_popup->layout()->setContentsMargins(6, 6, 6, 6);

  connect(m_popup, &SearchListPopup::queryChanged, this, [this](const QString& query) {
    showResults(query);
  });
  connect(m_popup, &SearchListPopup::activationRequested, this, &CommandPalette::activate);
  connect(m_popup, &SearchListPopup::pinRequested, this, &CommandPalette::togglePin);
  connect(m_popup, &SearchListPopup::dismissed, this, [this](SearchListPopup::Dismissal reason) {
    auto closed = std::move(m_session);

    if (closed) {
      closed->dimming.reset();

      if (reason == SearchListPopup::Dismissal::Cancelled) {
        restoreFocus(closed->previousFocus);
      }
    }
  });
}

CommandPalette::~CommandPalette() {
  m_session.reset();
  disconnect(m_popup, nullptr, this, nullptr);
  delete m_popup;
}

CommandPalette::Context CommandPalette::captureContext() const {
  auto* tabs = m_form.tabWidget();
  auto* viewer = tabs->feedMessageViewer();
  auto* articles = viewer->messagesView();
  Context context;
  context.tab = tabs->currentWidget();
  context.feedsTab = context.tab == viewer;

  for (auto* item : viewer->feedsView()->selectedItems()) {
    context.feeds.append(item);
  }

  context.focusedFeed = viewer->feedsView()->selectedItem();
  context.loadedItem = articles->sourceModel()->loadedItem();
  context.messages = articles->selectedMessages();
  return context;
}

void CommandPalette::open() {
  if (m_session) {
    return;
  }

  m_session = std::make_unique<Session>();
  auto& session = *m_session;
  session.previousFocus = m_form.focusWidget();
  session.context = captureContext();
  collect(session);
  watch(session);
  refresh();
  showResults(QString());

  auto* tabs = m_form.tabWidget();
  auto* toolbar = tabs->feedMessageViewer()->messagesToolBar();
  QWidget* anchor = session.context.feedsTab && toolbar->isVisible() ? static_cast<QWidget*>(toolbar) : tabs->tabBar();
  constexpr int vertical_offset = 12;
  const int y = anchor->mapToGlobal(QPoint(0, 0)).y() - vertical_offset;
  const QRect bounds(QPoint(m_form.mapToGlobal(QPoint(0, 0)).x(), y), QSize(m_form.width(), anchor->height()));
  QRegion opener_area;
  auto* viewer = tabs->feedMessageViewer();

  for (auto* bar : {static_cast<QToolBar*>(toolbar), static_cast<QToolBar*>(viewer->feedsToolBar())}) {
    if (auto* button = bar->widgetForAction(&m_opener); button != nullptr && button->isVisible()) {
      opener_area += QRect(button->mapToGlobal(QPoint()), button->size());
    }
  }

  QStringList context;

  if (session.context.feedsTab && session.context.focusedFeed) {
    context.append(session.context.focusedFeed->title());
  }

  if (session.context.feedsTab && !session.context.messages.isEmpty()) {
    context.append(tr("%n selected article(s)", nullptr, int(session.context.messages.size())));
  }

  if (!session.context.feedsTab) {
    context.append(tabs->tabText(tabs->currentIndex()));
  }

  session.dimming.emplace(qApp->windowDimming(), &m_form);
  const int saved_opacity = qApp->settings()->value(GROUP(GUI), SETTING(GUI::CommandPaletteOpacity)).toInt();
  const int opacity_percent = saved_opacity > 0 ? qMin(saved_opacity, 100) : GUI::CommandPaletteOpacityDef;

  if (opacity_percent != qRound(m_popup->windowOpacity() * 100.0)) {
    m_popup->setWindowOpacity(opacity_percent / 100.0);
  }

  m_popup->openAt(bounds, tr("Search commands…"), context.join(QSL("  ·  ")), opener_area);
}

void CommandPalette::collect(Session& session) {
  QSet<QAction*> seen;
  const auto add = [&](const QList<QAction*>& actions,
                       ServiceRoot* account,
                       Source source,
                       ActionCategory category = ActionCategory::Unspecified) {
    for (auto* action : actions) {
      if (action == nullptr || action == &m_opener || action->isSeparator() || action->menu() != nullptr ||
          seen.contains(action)) {
        continue;
      }

      // An account command also exposed in a context menu keeps its original scope and availability.
      seen.insert(action);
      Entry entry;
      entry.action = action;
      entry.account = account;
      entry.source = source;
      entry.fallbackCategory = category;
      session.entries.append(entry);
    }
  };

  auto* viewer = m_form.tabWidget()->feedMessageViewer();
  add(viewer->feedsToolBar()->extraActions(), nullptr, Source::BuiltIn, ActionCategory::Feeds);
  add(viewer->messagesToolBar()->extraActions(), nullptr, Source::BuiltIn, ActionCategory::Articles);
  add(qApp->userAndExtraActions(), nullptr, Source::BuiltIn, ActionCategory::Tools);

  session.accounts = qApp->feedReader()->feedsModel()->serviceRoots();
  const auto& accounts = session.accounts;
  const auto& context = session.context;
  const ServiceRoot* selection_account =
    context.focusedFeed && !context.focusedFeed->deleting() ? context.focusedFeed->account() : nullptr;

  for (auto* account : accounts) {
    if (!account->deleting()) {
      add(account->serviceMenu(), account, Source::Account);
      add(account->addItemMenu(), account, Source::AddItem);

      // The main "Add new folder/feed" commands already act on the selected account and show their shortcuts.
      if (account != selection_account) {
        add(m_form.createAccountAddActions(*account, session.actionOwner), account, Source::AddItem);
      }
    }
  }

  if (!context.feedsTab) {
    return;
  }

  if (context.focusedFeed && !context.focusedFeed->deleting()) {
    auto* account = context.focusedFeed->account();
    QList<RootItem*> selection;

    for (const auto& item : context.feeds) {
      if (item && !item->deleting() && item->account() == account) {
        selection.append(item);
      }
    }

    if (!selection.isEmpty() && selection.size() == context.feeds.size() && accounts.contains(account) &&
        !account->deleting()) {
      add(account->feedContextActions(selection, context.focusedFeed, session.actionOwner), account, Source::Feed);
    }
  }

  if (context.loadedItem && !context.loadedItem->deleting() && !context.messages.isEmpty()) {
    auto* account = context.loadedItem->account();

    if (accounts.contains(account) && !account->deleting()) {
      add(account->messageContextActions(context.messages, session.actionOwner), account, Source::Article);
    }
  }
}

void CommandPalette::watch(Session& session) {
  session.observer = std::make_unique<QObject>();
  auto* observer = session.observer.get();
  const QPointer<CommandPalette> controller(this);
  const auto queue_refresh = [controller, &session, observer]() {
    if (!controller || controller->m_session.get() != &session || session.refreshPending) {
      return;
    }

    session.refreshPending = true;
    QTimer::singleShot(0, observer, [controller, &session]() {
      if (controller && controller->m_session.get() == &session) {
        session.refreshPending = false;

        if (!session.contextualDataChanged && session.context.matches(controller->captureContext()) &&
            session.accounts == qApp->feedReader()->feedsModel()->serviceRoots()) {
          controller->refresh();
        }
        else {
          controller->m_popup->hide();
        }
      }
    });
  };

  for (const auto& entry : std::as_const(session.entries)) {
    if (entry.action) {
      connect(entry.action.data(), &QAction::changed, observer, queue_refresh);
      connect(entry.action.data(), &QObject::destroyed, observer, queue_refresh);
    }
  }

  auto* lock = qApp->feedUpdateLock();
  connect(lock, &Mutex::locked, observer, queue_refresh);
  connect(lock, &Mutex::unlocked, observer, queue_refresh);
  auto* tabs = m_form.tabWidget();
  connect(tabs, &QTabWidget::currentChanged, observer, [controller, &session]() {
    if (controller && controller->m_session.get() == &session) {
      controller->m_popup->hide();
    }
  });
  auto* viewer = tabs->feedMessageViewer();

  for (auto* view : {static_cast<QAbstractItemView*>(viewer->feedsView()),
                     static_cast<QAbstractItemView*>(viewer->messagesView())}) {
    connect(view->selectionModel(), &QItemSelectionModel::selectionChanged, observer, queue_refresh);
    connect(view->selectionModel(), &QItemSelectionModel::currentChanged, observer, queue_refresh);
    connect(view->model(), &QAbstractItemModel::modelReset, observer, queue_refresh);
    connect(view->model(), &QAbstractItemModel::rowsRemoved, observer, queue_refresh);
    const auto source = view == viewer->feedsView() ? Source::Feed : Source::Article;
    const auto uses_snapshot =
      std::any_of(session.entries.cbegin(), session.entries.cend(), [source](const Entry& entry) {
      return entry.source == source;
    });

    if (uses_snapshot) {
      connect(view->model(),
              &QAbstractItemModel::dataChanged,
              observer,
              [&session, view, queue_refresh](const QModelIndex& first, const QModelIndex& last) {
        const auto selected = view->selectionModel()->selectedRows();

        if (std::any_of(selected.cbegin(), selected.cend(), [&first, &last](const QModelIndex& index) {
          return index.parent() == first.parent() && index.row() >= first.row() &&
                 index.row() <= last.row();
        })) {
          session.contextualDataChanged = true;
          queue_refresh();
        }
      });
      connect(view->model(), &QAbstractItemModel::modelAboutToBeReset, observer, [&session, queue_refresh]() {
        session.contextualDataChanged = true;
        queue_refresh();
      });
    }
  }

  auto* feeds = qApp->feedReader()->feedsModel();
  connect(feeds, &QAbstractItemModel::rowsRemoved, observer, queue_refresh);
  connect(feeds, &QAbstractItemModel::rowsInserted, observer, queue_refresh);
}

bool CommandPalette::isAvailable(const Entry& entry) const {
  if (!entry.action || !entry.action->isEnabled() || !entry.action->isVisible()) {
    return false;
  }

  if (entry.source != Source::BuiltIn &&
      (!entry.account || entry.account->deleting() ||
       !qApp->feedReader()->feedsModel()->serviceRoots().contains(entry.account.data()))) {
    return false;
  }

  if (entry.metadata.tone == ActionTone::Destructive &&
      (entry.metadata.scope == ActionScope::FeedSelection || entry.metadata.scope == ActionScope::ArticleSelection) &&
      m_form.tabWidget()->currentWidget() != m_form.tabWidget()->feedMessageViewer()) {
    return false;
  }

  if (entry.source == Source::Account) {
    return m_form.m_ui->m_menuAccounts->isEnabled();
  }

  if (entry.source == Source::AddItem) {
    return m_form.m_ui->m_menuAddItem->isEnabled();
  }

  return true;
}

void CommandPalette::refresh() {
  auto& session = *m_session;
  auto& context = session.context;
  QHash<QString, int> account_names;

  for (const auto* account : qApp->feedReader()->feedsModel()->serviceRoots()) {
    ++account_names[account->title()];
  }

  QVector<CommandSearch::Candidate> candidates;

  for (int id = 0; id < session.entries.size(); ++id) {
    auto& entry = session.entries[id];
    auto* action = entry.action.data();

    if (action == nullptr || !action->isVisible()) {
      continue;
    }

    entry.metadata = ActionMetadata::get(*action);
    auto category = entry.metadata.category;

    if (category == ActionCategory::Unspecified) {
      category = entry.source == Source::Article ? ActionCategory::Articles
                 : entry.source == Source::Feed || entry.source == Source::AddItem ? ActionCategory::Feeds
                 : entry.source == Source::Account ? ActionCategory::Accounts
                                                                                   : entry.fallbackCategory;
    }

    auto& row = entry.row;
    row.id = id;
    row.title = entry.metadata.titleOverride.isEmpty() ? CommandSearch::displayText(action->text())
                                                       : entry.metadata.titleOverride;

    if (row.title.isEmpty()) {
      continue;
    }

    row.enabled = isAvailable(entry);
    row.icon = action->icon();
    row.trailingText = action->shortcut().toString(QKeySequence::NativeText);
    row.checked = action->isCheckable() ? std::optional<bool>(action->isChecked()) : std::nullopt;
    row.iconAccent = QColor();

    if (entry.metadata.tone == ActionTone::Destructive) {
      row.iconAccent = qApp->skins()->colorForModel(SkinEnums::PaletteColors::FgError).value<QColor>();
    }
    else if (category == ActionCategory::Feeds || category == ActionCategory::Articles ||
             category == ActionCategory::Accounts) {
      row.iconAccent =
        m_form.palette().color(category == ActionCategory::Articles ? QPalette::LinkVisited : QPalette::Link);
    }

    QStringList detail;
    detail.append(categoryText(category));
    entry.contextPriority = 0;
    const auto scope = entry.metadata.scope;

    if (entry.account) {
      const auto name = entry.account->title();
      detail.append(account_names.value(name) > 1 ? tr("%1 (account %2)").arg(name).arg(entry.account->accountId())
                                                  : name);
      entry.contextPriority = 1;
    }

    if ((scope == ActionScope::FeedSelection || entry.source == Source::Feed) && context.focusedFeed) {
      detail.append(context.feeds.size() == 1 ? context.focusedFeed->title()
                                              : tr("%n selected item(s)", nullptr, int(context.feeds.size())));
      entry.contextPriority = context.feedsTab ? 2 : 0;
    }

    if ((scope == ActionScope::ArticleSelection || entry.source == Source::Article) && !context.messages.isEmpty()) {
      detail.append(context.messages.size() == 1 ? context.messages.first().m_title
                                                 : tr("%n selected article(s)", nullptr, int(context.messages.size())));
      entry.contextPriority = context.feedsTab ? 2 : 0;
    }

    if (scope == ActionScope::CurrentTab && context.tab) {
      auto* tabs = m_form.tabWidget();
      detail.append(tabs->tabText(tabs->currentIndex()));
    }

    detail.removeDuplicates();
    const auto search_context = detail.join(QSL(" "));

    if (!row.enabled) {
      if ((entry.source == Source::Account || entry.source == Source::AddItem) && qApp->feedUpdateLock()->isLocked()) {
        detail.append(tr("Feed update in progress"));
      }
      else if (entry.action == m_form.m_ui->m_actionStopRunningItemsUpdate) {
        detail.append(tr("No feed update running"));
      }
      else if (!context.feedsTab && entry.metadata.tone == ActionTone::Destructive &&
               (scope == ActionScope::FeedSelection || scope == ActionScope::ArticleSelection)) {
        detail.append(tr("Switch to the Feeds tab"));
      }
      else {
        detail.append(tr("Unavailable in this context"));
      }
    }

    row.detail = detail.join(QSL("  ·  "));
    entry.stableKey = entry.metadata.id.isEmpty() ? action->objectName() : entry.metadata.id;

    if (!entry.stableKey.isEmpty() && entry.account) {
      entry.stableKey = entry.account->code() + QLatin1Char('/') + QString::number(entry.account->accountId()) +
        QLatin1Char('/') + entry.stableKey;
    }

    candidates.append({id, row.title, entry.metadata.keywords, search_context, entry.contextPriority, row.enabled});
  }

  session.index.setCandidates(candidates);

  if (m_popup->isVisible()) {
    showResults(m_popup->query(), true);
  }
}

void CommandPalette::showResults(const QString& query, bool preserve_selection) {
  if (!m_session) {
    return;
  }

  const auto& session = *m_session;
  const auto matches = session.index.matching(query);
  const auto pins = qApp->settings()->value(GROUP(GUI), GUI::CommandPalettePins).toStringList();
  QVector<SearchListPopup::Row> rows;

  if (!query.trimmed().isEmpty()) {
    rows.reserve(matches.size());

    for (int id : matches) {
      rows.append(session.entries[id].row);
    }
  }
  else {
    QSet<int> added;
    const auto append = [&](const Entry& entry, const QString& section) {
      rows.append(entry.row);
      rows.last().section = section;
      added.insert(entry.row.id);
    };
    QSet<QString> shown_pins;

    for (const auto& pin : pins) {
      if (pin.isEmpty() || shown_pins.contains(pin)) {
        continue;
      }

      for (int id : matches) {
        const auto& entry = session.entries[id];

        if (entry.stableKey == pin && entry.row.enabled) {
          append(entry, tr("Pinned"));
          shown_pins.insert(pin);
          break;
        }
      }
    }

    const auto eligible = [&added, &shown_pins](const Entry& entry) {
      return entry.row.enabled && entry.metadata.tone != ActionTone::Destructive && !added.contains(entry.row.id) &&
             !shown_pins.contains(entry.stableKey);
    };

    for (const auto& recent : std::as_const(m_recent)) {
      for (int id : matches) {
        const auto& entry = session.entries[id];

        if (entry.stableKey == recent && eligible(entry)) {
          append(entry, tr("Recently used"));
          break;
        }
      }
    }

    int selection_count = 0;

    for (bool contextual_hook : {true, false}) {
      for (int id : matches) {
        const auto& entry = session.entries[id];
        const bool from_hook = entry.source == Source::Feed || entry.source == Source::Article;

        if (from_hook == contextual_hook && entry.contextPriority == 2 && selection_count < 4 && eligible(entry)) {
          append(entry, tr("Current selection"));
          ++selection_count;
        }
      }
    }

    QSet<ServiceRoot*> suggested_accounts;

    // Prefer commands that start a task when choosing a suggestion per account.
    for (bool preferred : {true, false}) {
      for (int id : matches) {
        const auto& entry = session.entries[id];
        const bool starts_task = entry.source == Source::AddItem || entry.metadata.suggested;

        if (starts_task == preferred && entry.contextPriority == 1 && suggested_accounts.size() < 3 &&
            eligible(entry) && !suggested_accounts.contains(entry.account.data())) {
          append(entry, tr("Accounts"));
          suggested_accounts.insert(entry.account.data());
        }
      }
    }

    for (auto* action : {m_form.m_ui->m_actionUpdateAllItems,
                         m_form.m_ui->m_actionFocusSearchArticles,
                         m_form.m_ui->m_actionSettings}) {
      for (int id : matches) {
        const auto& entry = session.entries[id];

        if (entry.action == action && eligible(entry)) {
          append(entry, tr("RSS Guard"));
          break;
        }
      }
    }
  }

  QHash<int, bool> pin_states;

  for (const auto& row : std::as_const(rows)) {
    const auto& key = session.entries[row.id].stableKey;

    if (!key.isEmpty()) {
      pin_states.insert(row.id, pins.contains(key));
    }
  }

  m_popup->setRows(std::move(rows), preserve_selection ? m_popup->selectedId() : std::nullopt, pin_states);
}

void CommandPalette::togglePin(int id) {
  if (!m_session || id < 0 || id >= m_session->entries.size()) {
    return;
  }

  const auto& key = m_session->entries[id].stableKey;

  if (key.isEmpty()) {
    return;
  }

  auto* settings = qApp->settings();
  auto pins = settings->value(GROUP(GUI), GUI::CommandPalettePins).toStringList();

  if (pins.removeAll(key) == 0) {
    pins.append(key);
  }

  settings->setValue(GROUP(GUI), GUI::CommandPalettePins, pins);
  settings->sync();
  showResults(m_popup->query(), true);
}

void CommandPalette::activate(int id) {
  if (!m_session || id < 0 || id >= m_session->entries.size()) {
    return;
  }

  if (m_session->contextualDataChanged || !m_session->context.matches(captureContext())) {
    m_popup->hide();
    return;
  }

  const auto& entry = m_session->entries[id];

  if (!isAvailable(entry)) {
    refresh();
    return;
  }

  // Keep the action owner alive across popup dismissal, focus changes and the trigger.
  auto active = std::move(m_session);
  QPointer<CommandPalette> guard(this);
  m_popup->closeForActivation();
  active->dimming.reset();
  restoreFocus(active->previousFocus);

  if (!guard || active->contextualDataChanged || !active->context.matches(captureContext()) || !isAvailable(entry)) {
    return;
  }

  active->observer.reset();

  if (entry.metadata.tone != ActionTone::Destructive && !entry.stableKey.isEmpty()) {
    m_recent.removeAll(entry.stableKey);
    m_recent.prepend(entry.stableKey);

    while (m_recent.size() > 5) {
      m_recent.removeLast();
    }
  }

  entry.action->trigger();
}
