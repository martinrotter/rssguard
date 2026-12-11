// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/notifications/toastnotificationsmanager.h"

#include "gui/notifications/articlelistnotification.h"
#include "gui/notifications/basetoastnotification.h"
#include "gui/notifications/toastnotification.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"

#include <QRect>
#include <QScreen>
#include <QWindow>

#include <utility>

namespace {
  constexpr int NOTIFICATION_SPACING = 16;
} // namespace

QString ToastNotificationsManager::textForPosition(ToastNotificationsManager::NotificationPosition pos) {
  switch (pos) {
    case TopLeft:
      return QObject::tr("top-left");

    case TopRight:
      return QObject::tr("top-right");

    case BottomLeft:
      return QObject::tr("bottom-left");

    case BottomRight:
    default:
      return QObject::tr("bottom-right");
  }
}

ToastNotificationsManager::ToastNotificationsManager(QObject* parent)
  : QObject(parent), m_position(ToastNotificationsManager::NotificationPosition::TopRight), m_screen(0),
    m_horizontalMargin(0), m_verticalMargin(0), m_width(0), m_opacity(0.0), m_articleListNotification(nullptr) {
  resetNotifications(false);
}

QList<BaseToastNotification*> ToastNotificationsManager::activeNotifications() const {
  return m_activeNotifications;
}

int ToastNotificationsManager::screen() const {
  return m_screen;
}

void ToastNotificationsManager::setScreen(int screen) {
  m_screen = screen;
}

ToastNotificationsManager::NotificationPosition ToastNotificationsManager::position() const {
  return m_position;
}

void ToastNotificationsManager::setPosition(NotificationPosition position) {
  m_position = position;
}

void ToastNotificationsManager::resetNotifications(bool reload_existing_notifications) {
  m_position = qApp->settings()
                 ->value(GROUP(GUI), SETTING(GUI::ToastNotificationsPosition))
                 .value<ToastNotificationsManager::NotificationPosition>();
  m_screen = qApp->settings()->value(GROUP(GUI), SETTING(GUI::ToastNotificationsScreen)).toInt();
  m_horizontalMargin =
    qApp->settings()->value(GROUP(GUI), SETTING(GUI::ToastNotificationsHorizontalMargin)).toInt();
  m_verticalMargin = qApp->settings()->value(GROUP(GUI), SETTING(GUI::ToastNotificationsVerticalMargin)).toInt();
  m_opacity = qApp->settings()->value(GROUP(GUI), SETTING(GUI::ToastNotificationsOpacity)).toDouble();
  m_width = qApp->settings()->value(GROUP(GUI), SETTING(GUI::ToastNotificationsWidth)).toInt();

  if (reload_existing_notifications) {
    auto notif = m_activeNotifications;

    clear();

    while (!notif.isEmpty()) {
      BaseToastNotification* one_notif = notif.takeLast();

      processNotification(one_notif);
    }
  }
}

void ToastNotificationsManager::clear() {
  while (!m_activeNotifications.isEmpty()) {
    closeNotification(m_activeNotifications.constLast(), false);
  }
}

void ToastNotificationsManager::processNotification(BaseToastNotification* notif) {
  notif->setWindowOpacity(m_opacity);
  notif->setFixedWidth(m_width);

  notif->show();

  const QRect screen_area = moveToProperScreen(notif)->availableGeometry();

  // Make sure notification is finally resized.
  notif->adjustSize();
  QCoreApplication::processEvents();

  // Move notification, at this point we already need to know its precise size.
  moveNotificationToCorner(notif, screen_area);

  // Remove out-of-bounds old notifications and shift existing
  // ones to make space for new notifications.
  removeOutOfBoundsNotifications(notif->height(), screen_area.height());
  makeSpaceForNotification(notif->height());

  m_activeNotifications.prepend(notif);
}

void ToastNotificationsManager::showNotification(Notification::Event event,
                                                 const GuiMessage& msg,
                                                 const QList<GuiAction>& actions) {
  BaseToastNotification* notif;

  if (!msg.m_feedFetchResults.updatedFeeds().isEmpty()) {
    if (m_articleListNotification == nullptr) {
      initializeArticleListNotification();
    }
    else if (m_activeNotifications.contains(m_articleListNotification)) {
      // Article notification is somewhere in list, clear first to move it to first positon.
      closeNotification(m_articleListNotification, false);
    }

    m_articleListNotification->loadResults(msg.m_feedFetchResults.updatedFeeds());

    notif = m_articleListNotification;
  }
  else {
    notif = new ToastNotification(event, msg, actions, qApp->mainFormWidget());
    hookNotification(notif);
  }

  processNotification(notif);
}

void ToastNotificationsManager::closeNotification(BaseToastNotification* notif, bool free_from_memory) {
  auto notif_idx = m_activeNotifications.indexOf(notif);

  m_activeNotifications.removeAll(notif);

  if (free_from_memory) {
    notif->deleteLater();
  }
  else {
    notif->hide();
  }

  // Shift all notifications.
  if (notif_idx < 0) {
    return;
  }

  makeSpaceForNotification(notif->height(), true, notif_idx);
}

void ToastNotificationsManager::initializeArticleListNotification() {
  m_articleListNotification = new ArticleListNotification(qApp->mainFormWidget());
  m_articleListNotification->hide();
  hookNotification(m_articleListNotification);

  connect(m_articleListNotification,
          &ArticleListNotification::openingArticleInArticleListRequested,
          this,
          &ToastNotificationsManager::openingArticleInArticleListRequested);

  connect(m_articleListNotification,
          &ArticleListNotification::dataChangeNotificationTriggered,
          this,
          &ToastNotificationsManager::dataChangeNotificationTriggered);

  connect(m_articleListNotification,
          &ArticleListNotification::oneArticleSetReadUnreadById,
          this,
          &ToastNotificationsManager::oneArticleSetReadUnreadById);
}

void ToastNotificationsManager::hookNotification(BaseToastNotification* notif) {
  connect(notif,
          &BaseToastNotification::closeRequested,
          this,
          [this](BaseToastNotification* notif, bool free_from_memory) {
            closeNotification(notif, free_from_memory && notif != m_articleListNotification);
          });
}

void ToastNotificationsManager::moveNotificationToCorner(BaseToastNotification* notif, const QRect& screen_area) {
  const QRect frame = notif->frameGeometry();
  const bool right_aligned = m_position == TopRight || m_position == BottomRight;
  const bool bottom_aligned = m_position == BottomLeft || m_position == BottomRight;
  const int x = right_aligned ? screen_area.x() + screen_area.width() - m_horizontalMargin - frame.width()
                              : screen_area.x() + m_horizontalMargin;
  const int y = bottom_aligned ? screen_area.y() + screen_area.height() - m_verticalMargin - frame.height()
                               : screen_area.y() + m_verticalMargin;
  notif->move(x, y);
}

void ToastNotificationsManager::makeSpaceForNotification(int height_to_make_space, bool reverse, int start_index) {
  const int distance = height_to_make_space + NOTIFICATION_SPACING;
  const bool grows_down = m_position == TopLeft || m_position == TopRight;
  const int offset = grows_down != reverse ? distance : -distance;

  for (int i = start_index; i < m_activeNotifications.size(); ++i) {
    auto* notif = m_activeNotifications.at(i);
    notif->move(notif->x(), notif->y() + offset);
  }
}

void ToastNotificationsManager::removeOutOfBoundsNotifications(int height_to_reserve, int available_height) {
  int stack_height = m_verticalMargin + height_to_reserve;
  for (const auto* notification : std::as_const(m_activeNotifications)) {
    stack_height += notification->height() + NOTIFICATION_SPACING;
  }

  while (stack_height > available_height && !m_activeNotifications.isEmpty()) {
    auto* oldest_notification = m_activeNotifications.constLast();
    stack_height -= oldest_notification->height() + NOTIFICATION_SPACING;
    closeNotification(oldest_notification, oldest_notification != m_articleListNotification.data());
  }
}

QScreen* ToastNotificationsManager::moveToProperScreen(BaseToastNotification* notif) {
  if (m_screen >= 0) {
    auto all_screens = QGuiApplication::screens();

    if (m_screen < all_screens.size()) {
      notif->windowHandle()->setScreen(all_screens.at(m_screen));

      return all_screens.at(m_screen);
    }
  }

  return QGuiApplication::primaryScreen();
}
