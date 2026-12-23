#pragma once

#include <QString>
#include <QStringList>

namespace ada {

struct AppConfig {
    int fontSize = 12;
    int windowWidth = 1200;
    int windowHeight = 800;
    QString piCommand = QStringLiteral("pi");
    QString cwd;
    QString modelProvider;
    QString modelId;
    QString thinkingLevel = QStringLiteral("high");
    QString lastSessionFile;
    QString sessionDir;
    QString language;
    QString theme = QStringLiteral("system");
    QString splitterSizes;
    QString sessionSort = QStringLiteral("recent");
    QStringList pinnedSessions;
    QStringList recentSessionFiles;
    // Per-session folding preference: encoded as "<base64(path)>|<mode>".
    // Supported modes: "errors" (default: only error results expanded) and
    // "collapsed" (all tool/thinking sections collapsed).
    QStringList sessionFoldPrefs;

    static QString configPath();
    void load();
    bool save() const;
    QString effectiveSessionDir() const;
    QString sessionFoldMode(const QString &sessionPath) const;
    void setSessionFoldMode(const QString &sessionPath, const QString &mode);
    void removeSessionFoldMode(const QString &sessionPath);
};

} // namespace ada
