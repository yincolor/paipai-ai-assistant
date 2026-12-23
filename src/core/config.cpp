#include "config.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace ada {

QString AppConfig::configPath()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    return QDir(base).filePath(QStringLiteral("paipai-ai-assistant/config.ini"));
}

void AppConfig::load()
{
    QSettings s(configPath(), QSettings::IniFormat);
    s.beginGroup(QStringLiteral("general"));
    fontSize = s.value(QStringLiteral("font_size"), fontSize).toInt();
    windowWidth = s.value(QStringLiteral("window_width"), windowWidth).toInt();
    windowHeight = s.value(QStringLiteral("window_height"), windowHeight).toInt();
    piCommand = s.value(QStringLiteral("pi_command"), piCommand).toString();
    cwd = s.value(QStringLiteral("cwd"), cwd).toString();
    s.endGroup();
    s.beginGroup(QStringLiteral("session"));
    modelProvider = s.value(QStringLiteral("model_provider"), modelProvider).toString();
    modelId = s.value(QStringLiteral("model_id"), modelId).toString();
    thinkingLevel = s.value(QStringLiteral("thinking_level"), thinkingLevel).toString();
    lastSessionFile = s.value(QStringLiteral("last_session_file"), lastSessionFile).toString();
    sessionDir = s.value(QStringLiteral("session_dir"), sessionDir).toString();
    s.endGroup();

    if (fontSize < 8 || fontSize > 32)
        fontSize = 12;
    if (windowWidth < 400)
        windowWidth = 1200;
    if (windowHeight < 300)
        windowHeight = 800;
    if (piCommand.trimmed().isEmpty())
        piCommand = QStringLiteral("pi");
}

bool AppConfig::save() const
{
    const QString path = configPath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSettings s(path, QSettings::IniFormat);
    s.beginGroup(QStringLiteral("general"));
    s.setValue(QStringLiteral("font_size"), fontSize);
    s.setValue(QStringLiteral("window_width"), windowWidth);
    s.setValue(QStringLiteral("window_height"), windowHeight);
    s.setValue(QStringLiteral("pi_command"), piCommand);
    s.setValue(QStringLiteral("cwd"), cwd);
    s.endGroup();
    s.beginGroup(QStringLiteral("session"));
    s.setValue(QStringLiteral("model_provider"), modelProvider);
    s.setValue(QStringLiteral("model_id"), modelId);
    s.setValue(QStringLiteral("thinking_level"), thinkingLevel);
    s.setValue(QStringLiteral("last_session_file"), lastSessionFile);
    s.setValue(QStringLiteral("session_dir"), sessionDir);
    s.endGroup();
    s.sync();
    return s.status() == QSettings::NoError;
}

QString AppConfig::effectiveSessionDir() const
{
    const QString env = qEnvironmentVariable("PI_CODING_AGENT_SESSION_DIR");
    if (!env.trimmed().isEmpty())
        return env;
    if (!sessionDir.trimmed().isEmpty())
        return sessionDir;
    return QDir(QDir::homePath()).filePath(QStringLiteral(".pi/agent/sessions"));
}

} // namespace ada
