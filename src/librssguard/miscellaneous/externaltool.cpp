// For license of this file, see <project-root-folder>/LICENSE.md.

#include "miscellaneous/externaltool.h"

#include "definitions/definitions.h"
#include "miscellaneous/iconfactory.h"
#include "miscellaneous/iofactory.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "qtlinq/qtlinq.h"

#include <utility>

#include <QDir>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

void ExternalTool::sanitizeParameters() {
  m_executable = QDir::toNativeSeparators(m_executable);
}

ExternalTool::ExternalTool(QString name,
                           QString executable,
                           QString parameters,
                           QStringList domains,
                           QByteArray icon_data)
  : m_name(std::move(name)), m_executable(std::move(executable)), m_parameters(std::move(parameters)),
  m_domains(std::move(domains)), m_iconData(std::move(icon_data)) {
  sanitizeParameters();
}

QByteArray ExternalTool::toString() {
  QJsonObject obj;

  obj[QSL("name")] = name();
  obj[QSL("exe")] = executable();
  obj[QSL("params")] = parameters();
  obj[QSL("domain")] = domains().join(QL1C(','));
  obj[QSL("icon")] = QString::fromLatin1(m_iconData);

  return QJsonDocument(obj).toJson(QJsonDocument::JsonFormat::Compact);
}

std::optional<ExternalTool> ExternalTool::toolForDomain(const QList<ExternalTool>& tools, const QString& domain) {
  if (tools.isEmpty() || domain.isEmpty()) {
    return std::nullopt;
  }

  const QString cleaned_domain = domain.startsWith(QSL("www.")) ? domain.mid(4) : domain;
  auto linq = qlinq::from(tools);

  return linq.firstOrDefault([&cleaned_domain](const ExternalTool& tool) {
    return tool.domains().contains(cleaned_domain, Qt::CaseSensitivity::CaseInsensitive);
  });
}

QString ExternalTool::executable() const {
  return m_executable;
}

QString ExternalTool::parameters() const {
  return m_parameters;
}

ExternalTool ExternalTool::fromString(const QByteArray& str) {
  auto json = QJsonDocument::fromJson(str);
  auto obj = json.object();
  ExternalTool tool(obj[QSL("name")].toString(),
                    obj[QSL("exe")].toString(),
                    obj[QSL("params")].toString(),
                    obj[QSL("domain")].toString().split(QL1C(','), SPLIT_BEHAVIOR::SkipEmptyParts),
                    obj[QSL("icon")].toString().toLatin1());

  return tool;
}

QList<ExternalTool> ExternalTool::toolsFromSettings(Settings* settings) {
  QStringList keys = settings->allKeys(GROUP(ExternalTools));
  QList<ExternalTool> tools;

  for (const QString& key : std::as_const(keys)) {
    auto data = settings->value(GROUP(ExternalTools), key).toByteArray();

    if (data.isEmpty()) {
      continue;
    }

    tools.append(ExternalTool::fromString(data));
  }

  return tools;
}

void ExternalTool::setToolsToSettings(QVector<ExternalTool>& tools, Settings* settings) {
  settings->remove(GROUP(ExternalTools));

  int i = 0;

  for (ExternalTool tool : tools) {
    auto data = tool.toString();
    settings->setValue(GROUP(ExternalTools), QString::number(i++), data);
  }
}

QStringList ExternalTool::domains() const {
  return m_domains;
}

QString ExternalTool::name() const {
  return m_name;
}

QByteArray ExternalTool::iconData() const {
  return m_iconData;
}

QIcon ExternalTool::icon() const {
  const QIcon custom_icon = IconFactory::fromByteArray(m_iconData);

  return custom_icon.isNull() ? QFileIconProvider().icon(QFileInfo(m_executable)) : custom_icon;
}

bool ExternalTool::run(const QString& link) {
  if (parameters().isEmpty()) {
    return IOFactory::startProcessDetached(executable(), {link});
  }
  else {
    auto pars = parameters();

    if (pars.contains(QSL("%1"))) {
      // We replace existing target placeholder.
      pars = pars.replace(QSL("%1"), link);
    }
    else {
      pars += QSL(" '%1'").arg(link);
    }

    auto params = TextFactory::tokenizeProcessArguments(pars);

    return IOFactory::startProcessDetached(executable(), params);
  }
}
