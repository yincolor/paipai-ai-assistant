#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

namespace ada {

inline QString jstr(const QJsonObject &o, const char *key)
{
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isString() ? v.toString() : QString();
}

inline bool jbool(const QJsonObject &o, const char *key, bool def = false)
{
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isBool() ? v.toBool() : def;
}

inline qint64 jint(const QJsonObject &o, const char *key, qint64 def = 0)
{
    const QJsonValue v = o.value(QLatin1String(key));
    if (v.isDouble())
        return static_cast<qint64>(v.toDouble());
    return def;
}

inline QString compactJson(const QJsonValue &value)
{
    if (value.isUndefined() || value.isNull())
        return QString();
    QJsonDocument doc;
    if (value.isObject())
        doc = QJsonDocument(value.toObject());
    else if (value.isArray())
        doc = QJsonDocument(value.toArray());
    else {
        if (value.isString())
            return value.toString();
        return QString();
    }
    return QString::fromUtf8(doc.toJson(QJsonDocument::Compact));
}

inline bool isUtf8Continuation(unsigned char c)
{
    return (c & 0xC0) == 0x80;
}

inline QString truncateUtf8(const QString &s, int maxChars)
{
    if (s.size() <= maxChars)
        return s;
    return s.left(maxChars) + QStringLiteral("\n…（内容过长，已截断）");
}

} // namespace ada
