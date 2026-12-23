#pragma once

#include <QString>
#include <QVector>

namespace ada {

struct SessionInfo {
    QString path;
    QString id;
    QString name;
    QString cwd;
    QString preview;
    QString model;
    qint64 mtimeMs = 0;
    qint64 messageCount = 0;

    QString displayName() const;
    bool matches(const QString &query) const;
};

class SessionStore {
public:
    static QString defaultDir();
    static QVector<SessionInfo> scan(const QString &rootDir);
    static bool parseFile(const QString &path, SessionInfo *out);
    static bool remove(const SessionInfo &info);
};

} // namespace ada
