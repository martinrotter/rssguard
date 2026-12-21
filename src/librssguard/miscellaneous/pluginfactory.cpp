// For license of this file, see <project-root-folder>/LICENSE.md.

#include "miscellaneous/pluginfactory.h"

#include "definitions/definitions.h"
#include "services/abstract/serviceentrypoint.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonObject>
#include <QPluginLoader>

PluginFactory::PluginFactory() {
}

ServiceEntryPoint* PluginFactory::loadPlugin(const QString& path, QString* error) {
  QPluginLoader loader(path);
  const QJsonValue version = loader.metaData().value(QSL("MetaData")).toObject().value(QSL("rssguardPluginApiVersion"));

  if (!version.isDouble() || version.toDouble() != RSSGUARD_PLUGIN_API_VERSION) {
    if (error != nullptr) {
      *error = QObject::tr("Incompatible plugin API. Rebuild the plugin against this version of RSS Guard.");
    }

    return nullptr;
  }

  auto* plugin = qobject_cast<ServiceEntryPoint*>(loader.instance());

  if (error != nullptr) {
    *error = plugin == nullptr ? loader.errorString() : QString();
  }

  return plugin;
}

QList<ServiceEntryPoint*> PluginFactory::loadPlugins() const {
  QList<ServiceEntryPoint*> plugins;
  QStringList plugin_ids;

  const QString plugin_name_wildcard = pluginNameWildCard();
  const auto plugins_paths = pluginPaths();
  const auto backup_current_dir = QDir::currentPath();

  for (const QString& plugin_folder : plugins_paths) {
    QDirIterator dir_iter(plugin_folder,
                          {plugin_name_wildcard},
                          QDir::Filter::Files,
#if !defined(NDEBUG) || defined(LOAD_PLUGINS_FROM_PARENT)
                          QDirIterator::IteratorFlag::Subdirectories);
#else
                          QDirIterator::IteratorFlag::NoIteratorFlags);
#endif

    qDebugNN << LOGSEC_CORE << "Checking for plugins in" << QUOTE_W_SPACE_DOT(plugin_folder);

    while (dir_iter.hasNext()) {
      dir_iter.next();

      const QFileInfo& plugin_file = dir_iter.fileInfo();

      QCoreApplication::addLibraryPath(plugin_file.absolutePath());
      QDir::setCurrent(plugin_file.absolutePath());

      QString error;
      ServiceEntryPoint* plugin_instance = loadPlugin(plugin_file.absoluteFilePath(), &error);

      QDir::setCurrent(backup_current_dir);

      if (plugin_instance == nullptr) {
        qCriticalNN << LOGSEC_CORE << "The plugin" << QUOTE_W_SPACE(plugin_file.absoluteFilePath())
                    << "was not loaded successfully:" << QUOTE_W_SPACE_DOT(error);
      }
      else {
        if (plugin_ids.contains(plugin_instance->code())) {
          qCriticalNN << LOGSEC_CORE << "Plugin" << QUOTE_W_SPACE(plugin_instance->code())
                      << "was already loaded before. Skipping now.";
        }
        else {
          qDebugNN << LOGSEC_CORE << "Plugin" << QUOTE_W_SPACE(plugin_file.absoluteFilePath()) << "loaded.";

          plugin_instance->setIsDynamicallyLoaded(true);
          plugin_ids.append(plugin_instance->code());
          plugins.append(plugin_instance);
        }
      }
    }
  }

  QDir::setCurrent(backup_current_dir);

  return plugins;
}

QStringList PluginFactory::pluginPaths() const {
  QStringList paths;

#if defined(Q_OS_LINUX) || defined(Q_OS_FREEBSD) || defined(BUILD_MSYS2)
  paths << QCoreApplication::applicationDirPath() + QDir::separator() + QL1S("..") + QDir::separator() +
    QL1S(RSSGUARD_LIBDIR) + QDir::separator() + QL1S(APP_LOW_NAME);
#elif defined(Q_OS_WIN)
  paths << QCoreApplication::applicationDirPath() + QDir::separator() + QL1S("plugins");
#else
  paths << QCoreApplication::applicationDirPath();
#endif

#if !defined(NDEBUG) || defined(LOAD_PLUGINS_FROM_PARENT)
  paths << QCoreApplication::applicationDirPath() + QDir::separator() + QL1S("..") + QDir::separator();
#endif

  return paths;
}

QString PluginFactory::pluginNameWildCard() const {
#if defined(Q_OS_WIN)
  return QSL("*rssguard-*.dll");
#elif defined(Q_OS_LINUX)
  return QSL("*rssguard-*.so");
#elif defined(Q_OS_MACOS)
  return QSL("*rssguard-*.dylib");
#else
  return QSL("*rssguard-*.*");
#endif
}
