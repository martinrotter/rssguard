// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef SEARCHLINEEDIT_H
#define SEARCHLINEEDIT_H

#include "gui/reusable/baselineedit.h"

class QActionGroup;
class QAction;
class PlainToolButton;

class SearchLineEdit : public BaseLineEdit {
  Q_OBJECT

  public:
    struct CustomSearchChoice {
      public:
        CustomSearchChoice(const QString& title, int data)
          : m_title(title), m_data(data) {
        }

        QString m_title;
        int m_data;
    };

    enum class SearchMode {
      FixedString = 1,
      Wildcard = 2,
      RegularExpression = 4
    };

    explicit SearchLineEdit(const QString& object_name,
                            const QList<CustomSearchChoice>& choices,
                            QWidget* parent = nullptr);

    bool listFiltered() const;
    void setListFilteredTooltip(const QString& tooltip);

  public slots:
    void setListFiltered(bool filtered);

  private slots:
    void onSearchTextChanged(const QString& text);
    void submitSearch();
    void onSearchOptionTriggered(QAction* action);
    void startSearch();
    void saveSearchConfig(SearchMode mode, Qt::CaseSensitivity sensitivity, int custom_criteria, const QString& phrase);

  signals:
    void searchCriteriaChanged(SearchMode mode,
                               Qt::CaseSensitivity sensitivity,
                               int custom_criteria,
                               const QString& phrase);

  protected:
    void keyPressEvent(QKeyEvent* event) override;

  private:
    QString titleForMode(SearchMode mode);
    void updateListFilteredVisuals();

  private:
    QTimer* m_tmrSearchPattern;
    PlainToolButton* m_btnSearchOptions;
    QMenu* m_menu;
    QAction* m_actCaseSensitivity;
    QAction* m_actIncrementalSearch;
    QActionGroup* m_actionGroupModes;
    QActionGroup* m_actionGroupChoices;
    QString m_listFilteredTooltip;
    bool m_listFiltered;
};

#endif // SEARCHLINEEDIT_H
