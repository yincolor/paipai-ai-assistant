#include "session_store.h"
#include "i18n.h"

#include "config.h"
#include "util.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QRegularExpression>
#include <algorithm>
#include <utility>

namespace ada {

QString SessionInfo::displayName() const
{
    if (!name.trimmed().isEmpty())
        return name.trimmed();
    if (!preview.trimmed().isEmpty())
        return preview.trimmed();
    if (!id.trimmed().isEmpty())
        return id.trimmed();
    return QFileInfo(path).fileName();
}

bool SessionInfo::matches(const QString &query) const
{
    const QString q = query.trimmed();
    if (q.isEmpty())
        return true;
    return displayName().contains(q, Qt::CaseInsensitive) ||
           id.contains(q, Qt::CaseInsensitive) ||
           path.contains(q, Qt::CaseInsensitive) ||
           model.contains(q, Qt::CaseInsensitive) ||
           cwd.contains(q, Qt::CaseInsensitive) ||
           preview.contains(q, Qt::CaseInsensitive);
}

QString SessionStore::defaultDir()
{
    AppConfig cfg;
    cfg.load();
    return cfg.effectiveSessionDir();
}

bool SessionStore::parseFile(const QString &path, SessionInfo *out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    SessionInfo info;
    info.path = path;
    const QFileInfo fi(path);
    info.mtimeMs = fi.lastModified().toMSecsSinceEpoch();
    info.id = fi.completeBaseName();

    bool sawSession = false;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine();
        if (line.isEmpty())
            continue;
        const bool maybeMsg = line.contains("\"type\":\"message\"") || line.contains("\"type\": \"message\"");
        const bool maybeSess = line.contains("\"type\":\"session\"") || line.contains("\"type\": \"session\"");
        const bool maybeInfo = line.contains("\"session_info\"");
        const bool maybeModel = line.contains("\"model_change\"");
        if (!maybeMsg && !maybeSess && !maybeInfo && !maybeModel)
            continue;
        QJsonParseError err;
        const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject())
            continue;
        const QJsonObject obj = doc.object();
        const QString type = obj.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("session")) {
            sawSession = true;
            if (info.id.isEmpty())
                info.id = obj.value(QStringLiteral("id")).toString();
            else if (obj.contains(QStringLiteral("id")))
                info.id = obj.value(QStringLiteral("id")).toString();
            info.cwd = obj.value(QStringLiteral("cwd")).toString();
        } else if (type == QLatin1String("session_info")) {
            const QString n = obj.value(QStringLiteral("name")).toString();
            if (!n.isEmpty())
                info.name = n;
        } else if (type == QLatin1String("model_change")) {
            const QString m = obj.value(QStringLiteral("modelId")).toString();
            if (!m.isEmpty())
                info.model = m;
        } else if (type == QLatin1String("message")) {
            const QJsonObject msg = obj.value(QStringLiteral("message")).toObject();
            const QString role = msg.value(QStringLiteral("role")).toString();
            if (role == QLatin1String("user")) {
                info.messageCount++;
                if (info.preview.isEmpty()) {
                    QString text;
                    const QJsonValue content = msg.value(QStringLiteral("content"));
                    if (content.isString()) {
                        text = content.toString();
                    } else if (content.isArray()) {
                        const QJsonArray arr = content.toArray();
                        bool hasImage = false;
                        for (const QJsonValue &v : arr) {
                            if (!v.isObject())
                                continue;
                            const QJsonObject b = v.toObject();
                            const QString bt = b.value(QStringLiteral("type")).toString();
                            if (bt == QLatin1String("text"))
                                text += b.value(QStringLiteral("text")).toString();
                            else if (bt == QLatin1String("image"))
                                hasImage = true;
                        }
                        if (hasImage)
                            text.prepend(T("[图片] ", "[Image] "));
                    }
                    text = text.simplified();
                    if (text.size() > 120)
                        text = text.left(120) + QStringLiteral("…");
                    info.preview = text;
                }
            } else if (role == QLatin1String("assistant") || role == QLatin1String("toolResult")) {
                info.messageCount++;
            }
        }
    }
    if (!sawSession)
        return false;
    if (out)
        *out = std::move(info);
    return true;
}

QVector<SessionInfo> SessionStore::scan(const QString &rootDir)
{
    QVector<SessionInfo> result;
    if (rootDir.trimmed().isEmpty())
        return result;
    QDir root(rootDir);
    if (!root.exists())
        return result;
    const QStringList dirs = {rootDir};
    QStringList allDirs = dirs;
    for (const QFileInfo &sub : root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        allDirs << sub.absoluteFilePath();
        QDir subDir(sub.absoluteFilePath());
        for (const QFileInfo &sub2 : subDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
            allDirs << sub2.absoluteFilePath();
    }
    for (const QString &dirPath : allDirs) {
        QDir d(dirPath);
        const QFileInfoList files = d.entryInfoList(QStringList() << QStringLiteral("*.jsonl"),
                                                     QDir::Files | QDir::Readable);
        for (const QFileInfo &fi : files) {
            SessionInfo info;
            if (parseFile(fi.absoluteFilePath(), &info))
                result.push_back(info);
        }
    }
    std::sort(result.begin(), result.end(), [](const SessionInfo &a, const SessionInfo &b) {
        if (a.mtimeMs != b.mtimeMs)
            return a.mtimeMs > b.mtimeMs;
        return a.path < b.path;
    });
    return result;
}

bool SessionStore::remove(const SessionInfo &info)
{
    if (info.path.isEmpty())
        return false;
    return QFile::remove(info.path);
}

} // namespace ada
