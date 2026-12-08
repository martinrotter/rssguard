// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef SEARCHLISTPOPUP_H
#define SEARCHLISTPOPUP_H

#include <optional>

#include <QColor>
#include <QFrame>
#include <QHash>
#include <QIcon>
#include <QRect>
#include <QString>
#include <QVector>

class QHideEvent;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QListView;
class QModelIndex;
class QMouseEvent;
class QRegion;

class RSSGUARD_DLLSPEC SearchListPopup : public QFrame {
    Q_OBJECT

  public:
    struct Row {
        int id = -1;
        QString title;
        QString detail;
        QString section;
        QIcon icon;
        QString trailingText;
        QColor iconAccent;
        bool enabled = true;
        std::optional<bool> checked;
    };

    enum class Dismissal {
      Cancelled,
      Outside,
      Activation
    };
    Q_ENUM(Dismissal)

    explicit SearchListPopup(QWidget* parent = nullptr);

    void openAt(const QRect& global_anchor, const QString& placeholder, const QString& context_text);
    void openAt(const QRect& global_anchor,
                const QString& placeholder,
                const QString& context_text,
                const QRegion& no_mouse_replay_area);
    void setRows(QVector<Row> rows, std::optional<int> preferred_id = std::nullopt);
    void setRows(QVector<Row> rows, std::optional<int> preferred_id, const QHash<int, bool>& pin_states);
    QString query() const;
    std::optional<int> selectedId() const;
    void closeForActivation();

  signals:
    void queryChanged(const QString& query);
    void activationRequested(int id);
    void pinRequested(int id);
    void dismissed(Dismissal reason);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void hideEvent(QHideEvent* event) override;

  private:
    class RowModel;
    class RowDelegate;

    bool handlePinMouse(QEvent* event);
    void activate(const QModelIndex& index);
    void moveSelection(int direction, int steps = 1);
    void scrollToResult(const QModelIndex& index);
    void updateGeometryForAnchor();

    QLabel* m_context;
    QLineEdit* m_editor;
    QListView* m_results;
    QLabel* m_emptyState;
    RowModel* m_model;
    QRect m_anchor;
    std::optional<bool> m_openBelow;
    QString m_contextText;
    Dismissal m_dismissal = Dismissal::Outside;
    bool m_open = false;
    bool m_composing = false;
};

#endif // SEARCHLISTPOPUP_H
