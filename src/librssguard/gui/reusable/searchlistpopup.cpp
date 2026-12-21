// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/reusable/searchlistpopup.h"

#include <cmath>
#include <utility>

#include <QAbstractListModel>
#include <QApplication>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QHideEvent>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPersistentModelIndex>
#include <QRegion>
#include <QScreen>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyleOption>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>

namespace {
  // Store the per-opening region without changing the exported widget layout.
  constexpr char NoMouseReplayAreaProperty[] = "rssguard.searchListPopup.noMouseReplayArea";
  constexpr int PinSlotWidth = 28;

  QRect pinSlot(const QRect& row, Qt::LayoutDirection direction) {
    const QRect slot(row.right() - PinSlotWidth + 1, row.top(), PinSlotWidth, row.height());
    return QStyle::visualRect(direction, row, slot);
  }
}

class SearchListPopup::RowModel final : public QAbstractListModel {
  public:
    struct Entry {
      Row row;
      bool heading = false;
      std::optional<bool> pinned;
    };

    using QAbstractListModel::QAbstractListModel;

    void replaceRows(QVector<Row> rows, const QHash<int, bool>& pin_states) {
      beginResetModel();
      m_entries.clear();
      QString current_section;

      for (auto& row : rows) {
        if (row.section != current_section) {
          current_section = row.section;

          if (!current_section.isEmpty()) {
            Row heading;
            heading.title = current_section;
            m_entries.append(Entry{std::move(heading), true, std::nullopt});
          }
        }

        const auto pin = pin_states.constFind(row.id);
        const auto pinned = pin == pin_states.cend() ? std::nullopt : std::optional<bool>(pin.value());
        m_entries.append(Entry{std::move(row), false, pinned});
      }

      endResetModel();
    }

    int rowCount(const QModelIndex& parent = {}) const override {
      return parent.isValid() ? 0 : m_entries.size();
    }

    const Entry* entry(const QModelIndex& index) const {
      return index.isValid() && index.model() == this && index.row() < m_entries.size()
        ? &m_entries.at(index.row()) : nullptr;
    }

    std::optional<int> availableId(const QModelIndex& index) const {
      const auto* item = entry(index);

      if (item != nullptr && !item->heading && item->row.enabled && item->row.id >= 0) {
        return item->row.id;
      }

      return std::nullopt;
    }

    std::optional<int> pinId(const QModelIndex& index) const {
      const auto* item = entry(index);
      return item != nullptr && item->pinned.has_value() ? std::optional<int>(item->row.id) : std::nullopt;
    }

    QVariant data(const QModelIndex& index, int role) const override {
      const auto* item = entry(index);

      if (item == nullptr) {
        return {};
      }

      const auto& row = item->row;

      switch (role) {
        case Qt::DisplayRole:
        case Qt::AccessibleTextRole:
          return row.title;

        case Qt::AccessibleDescriptionRole: {
          QStringList description{row.detail, row.trailingText};

          if (item->pinned.value_or(false)) {
            description.append(tr("Pinned"));
          }

          description.removeAll(QString());
          return description.join(QStringLiteral(", "));
        }

        case Qt::ToolTipRole: {
          const QString text = row.detail.isEmpty() ? row.title : tr("%1\n%2").arg(row.title, row.detail);
          const auto escaped = text.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"));
          return QString(QStringLiteral("<qt>") + escaped + QStringLiteral("</qt>"));
        }

        case Qt::CheckStateRole:
          if (row.checked.has_value()) {
            return *row.checked ? Qt::Checked : Qt::Unchecked;
          }

          return {};

        default:
          return {};
      }
    }

    Qt::ItemFlags flags(const QModelIndex& index) const override {
      return availableId(index) ? Qt::ItemIsEnabled | Qt::ItemIsSelectable : Qt::NoItemFlags;
    }

  private:
    QVector<Entry> m_entries;
};

class SearchListPopup::RowDelegate final : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;

    std::optional<QPersistentModelIndex> pressedPin;

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
      const auto& entry = *static_cast<const RowModel*>(index.model())->entry(index);
      const QFontMetrics title_metrics(titleFont(option.font));
      const QFontMetrics detail_metrics(option.font);
      const int small_icon = style(option)->pixelMetric(QStyle::PM_SmallIconSize, &option, option.widget);
      const int text_height = title_metrics.height() + (entry.row.detail.isEmpty() ? 0 : detail_metrics.height() + 1);
      const int content_height = entry.heading ? title_metrics.height() : qMax(small_icon + 6, text_height);
      return QSize(1, content_height + 2 * verticalMargin(option));
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
      QStyleOptionViewItem item(option);
      initStyleOption(&item, index);
      const auto& entry = *static_cast<const RowModel*>(index.model())->entry(index);
      const auto& row = entry.row;
      const auto* panel_style = style(item);
      const int margin = qMax(6, panel_style->pixelMetric(QStyle::PM_FocusFrameHMargin, &item, item.widget) + 4);
      const QRect content = item.rect.adjusted(margin, 0, -margin, 0);
      const QFont title_font = titleFont(item.font);
      const bool selected = item.state.testFlag(QStyle::State_Selected);
      const bool enabled = item.state.testFlag(QStyle::State_Enabled);
      const auto group = enabled || entry.heading
        ? (item.state.testFlag(QStyle::State_Active) ? QPalette::Active : QPalette::Inactive)
        : QPalette::Disabled;

      painter->save();
      painter->setClipRect(item.rect, Qt::IntersectClip);

      if (entry.heading) {
        drawText(painter, item, content, title_font, item.palette.color(group, QPalette::Text), row.title);
        painter->restore();
        return;
      }

      panel_style->drawPrimitive(QStyle::PE_PanelItemViewItem, &item, painter, item.widget);
      const QColor foreground = item.palette.color(group, selected ? QPalette::HighlightedText : QPalette::Text);
      QColor secondary = foreground;
      secondary.setAlphaF(enabled && !selected ? 0.78 : 1.0);
      const QFontMetrics title_metrics(title_font);
      const QFontMetrics detail_metrics(item.font);
      const int small_icon = panel_style->pixelMetric(QStyle::PM_SmallIconSize, &item, item.widget);
      const int icon_box = small_icon + 6;
      const int gap = qMax(6, margin);
      const int centered_icon_y = content.center().y() - (icon_box - 1) / 2;
      const auto visual = [&item](const QRect& rect) {
      return QStyle::visualRect(item.direction, item.rect, rect);
    };

      if (!row.icon.isNull()) {
        const QRect box = visual(QRect(content.left(), centered_icon_y, icon_box, icon_box));

        if (row.iconAccent.isValid() && !selected && enabled) {
          QColor background = row.iconAccent;
          background.setAlphaF(0.16);
          painter->setRenderHint(QPainter::Antialiasing);
          painter->setPen(Qt::NoPen);
          painter->setBrush(background);
          painter->drawRoundedRect(box, 4, 4);
        }

        row.icon.paint(painter, box.adjusted(3, 3, -3, -3), Qt::AlignCenter,
                       enabled ? (selected ? QIcon::Selected : QIcon::Normal) : QIcon::Disabled,
                       row.checked.value_or(false) ? QIcon::On : QIcon::Off);
      }

      const int left = content.left() + icon_box + gap;
      int right = qMin(content.right() + 1, item.rect.right() + 1 - PinSlotWidth);

      if (entry.pinned.has_value() &&
          (entry.pinned.value() || selected || item.state.testFlag(QStyle::State_MouseOver))) {
        drawPin(painter, pinSlot(item.rect, item.direction), foreground, entry.pinned.value());
      }

      if (!row.trailingText.isEmpty()) {
        // Round up: a width rounded down makes drawText() elide text that would fit.
        const int trailing_width =
          qBound(0, int(std::ceil(QFontMetricsF(item.font).horizontalAdvance(row.trailingText))), content.width() / 3);
        right -= trailing_width;
        drawText(painter, item, visual(QRect(right, content.top(), trailing_width, content.height())), item.font,
                 secondary, row.trailingText);
        right -= gap;
      }

      if (row.checked.has_value()) {
        QStyleOptionViewItem check(item);
        check.state &= ~(QStyle::State_On | QStyle::State_Off | QStyle::State_NoChange);
        check.state |= *row.checked ? QStyle::State_On : QStyle::State_Off;
        const int check_width = panel_style->pixelMetric(QStyle::PM_IndicatorWidth, &check, item.widget);
        const int check_height = panel_style->pixelMetric(QStyle::PM_IndicatorHeight, &check, item.widget);
        right -= check_width;
        check.rect = visual(QRect(right, content.center().y() - (check_height - 1) / 2, check_width, check_height));
        panel_style->drawPrimitive(QStyle::PE_IndicatorItemViewItemCheck, &check, painter, item.widget);
        right -= gap;
      }

      const int text_width = qMax(0, right - left);
      const int detail_height = row.detail.isEmpty() ? 0 : detail_metrics.height() + 1;
      const int top = content.top() + (content.height() - title_metrics.height() - detail_height) / 2;
      drawText(painter, item, visual(QRect(left, top, text_width, title_metrics.height())),
               title_font, foreground, row.title);

      if (detail_height > 0) {
        const QRect detail(left, top + title_metrics.height() + 1, text_width, detail_metrics.height());
        drawText(painter, item, visual(detail), item.font, secondary, row.detail);
      }

      painter->restore();
    }

    bool helpEvent(QHelpEvent* event,
                   QAbstractItemView* view,
                   const QStyleOptionViewItem& option,
                   const QModelIndex& index) override {
      const auto* entry = index.isValid() ? static_cast<const RowModel*>(index.model())->entry(index) : nullptr;
      const auto slot = pinSlot(option.rect, option.direction);

      if (view != nullptr && event->type() == QEvent::ToolTip && entry != nullptr && entry->pinned.has_value() &&
          slot.contains(event->pos())) {
        QToolTip::showText(event->globalPos(),
                           entry->pinned.value() ? tr("Unpin command (Shift+Enter)") : tr("Pin command (Shift+Enter)"),
                           view->viewport(),
                           slot);
        return true;
      }

      return QStyledItemDelegate::helpEvent(event, view, option, index);
    }

  private:
    static void drawPin(QPainter* painter, const QRect& slot, const QColor& color, bool pinned) {
      static const QPainterPath shape = []() {
      QPainterPath path;
      path.moveTo(-3.5, -5.5);
      path.lineTo(3.5, -5.5);
      path.lineTo(2.5, -1.0);
      path.lineTo(4.5, 1.0);
      path.lineTo(4.5, 2.0);
      path.lineTo(-4.5, 2.0);
      path.lineTo(-4.5, 1.0);
      path.lineTo(-2.5, -1.0);
      path.closeSubpath();
      path.moveTo(0.0, 2.0);
      path.lineTo(0.0, 6.0);
      return path;
    }
          ();

      painter->save();
      painter->setRenderHint(QPainter::Antialiasing);
      painter->translate(slot.center());
      painter->rotate(45.0);
      painter->setPen(QPen(color, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter->setBrush(pinned ? QBrush(color) : QBrush(Qt::NoBrush));
      painter->drawPath(shape);
      painter->restore();
    }

    static const QStyle* style(const QStyleOptionViewItem& option) {
      return option.widget != nullptr ? option.widget->style() : QApplication::style();
    }

    static int verticalMargin(const QStyleOptionViewItem& option) {
      return qMax(4, style(option)->pixelMetric(QStyle::PM_FocusFrameVMargin, &option, option.widget) + 2);
    }

    static QFont titleFont(QFont font) {
      font.setWeight(QFont::DemiBold);
      return font;
    }

    static void drawText(QPainter* painter,
                         const QStyleOptionViewItem& option,
                         const QRect& rect,
                         const QFont& font,
                         const QColor& color,
                         const QString& text) {
      if (rect.width() <= 0) {
        return;
      }

      const auto alignment = QStyle::visualAlignment(option.direction, Qt::AlignLeading | Qt::AlignVCenter);
      painter->setFont(font);
      painter->setPen(color);
      painter->drawText(rect, int(alignment) | Qt::TextSingleLine,
                        QFontMetrics(font).elidedText(text, Qt::ElideRight, rect.width()));
    }
};

SearchListPopup::SearchListPopup(QWidget* parent)
  : QFrame(parent, Qt::Popup), m_context(new QLabel(this)), m_editor(new QLineEdit(this)),
  m_results(new QListView(this)), m_emptyState(new QLabel(tr("No matching items"), this)),
  m_model(new RowModel(this)) {
  setFrameShape(QFrame::StyledPanel);
  setFrameShadow(QFrame::Plain);
  setAutoFillBackground(true);

  m_context->setTextFormat(Qt::PlainText);
  m_editor->setObjectName(QStringLiteral("m_searchEdit"));
  m_editor->setClearButtonEnabled(true);
  m_editor->installEventFilter(this);
  setFocusProxy(m_editor);

  m_results->setObjectName(QStringLiteral("m_searchResults"));
  m_results->setAccessibleName(tr("Search results"));
  m_results->setModel(m_model);
  m_results->setItemDelegate(new RowDelegate(m_results));
  m_results->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_results->setFocusPolicy(Qt::NoFocus);
  m_results->setMouseTracking(true);
  m_results->viewport()->installEventFilter(this);
  m_results->setSelectionMode(QAbstractItemView::SingleSelection);
  m_results->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  m_results->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_results->setFrameShape(QFrame::NoFrame);
  m_results->setMinimumSize(0, 0);
  m_emptyState->setAlignment(Qt::AlignCenter);

  auto* contents = new QVBoxLayout(this);
  contents->addWidget(m_editor);
  contents->addWidget(m_context);
  contents->addWidget(m_results, 1);
  contents->addWidget(m_emptyState);
  contents->setSizeConstraint(QLayout::SetNoConstraint);

  connect(m_editor, &QLineEdit::textChanged, this, &SearchListPopup::queryChanged);
  connect(m_results, &QListView::clicked, this, &SearchListPopup::activate);
  setRows({});
}

void SearchListPopup::openAt(const QRect& global_anchor, const QString& placeholder, const QString& context_text) {
  openAt(global_anchor, placeholder, context_text, QRegion(global_anchor));
}

void SearchListPopup::openAt(const QRect& global_anchor,
                             const QString& placeholder,
                             const QString& context_text,
                             const QRegion& no_mouse_replay_area) {
  m_anchor = global_anchor;
  setProperty(NoMouseReplayAreaProperty, QVariant::fromValue(no_mouse_replay_area));
  m_openBelow.reset();
  m_contextText = context_text;
  m_context->setAccessibleName(context_text);
  m_context->setVisible(!context_text.isEmpty());
  m_editor->setPlaceholderText(placeholder);
  m_editor->setAccessibleName(placeholder);
  {
    const QSignalBlocker block(m_editor);
    m_editor->clear();
  }

  m_dismissal = Dismissal::Outside;
  m_composing = false;
  m_open = true;
  updateGeometryForAnchor();
  show();
  m_editor->setFocus(Qt::PopupFocusReason);

  scrollToResult(m_results->currentIndex());
}

void SearchListPopup::setRows(QVector<Row> rows, std::optional<int> preferred_id) {
  setRows(std::move(rows), preferred_id, {});
}

void SearchListPopup::setRows(QVector<Row> rows, std::optional<int> preferred_id, const QHash<int, bool>& pin_states) {
  m_model->replaceRows(std::move(rows), pin_states);
  QModelIndex preferred;
  QModelIndex first;

  for (int position = 0; position < m_model->rowCount(); ++position) {
    const QModelIndex index = m_model->index(position, 0);
    const auto id = m_model->availableId(index);

    if (id) {
      if (!first.isValid()) {
        first = index;
      }

      if (id == preferred_id) {
        preferred = index;
        break;
      }
    }
  }

  const bool empty = m_model->rowCount() == 0;
  m_results->setVisible(!empty);
  m_emptyState->setVisible(empty);
  const auto current = preferred.isValid() ? preferred : first;
  m_results->setCurrentIndex(current);

  if (m_open) {
    updateGeometryForAnchor();
    scrollToResult(current);
  }
}

QString SearchListPopup::query() const {
  return m_editor->text();
}

std::optional<int> SearchListPopup::selectedId() const {
  return m_model->availableId(m_results->currentIndex());
}

void SearchListPopup::closeForActivation() {
  m_dismissal = Dismissal::Activation;
  hide();
}

bool SearchListPopup::eventFilter(QObject* watched, QEvent* event) {
  if (watched == m_results->viewport()) {
    if (handlePinMouse(event)) {
      return true;
    }

    if (event->type() == QEvent::MouseButtonRelease) {
      // Let the view resolve the click before scrolling rows underneath the pointer.
      const QPersistentModelIndex selected(m_results->currentIndex());
      QTimer::singleShot(0, this, [this, selected]() {
        if (m_open && selected == m_results->currentIndex()) {
          scrollToResult(selected);
        }
      });
    }
  }

  if (watched != m_editor) {
    return QFrame::eventFilter(watched, event);
  }

  if (event->type() == QEvent::InputMethod) {
    m_composing = !static_cast<QInputMethodEvent*>(event)->preeditString().isEmpty();
  }

  if (event->type() != QEvent::KeyPress || m_composing) {
    return QFrame::eventFilter(watched, event);
  }

  auto* key_event = static_cast<QKeyEvent*>(event);
  auto modifiers = key_event->modifiers();
  modifiers.setFlag(Qt::KeypadModifier, false);

  if (modifiers == Qt::ShiftModifier && (key_event->key() == Qt::Key_Enter || key_event->key() == Qt::Key_Return)) {
    if (const auto id = m_model->pinId(m_results->currentIndex())) {
      if (!key_event->isAutoRepeat()) {
        emit pinRequested(*id);
      }

      return true;
    }
  }

  if (modifiers != Qt::NoModifier) {
    return QFrame::eventFilter(watched, event);
  }

  switch (key_event->key()) {
    case Qt::Key_Up:
    case Qt::Key_Down:
      moveSelection(key_event->key() == Qt::Key_Up ? -1 : 1);
      return true;

    case Qt::Key_PageUp:
    case Qt::Key_PageDown: {
      const int current_height = qMax(1, m_results->sizeHintForRow(m_results->currentIndex().row()));
      const int page = qMax(1, m_results->viewport()->height() / current_height);
      moveSelection(key_event->key() == Qt::Key_PageUp ? -1 : 1, page);
      return true;
    }

    case Qt::Key_Enter:
    case Qt::Key_Return:
      activate(m_results->currentIndex());
      return true;

    case Qt::Key_Escape:
      m_dismissal = Dismissal::Cancelled;
      hide();
      return true;

    default:
      return QFrame::eventFilter(watched, event);
  }
}

bool SearchListPopup::handlePinMouse(QEvent* event) {
  const auto type = event->type();

  if (!m_open || (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonDblClick &&
                  type != QEvent::MouseButtonRelease)) {
    return false;
  }

  const auto* mouse = static_cast<QMouseEvent*>(event);

  if (mouse->button() != Qt::LeftButton) {
    return false;
  }

#if QT_VERSION_MAJOR >= 6
  const auto pos = mouse->position().toPoint();
#else
  const auto pos = mouse->pos();
#endif
  const auto index = m_results->indexAt(pos);
  const auto id = m_model->pinId(index);
  const bool over_pin = id && pinSlot(m_results->visualRect(index), m_results->layoutDirection()).contains(pos);
  auto& pressed = static_cast<RowDelegate*>(m_results->itemDelegate())->pressedPin;

  if (type != QEvent::MouseButtonRelease) {
    pressed.reset();

    if (over_pin) {
      pressed.emplace(index);
    }

    return over_pin;
  }

  if (!pressed) {
    return false;
  }

  const bool clicked = over_pin && *pressed == index;
  pressed.reset();

  if (clicked) {
    if (m_model->availableId(index)) {
      m_results->setCurrentIndex(index);
    }

    emit pinRequested(*id);
  }

  return true;
}

void SearchListPopup::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Escape) {
    event->accept();

    if (!m_composing) {
      m_dismissal = Dismissal::Cancelled;
      hide();
    }

    return;
  }

  QFrame::keyPressEvent(event);
}

void SearchListPopup::mousePressEvent(QMouseEvent* event) {
#if QT_VERSION_MAJOR >= 6
  const QPoint global_pos = event->globalPosition().toPoint();
#else
  const QPoint global_pos = event->globalPos();
#endif

  // A press on an opener should dismiss the popup without reopening it on replay.
  if (!geometry().contains(global_pos) && property(NoMouseReplayAreaProperty).value<QRegion>().contains(global_pos)) {
    setAttribute(Qt::WA_NoMouseReplay);
  }

  QFrame::mousePressEvent(event);
}

void SearchListPopup::hideEvent(QHideEvent* event) {
  QFrame::hideEvent(event);

  if (m_open) {
    m_open = false;
    static_cast<RowDelegate*>(m_results->itemDelegate())->pressedPin.reset();
    emit dismissed(m_dismissal);
  }
}

void SearchListPopup::activate(const QModelIndex& index) {
  if (m_open) {
    if (const auto id = m_model->availableId(index)) {
      scrollToResult(index);
      emit activationRequested(*id);
    }
  }
}

void SearchListPopup::moveSelection(int direction, int steps) {
  int position = m_results->currentIndex().row();

  if (position < 0 && direction < 0) {
    position = m_model->rowCount();
  }

  auto index = m_results->currentIndex();

  for (int next = position + direction; next >= 0 && next < m_model->rowCount(); next += direction) {
    const QModelIndex candidate = m_model->index(next, 0);

    if (m_model->availableId(candidate)) {
      index = candidate;

      if (--steps == 0) {
        break;
      }
    }
  }

  if (index.isValid()) {
    m_results->setCurrentIndex(index);
    scrollToResult(index);
  }
}

void SearchListPopup::scrollToResult(const QModelIndex& index) {
  if (!index.isValid()) {
    return;
  }

  const auto previous = m_model->index(index.row() - 1, 0);
  const auto* entry = m_model->entry(previous);

  if (entry != nullptr && entry->heading) {
    m_results->scrollTo(previous, QAbstractItemView::EnsureVisible);
  }

  m_results->scrollTo(index, QAbstractItemView::EnsureVisible);
}

void SearchListPopup::updateGeometryForAnchor() {
  auto* target_screen = QGuiApplication::screenAt(m_anchor.center());

  if (target_screen == nullptr) {
    target_screen = parentWidget() == nullptr ? QGuiApplication::primaryScreen() : parentWidget()->screen();
  }

  if (target_screen == nullptr) {
    return;
  }

  const auto screen_area = target_screen->availableGeometry();
  const int width = qMin(560, screen_area.width());
  const auto margins = layout()->contentsMargins();
  const int context_width = qMax(1, width - margins.left() - margins.right() - 2 * frameWidth());
  m_context->setText(QFontMetrics(m_context->font()).elidedText(m_contextText, Qt::ElideRight, context_width));

  int results_height = 0;

  for (int row = 0; row < qMin(9, m_model->rowCount()); ++row) {
    results_height += m_results->sizeHintForRow(row);
  }

  const auto empty_height = m_emptyState->sizeHint().height() + 12;
  const auto fixed_height = margins.top() + margins.bottom() + 2 * frameWidth() +
    m_editor->sizeHint().height() + layout()->spacing() +
    (m_context->isHidden() ? 0 : m_context->sizeHint().height() + layout()->spacing());
  const int preferred_height = fixed_height + (results_height > 0 ? results_height : empty_height);
  const int below = screen_area.bottom() - m_anchor.bottom();
  const int above = m_anchor.top() - screen_area.top();

  if (!m_openBelow.has_value()) {
    m_openBelow = below >= preferred_height || below >= above;
  }

  const bool keep_top = !*m_openBelow && isVisible();
  const int available = keep_top ? screen_area.bottom() - geometry().top() + 1 : (*m_openBelow ? below : above);
  const int space = qMax(available, fixed_height + 24);
  const int height = qMin(preferred_height, qMin(space, screen_area.height()));
  const int x = qBound(screen_area.left(), m_anchor.center().x() - width / 2, screen_area.right() - width + 1);
  const int preferred_y = keep_top ? geometry().top() : (*m_openBelow ? m_anchor.bottom() + 1 : m_anchor.top() -
                                                         height);
  const int y = qBound(screen_area.top(), preferred_y, screen_area.bottom() - height + 1);
  setGeometry(x, y, width, height);
}
