#pragma once

#include <QString>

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

    static QString configPath();
    void load();
    bool save() const;
    QString effectiveSessionDir() const;
};

} // namespace ada
