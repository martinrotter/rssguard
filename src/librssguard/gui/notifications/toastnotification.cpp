// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/notifications/toastnotification.h"

#include "miscellaneous/iconfactory.h"

#include <QLayout>
#include <QPushButton>
#include <QStyle>

#ifdef Q_OS_MAC
#include <Carbon/Carbon.h>
#endif

namespace {

  class ToastActionLayout : public QLayout {
    public:
      explicit ToastActionLayout(int spacing) {
        setContentsMargins(0, 0, 0, 0);
        setSpacing(spacing);
      }

      ~ToastActionLayout() override {
        qDeleteAll(m_items);
      }

      void addItem(QLayoutItem* item) override {
        m_items.append(item);
      }

      int count() const override {
        return int(m_items.size());
      }

      QLayoutItem* itemAt(int index) const override {
        return m_items.value(index);
      }

      QLayoutItem* takeAt(int index) override {
        return itemAt(index) == nullptr ? nullptr : m_items.takeAt(index);
      }

      bool hasHeightForWidth() const override {
        return true;
      }

      int heightForWidth(int width) const override {
        return arrange(QRect(0, 0, width, 0), false);
      }

      QSize sizeHint() const override {
        QSize size(0, 0);
        for (auto* item : m_items) {
          const QSize hint = item->sizeHint();
          size.rwidth() += hint.width();
          size.setHeight(qMax(size.height(), hint.height()));
        }
        size.rwidth() += qMax(0, count() - 1) * qMax(0, spacing());
        return size;
      }

      void setGeometry(const QRect& rect) override {
        QLayout::setGeometry(rect);
        arrange(rect, true);
      }

    private:
      int arrange(const QRect& rect, bool set_geometry) const {
        const int gap = qMax(0, spacing());
        int x = 0;
        int y = 0;
        int row_height = 0;

        for (auto* item : m_items) {
          const QSize hint = item->sizeHint();
          const int width = qBound(0, hint.width(), qMax(0, rect.width()));

          if (x > 0 && x + gap + width > rect.width()) {
            x = 0;
            y += row_height + gap;
            row_height = 0;
          }
          if (x > 0) {
            x += gap;
          }
          if (set_geometry) {
            const QRect button_rect(rect.x() + x, rect.y() + y, width, hint.height());
            item->setGeometry(QStyle::visualRect(parentWidget()->layoutDirection(), rect, button_rect));
          }

          x += width;
          row_height = qMax(row_height, hint.height());
        }
        return y + row_height;
      }

      QList<QLayoutItem*> m_items;
  };

} // namespace

ToastNotification::ToastNotification(Notification::Event event,
                                     const GuiMessage& msg,
                                     const QList<GuiAction>& actions,
                                     QWidget* parent)
  : BaseToastNotification(parent) {
  m_ui.setupUi(this);
  m_ui.m_lblIcon->setFixedSize({
    48,
    48,
  });

  setupHeading(m_ui.m_lblTitle);
  setupCloseButton(m_ui.m_btnClose);
  setupTimedClosing(false);

  loadNotification(event, msg, actions);
}

QSize ToastNotification::sizeHint() const {
  if (minimumWidth() == maximumWidth() && layout()->hasHeightForWidth()) {
    return QSize(minimumWidth(), layout()->totalHeightForWidth(minimumWidth()));
  }
  return BaseToastNotification::sizeHint();
}

void ToastNotification::loadNotification(Notification::Event event,
                                         const GuiMessage& msg,
                                         const QList<GuiAction>& actions) {
  m_ui.m_lblTitle->setText(msg.m_title);
  m_ui.m_lblTitle->setToolTip(msg.m_title);
  m_ui.m_lblBody->setText(msg.m_message);
  m_ui.m_lblBody->setToolTip(msg.m_message);
  m_ui.m_lblIcon->setPixmap((msg.m_icon.isNull() ? iconForType(msg.m_type) : msg.m_icon)
                              .pixmap({
                                48,
                                48,
                              }));

  auto* action_layout = new ToastActionLayout(m_ui.m_mainLayout->horizontalSpacing());
  for (const GuiAction& action : actions) {
    if (!action.isCallable()) {
      continue;
    }
    auto* button = new QPushButton(action.m_title.isEmpty() ? tr("Do it!") : action.m_title, this);
    button->setMinimumWidth(1);
    button->setToolTip(button->text());
    action_layout->addWidget(button);
    connect(button, &QPushButton::clicked, this, [this, action]() {
      if (action.invokeQueued(qApp)) {
        emit closeRequested(this, true);
      }
    });
  }
  if (action_layout->count() == 0) {
    delete action_layout;
  }
  else {
    m_ui.m_mainLayout->setLayout(m_ui.m_mainLayout->rowCount(), QFormLayout::FieldRole, action_layout);
  }
}

QIcon ToastNotification::iconForType(QSystemTrayIcon::MessageIcon icon) const {
  switch (icon) {
    case QSystemTrayIcon::Warning:
      return qApp->icons()->fromTheme(QSL("dialog-warning"));

    case QSystemTrayIcon::Critical:
      return qApp->icons()->fromTheme(QSL("dialog-error"));

    case QSystemTrayIcon::Information:
      return qApp->icons()->fromTheme(QSL("dialog-information"));

    default:
      return QIcon();
  }
}
