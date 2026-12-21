// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/reusable/styleditemdelegate.h"

#include "definitions/definitions.h"
#include "definitions/globals.h"

#include <QColor>
#include <QTreeView>

StyledItemDelegate::StyledItemDelegate(int height_row, int padding_row, QObject* parent, int wrapped_column)
  : QStyledItemDelegate(parent), m_rowHeight(height_row), m_rowPadding(padding_row), m_wrappedColumn(wrapped_column) {
}

void StyledItemDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const {
  QStyleOptionViewItem item_option(option);

  // NOTE: Yes, display focus rectangles too, they are actually useful in some cases.
  /*
     if (Globals::hasFlag(item_option.state, QStyle::StateFlag::State_HasFocus)) {
     item_option.state = item_option.state ^ QStyle::StateFlag::State_HasFocus;
     }
   */

  bool rtl = index.data(TEXT_DIRECTION_ROLE).value<Qt::LayoutDirection>() == Qt::LayoutDirection::RightToLeft;

  if (rtl) {
    item_option.direction = Qt::LayoutDirection::RightToLeft;
  }

  if (Globals::hasFlag(item_option.state, QStyle::StateFlag::State_Selected) &&
      index.data(Qt::ItemDataRole::ForegroundRole).isValid()) {
    item_option.palette.setColor(QPalette::ColorRole::HighlightedText,
                                 index.data(HIGHLIGHTED_FOREGROUND_ROLE).value<QColor>());
  }

  if (Globals::hasFlag(item_option.state, QStyle::StateFlag::State_Selected) &&
      index.data(Qt::ItemDataRole::BackgroundRole).isValid()) {
    item_option.palette.setColor(QPalette::ColorRole::Highlight,
                                 index.data(HIGHLIGHTED_BACKGROUND_ROLE).value<QColor>());
  }

  QStyledItemDelegate::paint(painter, item_option, index);
}

QSize StyledItemDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const {
  QStyleOptionViewItem size_option(option);

  if (m_rowHeight <= 0 && index.column() == m_wrappedColumn &&
      size_option.features.testFlag(QStyleOptionViewItem::ViewItemFeature::WrapText)) {
    const QTreeView* tree = qobject_cast<const QTreeView*>(option.widget);

    if (tree != nullptr) {
      // QTreeView requests row heights without a column width. Let the style wrap at the actual cell width.
      size_option.rect = QRect(0, 0, qMax(1, tree->columnWidth(index.column())), 1);
    }
  }

  auto original_hint = QStyledItemDelegate::sizeHint(size_option, index);
  QSize new_hint;

  if (m_rowHeight <= 0) {
    new_hint = original_hint;
  }
  else {
    new_hint = QSize(original_hint.width(), m_rowHeight);
  }

  if (m_rowPadding > 0) {
    new_hint.setHeight(new_hint.height() + (2 * m_rowPadding));
  }

  return new_hint;
}
