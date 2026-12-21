// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef GUIACTION_H
#define GUIACTION_H

#include <functional>
#include <utility>

#include <QMetaType>
#include <QPointer>
#include <QString>

struct GuiAction {
  public:
    GuiAction(QString title = {}, QObject* target = nullptr, const std::function<void()>& action = nullptr)
      : m_title(std::move(title)), m_target(target), m_action(action), m_hasTarget(target != nullptr) {
    }

    bool isCallable() const {
      return m_action && (!m_hasTarget || m_target);
    }

    void invoke() const {
      if (isCallable()) {
        m_action();
      }
    }

    bool invokeQueued(QObject* fallback_context) const {
      return isCallable() && QMetaObject::invokeMethod(m_hasTarget ? m_target.data() : fallback_context,
                                                       m_action,
                                                       Qt::ConnectionType::QueuedConnection);
    }

    QString m_title;

  private:
    QPointer<QObject> m_target;
    std::function<void()> m_action;
    bool m_hasTarget;
};

Q_DECLARE_METATYPE(GuiAction)

#endif // GUIACTION_H
