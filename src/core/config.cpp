#include "config.h"

#include <QDir>
#include <QByteArray>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

namespace ada {

namespace {

QVariant readGeneral(const QSettings &s, const QString &key, const QVariant &fallback)
{
    // QSettings writes [%General] for the INI "General" section and exposes
    // its keys with a capital G (General/<key>). Older/legacy files used
    // [general] / [General], which QSettings exposes at the root.
    const QString groupedCap = QStringLiteral("General/") + key;
    if (s.contains(groupedCap))
        return s.value(groupedCap);
    const QString grouped = QStringLiteral("general/") + key;
    if (s.contains(grouped))
        return s.value(grouped);
    if (s.contains(key))
        return s.value(key);
    return fallback;
}

QStringList readList(QSettings &s, const QString &key)
{
    if (!s.contains(key))
        return {};
    const QVariant v = s.value(key);
    if (!v.isValid() || v.toString() == QLatin1String("@Invalid()"))
        return {};
    return v.toStringList();
}

QString expandUserPath(const QString &raw)
{
    const QString p = raw.trimmed();
    if (p == QLatin1String("~"))
        return QDir::homePath();
    if (p.startsWith(QLatin1String("~/")))
        return QDir(QDir::homePath()).filePath(p.mid(2));
    return p;
}

} // namespace

QString AppConfig::configPath()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    return QDir(base).filePath(QStringLiteral("paipai-ai-assistant/config.ini"));
}

void AppConfig::load()
{
    QSettings s(configPath(), QSettings::IniFormat);
    fontSize = readGeneral(s, QStringLiteral("font_size"), fontSize).toInt();
    windowWidth = readGeneral(s, QStringLiteral("window_width"), windowWidth).toInt();
    windowHeight = readGeneral(s, QStringLiteral("window_height"), windowHeight).toInt();
    piCommand = readGeneral(s, QStringLiteral("pi_command"), piCommand).toString();
    cwd = readGeneral(s, QStringLiteral("cwd"), cwd).toString();
    language = readGeneral(s, QStringLiteral("language"), language).toString();
    theme = readGeneral(s, QStringLiteral("theme"), theme).toString().trimmed().toLower();
    if (theme != QLatin1String("light") && theme != QLatin1String("dark") &&
        theme != QLatin1String("system"))
        theme = QStringLiteral("system");
    splitterSizes = readGeneral(s, QStringLiteral("splitter_sizes"), splitterSizes).toString();
    s.beginGroup(QStringLiteral("session"));
    modelProvider = s.value(QStringLiteral("model_provider"), modelProvider).toString();
    modelId = s.value(QStringLiteral("model_id"), modelId).toString();
    thinkingLevel = s.value(QStringLiteral("thinking_level"), thinkingLevel).toString();
    lastSessionFile = s.value(QStringLiteral("last_session_file"), lastSessionFile).toString();
    sessionDir = s.value(QStringLiteral("session_dir"), sessionDir).toString();
    sessionSort = s.value(QStringLiteral("session_sort"), sessionSort).toString();
    if (sessionSort != QLatin1String("name") && sessionSort != QLatin1String("opened"))
        sessionSort = QStringLiteral("recent");
    pinnedSessions = readList(s, QStringLiteral("pinned_sessions"));
    recentSessionFiles = readList(s, QStringLiteral("recent_session_files"));
    sessionFoldPrefs = readList(s, QStringLiteral("session_fold_prefs"));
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
    // Write via a fresh temporary file so stale duplicate sections from older
    // versions/tests are cleaned up and the file stays canonical.
    // Unique temporary file per save attempt so concurrent app instances do
    // not remove or overwrite each other's staging file.
    const QString tmp = path + QStringLiteral(".tmp.") +
                        QUuid::createUuid().toString(QUuid::WithoutBraces);
    QFile::remove(tmp);
    bool ok = false;
    {
        QSettings s(tmp, QSettings::IniFormat);
        s.beginGroup(QStringLiteral("General"));
        s.setValue(QStringLiteral("font_size"), fontSize);
        s.setValue(QStringLiteral("window_width"), windowWidth);
        s.setValue(QStringLiteral("window_height"), windowHeight);
        s.setValue(QStringLiteral("pi_command"), piCommand);
        s.setValue(QStringLiteral("cwd"), cwd);
        if (!language.trimmed().isEmpty())
            s.setValue(QStringLiteral("language"), language);
        else
            s.remove(QStringLiteral("language"));
        const QString themeValue = (theme == QLatin1String("light") || theme == QLatin1String("dark"))
                                       ? theme
                                       : QStringLiteral("system");
        s.setValue(QStringLiteral("theme"), themeValue);
        s.setValue(QStringLiteral("splitter_sizes"), splitterSizes);
        s.endGroup();
        s.beginGroup(QStringLiteral("session"));
        s.setValue(QStringLiteral("model_provider"), modelProvider);
        s.setValue(QStringLiteral("model_id"), modelId);
        s.setValue(QStringLiteral("thinking_level"), thinkingLevel);
        s.setValue(QStringLiteral("last_session_file"), lastSessionFile);
        s.setValue(QStringLiteral("session_dir"), sessionDir);
        s.setValue(QStringLiteral("session_sort"), sessionSort);
        if (!pinnedSessions.isEmpty())
            s.setValue(QStringLiteral("pinned_sessions"), pinnedSessions);
        else
            s.remove(QStringLiteral("pinned_sessions"));
        if (!recentSessionFiles.isEmpty())
            s.setValue(QStringLiteral("recent_session_files"), recentSessionFiles);
        else
            s.remove(QStringLiteral("recent_session_files"));
        if (!sessionFoldPrefs.isEmpty())
            s.setValue(QStringLiteral("session_fold_prefs"), sessionFoldPrefs);
        else
            s.remove(QStringLiteral("session_fold_prefs"));
        s.endGroup();
        s.sync();
        ok = s.status() == QSettings::NoError;
    }
    if (!ok) {
        QFile::remove(tmp);
        return false;
    }
    QFile tmpFile(tmp);
    if (!tmpFile.open(QIODevice::ReadOnly)) {
        QFile::remove(tmp);
        return false;
    }
    const QByteArray data = tmpFile.readAll();
    const bool readOk = tmpFile.error() == QFileDevice::NoError;
    tmpFile.close();
    QFile::remove(tmp);
    if (!readOk)
        return false;

    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    if (out.write(data) != data.size()) {
        out.cancelWriting();
        return false;
    }
    return out.commit();
}

QString AppConfig::effectiveSessionDir() const
{
    const QString fallback =
        QDir(QDir::homePath()).filePath(QStringLiteral(".pi/agent/sessions"));
    const QString env = expandUserPath(qEnvironmentVariable("PI_CODING_AGENT_SESSION_DIR"));
    if (!env.isEmpty()) {
        if (QDir(env).exists())
            return env;
        // A stale/mistyped configured directory should not hide all sessions
        // when the default PI session directory is available.
        if (QDir(fallback).exists())
            return fallback;
        return env;
    }
    const QString configured = expandUserPath(sessionDir);
    if (!configured.isEmpty()) {
        if (QDir(configured).exists())
            return configured;
        if (QDir(fallback).exists())
            return fallback;
        return configured;
    }
    return fallback;
}

QString AppConfig::sessionFoldMode(const QString &sessionPath) const
{
    if (sessionPath.isEmpty())
        return QStringLiteral("errors");
    const QString key = QString::fromLatin1(sessionPath.toUtf8().toBase64());
    for (const QString &entry : sessionFoldPrefs) {
        const int sep = entry.indexOf(QLatin1Char('|'));
        if (sep <= 0)
            continue;
        if (entry.left(sep) == key) {
            const QString mode = entry.mid(sep + 1);
            return mode == QLatin1String("collapsed") ? mode : QStringLiteral("errors");
        }
    }
    return QStringLiteral("errors");
}

void AppConfig::setSessionFoldMode(const QString &sessionPath, const QString &mode)
{
    if (sessionPath.isEmpty())
        return;
    const QString key = QString::fromLatin1(sessionPath.toUtf8().toBase64());
    const QString norm = (mode == QLatin1String("collapsed")) ? mode : QStringLiteral("errors");
    const QString value = key + QLatin1Char('|') + norm;
    for (int i = 0; i < sessionFoldPrefs.size(); ++i) {
        const QString &entry = sessionFoldPrefs.at(i);
        const int sep = entry.indexOf(QLatin1Char('|'));
        if (sep > 0 && entry.left(sep) == key) {
            sessionFoldPrefs[i] = value;
            return;
        }
    }
    sessionFoldPrefs.append(value);
}

void AppConfig::removeSessionFoldMode(const QString &sessionPath)
{
    if (sessionPath.isEmpty())
        return;
    const QString key = QString::fromLatin1(sessionPath.toUtf8().toBase64());
    for (int i = sessionFoldPrefs.size() - 1; i >= 0; --i) {
        const QString &entry = sessionFoldPrefs.at(i);
        const int sep = entry.indexOf(QLatin1Char('|'));
        if (sep > 0 && entry.left(sep) == key)
            sessionFoldPrefs.removeAt(i);
    }
}

} // namespace ada
