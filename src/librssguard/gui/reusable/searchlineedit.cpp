// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/reusable/searchlineedit.h"

#include "gui/reusable/plaintoolbutton.h"
#include "miscellaneous/application.h"
#include "miscellaneous/iconfactory.h"
#include "miscellaneous/settings.h"

#include <QActionGroup>
#include <QKeyEvent>
#include <QMenu>
#include <QTimer>
#include <QWidgetAction>

SearchLineEdit::SearchLineEdit(const QString& object_name,
                               const QList<CustomSearchChoice>& choices,
                               QWidget* parent)
  : BaseLineEdit(parent), m_btnSearchOptions(new PlainToolButton(this)), m_listFiltered(false) {
  setObjectName(object_name);

  Qt::CaseSensitivity save_sens = Qt::CaseSensitivity(qApp->settings()
                                                        ->value(objectName(),
                                                                QSL("case_sensitivity"),
                                                                int(Qt::CaseSensitivity::CaseInsensitive))
                                                        .toInt());
  SearchMode save_mode =
    SearchMode(qApp->settings()->value(objectName(), QSL("search_mode"), int(SearchMode::FixedString)).toInt());
  bool incremental_search = qApp->settings()->value(objectName(), QSL("incremental_search"), true).toBool();

  QWidgetAction* act = new QWidgetAction(this);

  m_tmrSearchPattern = new QTimer(this);
  m_tmrSearchPattern->setSingleShot(true);
  m_tmrSearchPattern->setInterval(1000);

  m_menu = new QMenu(m_btnSearchOptions);

  m_actionGroupChoices = new QActionGroup(this);
  m_actionGroupChoices->setExclusive(true);

  m_actionGroupModes = new QActionGroup(this);
  m_actionGroupModes->setExclusive(true);

  m_actCaseSensitivity = m_menu->addAction(qApp->icons()->fromTheme(QSL("format-text-bold")), tr("Case-sensitive"));
  m_actCaseSensitivity->setCheckable(true);
  m_actCaseSensitivity->setChecked(save_sens == Qt::CaseSensitivity::CaseSensitive);

  m_actIncrementalSearch = m_menu->addAction(tr("Search while typing"));
  m_actIncrementalSearch->setCheckable(true);
  m_actIncrementalSearch->setChecked(incremental_search);

  m_menu->addSeparator();

  // Setup tool button.
  m_btnSearchOptions->setIcon(qApp->icons()->fromTheme(QSL("system-search")));
  m_btnSearchOptions->setPopupMode(QToolButton::ToolButtonPopupMode::InstantPopup);
  m_btnSearchOptions->setMenu(m_menu);

  act->setDefaultWidget(m_btnSearchOptions);

  addAction(act, QLineEdit::ActionPosition::LeadingPosition);

  // Load predefined modes.
  for (SearchMode mode : {SearchMode::FixedString, SearchMode::Wildcard, SearchMode::RegularExpression}) {
    QAction* ac =
      m_actionGroupModes->addAction(m_menu->addAction(qApp->icons()->fromTheme(QSL("edit-find"), QSL("system-search")),
                                                      titleForMode(mode)));

    ac->setCheckable(true);
    ac->setData(int(mode));
    ac->setChecked(mode == save_mode);
  }

  if (m_actionGroupModes->checkedAction() == nullptr) {
    m_actionGroupModes->actions().first()->setChecked(true);
  }

  if (!choices.isEmpty()) {
    bool valid_custom_choice = false;
    const int save_custom_choice =
      qApp->settings()->value(objectName(), QSL("criteria"), choices.first().m_data).toInt(&valid_custom_choice);
    m_menu->addSeparator();

    // Load custom choices.
    for (const CustomSearchChoice& choice : choices) {
      QAction* ac = m_actionGroupChoices->addAction(m_menu->addAction(qApp->icons()->fromTheme(QSL("system-search")),
                                                                      choice.m_title));

      ac->setCheckable(true);
      ac->setData(choice.m_data);
      ac->setChecked(valid_custom_choice && choice.m_data == save_custom_choice);
    }

    if (m_actionGroupChoices->checkedAction() == nullptr) {
      m_actionGroupChoices->actions().first()->setChecked(true);
    }
  }

  connect(this, &SearchLineEdit::textChanged, this, &SearchLineEdit::onSearchTextChanged);
  connect(this, &SearchLineEdit::submitted, this, &SearchLineEdit::submitSearch);
  connect(m_menu, &QMenu::triggered, this, &SearchLineEdit::onSearchOptionTriggered);
  connect(m_tmrSearchPattern, &QTimer::timeout, this, &SearchLineEdit::startSearch);
  connect(this, &SearchLineEdit::searchCriteriaChanged, this, &SearchLineEdit::saveSearchConfig);

  setListFilteredTooltip(tr("Some items are hidden by current search or filtering."));
}

void SearchLineEdit::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key::Key_Escape && event->modifiers() == Qt::NoModifier && hasFocus() && !text().isEmpty()) {
    event->accept();
    clear();
    return;
  }

  BaseLineEdit::keyPressEvent(event);
}

void SearchLineEdit::onSearchTextChanged(const QString& text) {
  m_tmrSearchPattern->stop();

  if (text.isEmpty()) {
    startSearch();
  }
  else if (m_actIncrementalSearch->isChecked()) {
    m_tmrSearchPattern->start();
  }
}

void SearchLineEdit::submitSearch() {
  if (text().isEmpty()) {
    return;
  }

  m_tmrSearchPattern->stop();
  startSearch();
}

void SearchLineEdit::onSearchOptionTriggered(QAction* action) {
  m_tmrSearchPattern->stop();

  if (action == m_actIncrementalSearch) {
    qApp->settings()->setValue(objectName(), QSL("incremental_search"), m_actIncrementalSearch->isChecked());

    if (m_actIncrementalSearch->isChecked() && !text().isEmpty()) {
      m_tmrSearchPattern->start();
    }
  }
  else {
    startSearch();
  }
}

bool SearchLineEdit::listFiltered() const {
  return m_listFiltered;
}

void SearchLineEdit::setListFilteredTooltip(const QString& tooltip) {
  m_listFilteredTooltip = tooltip;
  updateListFilteredVisuals();
}

void SearchLineEdit::setListFiltered(bool filtered) {
  if (filtered == m_listFiltered) {
    return;
  }

  m_listFiltered = filtered;
  updateListFilteredVisuals();
}

void SearchLineEdit::updateListFilteredVisuals() {
  setProperty("listFiltered", m_listFiltered);

  if (m_listFiltered) {
    m_btnSearchOptions->setIcon(qApp->icons()->fromTheme(QSL("view-filter"), QSL("system-search")));
  }
  else {
    m_btnSearchOptions->setIcon(qApp->icons()->fromTheme(QSL("system-search"), QSL("system-search")));
  }

  m_btnSearchOptions->setAttentionBorderVisible(m_listFiltered);
  setToolTip(m_listFiltered ? m_listFilteredTooltip : QString());
  update();
}

void SearchLineEdit::startSearch() {
  const auto* mode_action = m_actionGroupModes->checkedAction();
  const auto* choice_action = m_actionGroupChoices->checkedAction();
  const auto mode = mode_action == nullptr ? SearchMode::FixedString : SearchMode(mode_action->data().toInt());
  const int custom_criteria = choice_action == nullptr ? 0 : choice_action->data().toInt();

  bool case_sensitive = m_actCaseSensitivity->isChecked();

  emit searchCriteriaChanged(mode,
                             case_sensitive ? Qt::CaseSensitivity::CaseSensitive : Qt::CaseSensitivity::CaseInsensitive,
                             custom_criteria,
                             text());
}

void SearchLineEdit::saveSearchConfig(SearchMode mode,
                                      Qt::CaseSensitivity sensitivity,
                                      int custom_criteria,
                                      const QString& phrase) {
  Q_UNUSED(phrase)

  qApp->settings()->setValue(objectName(), QSL("case_sensitivity"), int(sensitivity));
  qApp->settings()->setValue(objectName(), QSL("search_mode"), int(mode));
  qApp->settings()->setValue(objectName(), QSL("criteria"), custom_criteria);
}

QString SearchLineEdit::titleForMode(SearchMode mode) {
  switch (mode) {
    case SearchLineEdit::SearchMode::FixedString:
      return tr("Fixed text");

    case SearchLineEdit::SearchMode::Wildcard:
      return tr("Wildcard");

    case SearchLineEdit::SearchMode::RegularExpression:
      return tr("Regular expression");

    default:
      return {};
  }
}
