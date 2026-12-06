// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef ACTIONMETADATA_H
#define ACTIONMETADATA_H

#include <QMetaType>
#include <QStringList>

class QAction;

enum class ActionCategory {
  Unspecified,
  Feeds,
  Articles,
  Accounts,
  View,
  Tabs,
  Browser,
  Tools
};

enum class ActionScope {
  Unspecified,
  Application,
  Account,
  FeedSelection,
  ArticleSelection,
  CurrentTab
};

enum class ActionTone {
  Normal,
  Destructive
};

struct RSSGUARD_DLLSPEC ActionMetadata {
    QString id;
    QString titleOverride;
    QStringList keywords;
    ActionCategory category = ActionCategory::Unspecified;
    ActionScope scope = ActionScope::Unspecified;
    ActionTone tone = ActionTone::Normal;
    bool suggested = false;

    static ActionMetadata get(const QAction& action);
    static void set(QAction& action, const ActionMetadata& metadata);
};

Q_DECLARE_METATYPE(ActionMetadata)

#endif // ACTIONMETADATA_H
