// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/actionmetadata.h"

#include <QAction>
#include <QVariant>

namespace {
  constexpr char MetadataProperty[] = "rssguard.actionMetadata";
}

ActionMetadata ActionMetadata::get(const QAction& action) {
  return action.property(MetadataProperty).value<ActionMetadata>();
}

void ActionMetadata::set(QAction& action, const ActionMetadata& metadata) {
  action.setProperty(MetadataProperty, QVariant::fromValue(metadata));
}
