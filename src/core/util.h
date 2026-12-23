#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QString>

#include "i18n.h"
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

// Strip ANSI/VT escape sequences and non-printable control characters from
// terminal output and extension UI strings (some extensions put colored
// status text containing ANSI escapes into setStatus/setWidget).
inline QString sanitizeTerminalText(const QString &text)
{
    static const QRegularExpression ansi(QStringLiteral(
        R"(\x1B(?:\[[0-?]*[ -/]*[@-~]|\][^\x07]*(?:\x07|\x1B\\)|[@-_]))"));
    QString out = text;
    out.remove(ansi);
    out.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    out.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    QString filtered;
    filtered.reserve(out.size());
    for (const QChar ch : out) {
        const ushort u = ch.unicode();
        if (u == 0x0A || u == 0x09 || u >= 0x20) {
            if (u != 0x7F)
                filtered.append(ch);
        }
    }
    return filtered;
}

inline QString formatToolArguments(const QJsonValue &args)
{
    if (args.isObject()) {
        const QJsonObject obj = args.toObject();
        if (obj.size() == 1 && obj.value(QStringLiteral("command")).isString())
            return obj.value(QStringLiteral("command")).toString();
    }
    return compactJson(args);
}

inline bool isUtf8Continuation(unsigned char c)
{
    return (c & 0xC0) == 0x80;
}

inline QString truncateUtf8(const QString &s, int maxChars)
{
    if (s.size() <= maxChars)
        return s;
    return s.left(maxChars) + T("\n…（内容过长，已截断）", "\n… (content truncated)");
}

} // namespace ada
