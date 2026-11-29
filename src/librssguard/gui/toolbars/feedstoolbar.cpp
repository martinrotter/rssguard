// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/toolbars/feedstoolbar.h"

#include "core/feedsproxymodel.h"
#include "gui/reusable/nonclosablemenu.h"
#include "miscellaneous/application.h"
#include "miscellaneous/iconfactory.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "qtlinq/qtlinq.h"

#include <QActionGroup>
#include <QScopedValueRollback>
#include <QWidgetAction>

FeedsToolBar::FeedsToolBar(const QString& title, QWidget* parent) : BaseToolBar(title, parent) {
  // Update right margin of filter textbox.
  QMargins margins = contentsMargins();

  margins.setRight(margins.right() + FILTER_RIGHT_MARGIN);
  setContentsMargins(margins);

  initializeFilter();
  initializeSearchBox();
}

QList<QAction*> FeedsToolBar::availableActions() const {
  QList<QAction*> available_actions = qApp->userActions();

  available_actions.append(m_actionSearchMessages);
  available_actions.append(m_actionMessageFilter);
  available_actions.append(extraActions());

  return available_actions;
}

QList<QAction*> FeedsToolBar::activatedActions() const {
  return actions();
}

void FeedsToolBar::saveAndSetActions(const QStringList& actions) {
  qApp->settings()->setValue(GROUP(GUI), GUI::FeedsToolbarActions, actions.join(QSL(",")));
  loadSpecificActions(convertActions(actions));

  // If user hidden search messages box, then remove the filter.
  if (!activatedActions().contains(m_actionSearchMessages)) {
    m_txtSearchMessages->clear();
  }
}

QList<QAction*> FeedsToolBar::convertActions(const QStringList& actions) {
  QScopedValueRollback<bool> restoring(m_restoringFilter, true);
  for (QAction* action : m_filterActions) {
    action->setChecked(false);
  }

  QList<QAction*> available_actions = availableActions();
  QList<QAction*> spec_actions;

  spec_actions.reserve(actions.size());

  // Iterate action names and add respectable actions into the toolbar.
  for (const QString& action_name : actions) {
    QAction* matching_action = findMatchingAction(action_name, available_actions);

    if (matching_action != nullptr) {
      // Add existing standard action.
      spec_actions.append(matching_action);
    }
    else if (action_name == QSL(SEPARATOR_ACTION_NAME)) {
      // Add new separator.
      auto* act = new QAction(this);

      act->setSeparator(true);
      spec_actions.append(act);
    }
    else if (action_name == QSL(SEARCH_BOX_ACTION_NAME)) {
      // Add search box.
      spec_actions.append(m_actionSearchMessages);
    }
    else if (action_name.startsWith(QSL(FILTER_ACTION_NAME))) {
      // Add filter button.
      spec_actions.append(m_actionMessageFilter);
      activateAction(action_name, m_actionMessageFilter);
    }
    else if (action_name == QSL(SPACER_ACTION_NAME)) {
      // Add new spacer.
      auto* spacer = new QWidget(this);

      spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
      auto* action = new QWidgetAction(this);

      action->setDefaultWidget(spacer);
      action->setIcon(qApp->icons()->fromTheme(QSL("go-jump")));
      action->setProperty("type", SPACER_ACTION_NAME);
      action->setProperty("name", tr("Toolbar spacer"));
      spec_actions.append(action);
    }
  }

  return spec_actions;
}

void FeedsToolBar::loadSpecificActions(const QList<QAction*>& actions, bool initial_load) {
  Q_UNUSED(initial_load)

  clear();

  for (QAction* act : actions) {
    addAction(act);
  }

  handleMessageFilterChange(nullptr);
}

inline FeedsProxyModel::FeedListFilter operator|(FeedsProxyModel::FeedListFilter a, FeedsProxyModel::FeedListFilter b) {
  return static_cast<FeedsProxyModel::FeedListFilter>(static_cast<int>(a) | static_cast<int>(b));
}

void FeedsToolBar::showFeedsWithErrors() {
  for (auto* action : m_filterActions) {
    action->setChecked(action->data().value<FeedsProxyModel::FeedListFilter>() ==
                       FeedsProxyModel::FeedListFilter::ShowWithError);
  }

  handleMessageFilterChange(nullptr);
}

void FeedsToolBar::handleMessageFilterChange(QAction* action) {
  if (m_restoringFilter) {
    return;
  }

  const auto mode = m_filterMatchModes->checkedAction()->data().value<FilteringProxyModel::FilterMatchMode>();
  if (action != nullptr && action->actionGroup() == m_filterMatchModes) {
    qApp->settings()->setValue(GROUP(GUI), GUI::FeedsFilterMatchMode, static_cast<int>(mode));
  }

  auto task = FeedsProxyModel::FeedListFilter::NoFiltering;
  auto checked_tasks = qlinq::from(m_filterActions)
                         .where([this](QAction* act) {
                           return act != m_actionNoFiltering && act->isChecked();
                         })
                         .toList();

  if (action == m_actionNoFiltering || checked_tasks.isEmpty()) {
    checked_tasks.clear();

    for (QAction* tsk : m_filterActions) {
      tsk->setChecked(false);
    }
  }
  else {
    task = FeedsProxyModel::FeedListFilter(0);

    for (QAction* tsk : checked_tasks) {
      task = task | tsk->data().value<FeedsProxyModel::FeedListFilter>();
    }
  }

  m_btnMessageFilter->setDefaultAction(checked_tasks.isEmpty() ? m_actionNoFiltering : checked_tasks.first());

  if (checked_tasks.size() > 1) {
    drawNumberOfCriterias(m_btnMessageFilter, int(checked_tasks.size()));
  }

  QStringList tooltip{m_filterMatchModes->checkedAction()->text()};
  for (QAction* criterion : checked_tasks) {
    tooltip.append(criterion->text());
  }
  if (checked_tasks.isEmpty()) {
    tooltip.append(m_actionNoFiltering->text());
  }
  m_btnMessageFilter->setToolTip(tooltip.join(QL1C('\n')));

  saveToolButtonSelection(QSL(FILTER_ACTION_NAME), GUI::FeedsToolbarActions, checked_tasks);
  emit feedFilterChanged(task, mode);
}

QStringList FeedsToolBar::defaultActions() const {
  return QString(GUI::FeedsToolbarActionsDef).split(QChar(','), SPLIT_BEHAVIOR::SkipEmptyParts);
}

QStringList FeedsToolBar::savedActions() const {
  return qApp->settings()
    ->value(GROUP(GUI), SETTING(GUI::FeedsToolbarActions))
    .toString()
    .split(QChar(','), SPLIT_BEHAVIOR::SkipEmptyParts);
}

QList<QAction*> FeedsToolBar::extraActions() const {
  return m_filterActions;
}

void FeedsToolBar::initializeSearchBox() {
  m_txtSearchMessages =
    new SearchLineEdit(QSL("feed_list_searcher"),
                       {SearchLineEdit::CustomSearchChoice(tr("Everywhere"), int(SearchFields::SearchAll)),
                        SearchLineEdit::CustomSearchChoice(tr("Titles only"), int(SearchFields::SearchTitleOnly))},
                       this);
  m_txtSearchMessages->setSizePolicy(QSizePolicy::Policy::Expanding,
                                     m_txtSearchMessages->sizePolicy().verticalPolicy());
  m_txtSearchMessages->setPlaceholderText(tr("Search feeds"));

  // Setup wrapping action for search box.
  m_actionSearchMessages = new QWidgetAction(this);

  m_actionSearchMessages->setDefaultWidget(m_txtSearchMessages);
  m_actionSearchMessages->setIcon(qApp->icons()->fromTheme(QSL("system-search")));
  m_actionSearchMessages->setProperty("type", SEARCH_BOX_ACTION_NAME);
  m_actionSearchMessages->setProperty("name", tr("Feeds search box"));

  connect(m_txtSearchMessages, &SearchLineEdit::searchCriteriaChanged, this, &FeedsToolBar::searchCriteriaChanged);
}

SearchLineEdit* FeedsToolBar::searchBox() const {
  return m_txtSearchMessages;
}

void FeedsToolBar::initializeFilter() {
  m_menuMessageFilter = new NonClosableMenu(tr("Menu for filtering feeds"), this);

  QString fl = QSL(" ") + tr("(feed list)");

  addActionToMenu(m_menuMessageFilter,
                  qApp->icons()->fromTheme(QSL("mail-mark-read")),
                  tr("No extra filtering"),
                  fl,
                  QVariant::fromValue(FeedsProxyModel::FeedListFilter::NoFiltering),
                  QSL("feedlist_no_filtering"));
  addActionToMenu(m_menuMessageFilter,
                  qApp->icons()->fromTheme(QSL("mail-mark-read")),
                  tr("Show feeds"),
                  fl,
                  QVariant::fromValue(FeedsProxyModel::FeedListFilter::ShowFeeds),
                  QSL("feedlist_show_feeds"));
  addActionToMenu(m_menuMessageFilter,
                  qApp->icons()->fromTheme(QSL("mail-mark-read")),
                  tr("Show folders"),
                  fl,
                  QVariant::fromValue(FeedsProxyModel::FeedListFilter::ShowFolders),
                  QSL("feedlist_show_folders"));
  addActionToMenu(m_menuMessageFilter,
                  qApp->icons()->fromTheme(QSL("mail-mark-read")),
                  tr("Show unread items"),
                  fl,
                  QVariant::fromValue(FeedsProxyModel::FeedListFilter::ShowUnread),
                  QSL("feedlist_show_unread"));
  addActionToMenu(m_menuMessageFilter,
                  qApp->icons()->fromTheme(QSL("mail-mark-read")),
                  tr("Show non-empty items"),
                  fl,
                  QVariant::fromValue(FeedsProxyModel::FeedListFilter::ShowNonEmpty),
                  QSL("feedlist_non_empty"));
  addActionToMenu(m_menuMessageFilter,
                  qApp->icons()->fromTheme(QSL("mail-mark-read")),
                  tr("Show feeds with new articles"),
                  fl,
                  QVariant::fromValue(FeedsProxyModel::FeedListFilter::ShowWithNewArticles),
                  QSL("feedlist_new_articles"));
  addActionToMenu(m_menuMessageFilter,
                  qApp->icons()->fromTheme(QSL("mail-mark-read")),
                  tr("Show feeds with errors"),
                  fl,
                  QVariant::fromValue(FeedsProxyModel::FeedListFilter::ShowWithError),
                  QSL("feedlist_with_error"));
  addActionToMenu(m_menuMessageFilter,
                  qApp->icons()->fromTheme(QSL("mail-mark-read")),
                  tr("Show disabled feeds"),
                  fl,
                  QVariant::fromValue(FeedsProxyModel::FeedListFilter::ShowSwitchedOff),
                  QSL("feedlist_switched_off"));
  addActionToMenu(m_menuMessageFilter,
                  qApp->icons()->fromTheme(QSL("mail-mark-read")),
                  tr("Show enabled feeds"),
                  fl,
                  QVariant::fromValue(FeedsProxyModel::FeedListFilter::ShowSwitchedOn),
                  QSL("feedlist_switched_on"));
  addActionToMenu(m_menuMessageFilter,
                  qApp->icons()->fromTheme(QSL("mail-mark-read")),
                  tr("Show feeds with ignored notifications"),
                  fl,
                  QVariant::fromValue(FeedsProxyModel::FeedListFilter::ShowQuiet),
                  QSL("feedlist_quiet"));
  addActionToMenu(m_menuMessageFilter,
                  qApp->icons()->fromTheme(QSL("mail-mark-read")),
                  tr("Show feeds with article filters"),
                  fl,
                  QVariant::fromValue(FeedsProxyModel::FeedListFilter::ShowWithArticleFilters),
                  QSL("feedlist_with_filters"));

  m_filterActions = m_menuMessageFilter->actions();
  m_actionNoFiltering = m_filterActions.constFirst();
  m_filterMatchModes =
    addFilterMatchModeActions(m_menuMessageFilter,
                              static_cast<
                                FilteringProxyModel::FilterMatchMode>(qApp->settings()
                                                                        ->value(GROUP(GUI),
                                                                                SETTING(GUI::FeedsFilterMatchMode))
                                                                        .toInt()));

  m_btnMessageFilter = new QToolButton(this);
  m_btnMessageFilter->setToolTip(tr("Display all feeds"));
  m_btnMessageFilter->setMenu(m_menuMessageFilter);
  m_btnMessageFilter->setPopupMode(QToolButton::ToolButtonPopupMode::InstantPopup);
  m_btnMessageFilter->setIcon(qApp->icons()->fromTheme(QSL("mail-mark-read")));
  m_btnMessageFilter->setDefaultAction(m_menuMessageFilter->actions().constFirst());

  m_actionMessageFilter = new QWidgetAction(this);
  m_actionMessageFilter->setDefaultWidget(m_btnMessageFilter);
  m_actionMessageFilter->setIcon(m_btnMessageFilter->icon());
  m_actionMessageFilter->setProperty("type", FILTER_ACTION_NAME);
  m_actionMessageFilter->setProperty("name", tr("Feed list filter"));

  connect(m_menuMessageFilter, &QMenu::triggered, this, &FeedsToolBar::handleMessageFilterChange);
  connect(this, &FeedsToolBar::toolButtonStyleChanged, this, [=](Qt::ToolButtonStyle style) {
    m_btnMessageFilter->setToolButtonStyle(style);
  });
}
