// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef GUIACTION_H
#define GUIACTION_H

#include <functional>
#include <utility>

#include <QMetaType>
#include <QString>

class QObject;

struct GuiAction {
  public:
    GuiAction(QString title = {}, QObject* target = nullptr, const std::function<void()>& action = nullptr)
      : m_title(std::move(title)), m_target(target), m_action(action) {}

    QString m_title;
    QObject* m_target;
    std::function<void()> m_action;
};

Q_DECLARE_METATYPE(GuiAction)

#endif // GUIACTION_H
