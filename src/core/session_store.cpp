#include "session_store.h"
#include "app_log.h"
#include "i18n.h"

#include "config.h"
#include "util.h"

#include "simdjson.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string_view>
#include <utility>

namespace ada {

namespace {

struct SessionCacheEntry {
    qint64 size = 0;
    qint64 mtimeMs = 0;
    SessionInfo info;
};

QHash<QString, SessionCacheEntry> &sessionCache()
{
    static QHash<QString, SessionCacheEntry> cache;
    return cache;
}

std::mutex &sessionCacheMutex()
{
    static std::mutex mutex;
    return mutex;
}

QString cacheKey(const QString &path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

// Reads the file in bounded chunks and invokes fn for each non-empty line
// without allocating a QByteArray copy per line. CRLF is normalized.
template <typename Fn>
bool forEachLine(const QString &path, Fn &&fn)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;

    constexpr qint64 kChunkSize = 4 * 1024 * 1024;
    QByteArray buffer;
    buffer.reserve(kChunkSize + 4096);

    while (!f.atEnd()) {
        const QByteArray chunk = f.read(kChunkSize);
        if (chunk.isEmpty()) {
            if (f.error() != QFileDevice::NoError)
                return false;
            break;
        }
        buffer.append(chunk);

        qsizetype start = 0;
        for (;;) {
            const char *base = buffer.constData();
            const void *found = std::memchr(base + start, '\n',
                                            static_cast<size_t>(buffer.size() - start));
            if (!found)
                break;
            const qsizetype nl = static_cast<const char *>(found) - base;
            qsizetype end = nl;
            if (end > start && buffer.at(end - 1) == '\r')
                --end;
            if (end > start)
                fn(base + start, end - start);
            start = nl + 1;
        }
        if (start > 0)
            buffer.remove(0, start);
    }

    if (!buffer.isEmpty()) {
        qsizetype end = buffer.size();
        if (end > 0 && buffer.at(end - 1) == '\r')
            --end;
        if (end > 0)
            fn(buffer.constData(), end);
    }
    return true;
}

QString fromUtf8(std::string_view sv)
{
    return QString::fromUtf8(sv.data(), static_cast<int>(sv.size()));
}

// Reads a field as a string. existsOut reports whether the key was present
// (even if its value was null/number/object, matching QJsonObject::contains).
bool domString(const simdjson::dom::object &obj, std::string_view key,
               QString *out, bool *existsOut = nullptr)
{
    if (out)
        out->clear();
    if (existsOut)
        *existsOut = false;

    simdjson::dom::element element;
    if (obj[key].get(element) != simdjson::SUCCESS)
        return false;
    if (existsOut)
        *existsOut = true;
    std::string_view sv;
    if (element.get_string().get(sv) == simdjson::SUCCESS) {
        if (out)
            *out = fromUtf8(sv);
        return true;
    }
    return false;
}

void parseLine(const char *data, qsizetype len, simdjson::dom::parser &parser,
               SessionInfo &info, bool &sawSession)
{
    simdjson::dom::element doc;
    if (parser.parse(data, static_cast<size_t>(len)).get(doc) != simdjson::SUCCESS)
        return;
    simdjson::dom::object obj;
    if (doc.get_object().get(obj) != simdjson::SUCCESS)
        return;

    QString type;
    if (!domString(obj, "type", &type) || type.isEmpty())
        return;

    if (type == QLatin1String("session")) {
        sawSession = true;
        QString id;
        bool hasId = false;
        domString(obj, "id", &id, &hasId);
        if (hasId)
            info.id = id;
        domString(obj, "cwd", &info.cwd);
    } else if (type == QLatin1String("session_info")) {
        QString n;
        domString(obj, "name", &n);
        if (!n.isEmpty())
            info.name = n;
    } else if (type == QLatin1String("model_change")) {
        QString m;
        domString(obj, "modelId", &m);
        if (!m.isEmpty())
            info.model = m;
    } else if (type == QLatin1String("message")) {
        simdjson::dom::object msg;
        if (obj["message"].get_object().get(msg) != simdjson::SUCCESS)
            return;
        QString role;
        domString(msg, "role", &role);
        if (role == QLatin1String("user")) {
            info.messageCount++;
            if (info.preview.isEmpty()) {
                QString text;
                bool hasImage = false;
                simdjson::dom::element content;
                if (msg["content"].get(content) == simdjson::SUCCESS) {
                    if (content.is_string()) {
                        std::string_view sv;
                        if (content.get_string().get(sv) == simdjson::SUCCESS)
                            text = fromUtf8(sv);
                    } else if (content.is_array()) {
                        simdjson::dom::array arr;
                        if (content.get_array().get(arr) == simdjson::SUCCESS) {
                            for (auto item : arr) {
                                simdjson::dom::object block;
                                if (item.get_object().get(block) != simdjson::SUCCESS)
                                    continue;
                                QString bt;
                                domString(block, "type", &bt);
                                if (bt == QLatin1String("text")) {
                                    QString t;
                                    domString(block, "text", &t);
                                    text += t;
                                } else if (bt == QLatin1String("image")) {
                                    hasImage = true;
                                }
                            }
                        }
                    }
                }
                if (hasImage)
                    text.prepend(T("[图片] ", "[Image] "));
                text = text.simplified();
                if (text.size() > 120)
                    text = text.left(120) + QStringLiteral("…");
                info.preview = text;
            }
        } else if (role == QLatin1String("assistant") ||
                   role == QLatin1String("toolResult")) {
            info.messageCount++;
        }
    }
}

} // namespace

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
    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile())
        return false;
    SessionInfo info;
    info.path = path;
    info.mtimeMs = fi.lastModified().toMSecsSinceEpoch();
    info.id = fi.completeBaseName();

    bool sawSession = false;
    simdjson::dom::parser parser;
    const bool ok = forEachLine(path, [&](const char *data, qsizetype len) {
        parseLine(data, len, parser, info, sawSession);
    });
    if (!ok || !sawSession)
        return false;
    if (out)
        *out = std::move(info);
    return true;
}

bool SessionStore::parseFileCached(const QString &path, SessionInfo *out)
{
    const QFileInfo fi(path);
    const QString key = cacheKey(path);
    if (!fi.exists() || !fi.isFile()) {
        std::lock_guard<std::mutex> lock(sessionCacheMutex());
        sessionCache().remove(key);
        return false;
    }

    const qint64 size = fi.size();
    const qint64 mtimeMs = fi.lastModified().toMSecsSinceEpoch();
    {
        std::lock_guard<std::mutex> lock(sessionCacheMutex());
        const auto it = sessionCache().constFind(key);
        if (it != sessionCache().constEnd() && it->size == size &&
            it->mtimeMs == mtimeMs) {
            if (out)
                *out = it->info;
            return true;
        }
    }

    SessionInfo info;
    if (!parseFile(key, &info)) {
        std::lock_guard<std::mutex> lock(sessionCacheMutex());
        sessionCache().remove(key);
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(sessionCacheMutex());
        sessionCache().insert(key, SessionCacheEntry{size, mtimeMs, info});
    }
    if (out)
        *out = std::move(info);
    return true;
}

void SessionStore::clearCache()
{
    std::lock_guard<std::mutex> lock(sessionCacheMutex());
    sessionCache().clear();
}

QVector<SessionInfo> SessionStore::scan(const QString &rootDir)
{
    QVector<SessionInfo> result;
    if (rootDir.trimmed().isEmpty())
        return result;
    QDir root(rootDir);
    if (!root.exists()) {
        logWarning(QStringLiteral("会话目录不存在: ") + rootDir);
        return result;
    }
    const QStringList dirs = {rootDir};
    QStringList allDirs = dirs;
    for (const QFileInfo &sub : root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        allDirs << sub.absoluteFilePath();
        QDir subDir(sub.absoluteFilePath());
        for (const QFileInfo &sub2 : subDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
            allDirs << sub2.absoluteFilePath();
    }

    QSet<QString> seen;
    for (const QString &dirPath : allDirs) {
        QDir d(dirPath);
        const QFileInfoList files = d.entryInfoList(QStringList() << QStringLiteral("*.jsonl"),
                                                     QDir::Files | QDir::Readable);
        for (const QFileInfo &fi : files) {
            const QString filePath = fi.absoluteFilePath();
            SessionInfo info;
            if (parseFileCached(filePath, &info)) {
                seen.insert(cacheKey(filePath));
                result.push_back(std::move(info));
            }
        }
    }

    const QString rootPath = QDir::cleanPath(QFileInfo(rootDir).absoluteFilePath());
    const QString rootPrefix = rootPath.endsWith(QLatin1Char('/'))
                                   ? rootPath
                                   : rootPath + QLatin1Char('/');
    {
        std::lock_guard<std::mutex> lock(sessionCacheMutex());
        auto &cache = sessionCache();
        for (auto it = cache.begin(); it != cache.end();) {
            if (it.key().startsWith(rootPrefix) && !seen.contains(it.key()))
                it = cache.erase(it);
            else
                ++it;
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
    const QString key = cacheKey(info.path);
    const bool ok = QFile::remove(info.path);
    if (ok) {
        std::lock_guard<std::mutex> lock(sessionCacheMutex());
        sessionCache().remove(key);
    }
    return ok;
}

} // namespace ada
