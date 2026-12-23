#include "session_history.h"

#include "util.h"
#include "session_state.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

namespace ada {

HistoryCursor::HistoryCursor(const QString &path)
    : m_path(path)
{
    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile())
        return;
    m_file.setFileName(path);
    if (!m_file.open(QIODevice::ReadOnly))
        return;
    m_pos = m_file.size();
    m_valid = true;
}

HistoryCursor::~HistoryCursor()
{
    if (m_file.isOpen())
        m_file.close();
}

bool HistoryCursor::atEof() const
{
    return !m_valid || m_eof || m_pos <= 0;
}

bool HistoryCursor::readPrevLine(QByteArray *out)
{
    while (m_pos > 0) {
        qint64 end = m_pos;
        char last = 0;
        if (!m_file.seek(end - 1) || m_file.read(&last, 1) != 1)
            return false;
        if (last == '\n')
            --end;
        if (end == 0) {
            m_pos = 0;
            return false;
        }
        qint64 chunkSize = 64 * 1024;
        qint64 chunkStart = qMax<qint64>(0, end - chunkSize);
        for (;;) {
            const qint64 n = end - chunkStart;
            if (!m_file.seek(chunkStart))
                return false;
            const QByteArray buf = m_file.read(n);
            if (buf.size() != n)
                return false;
            const int nl = buf.lastIndexOf('\n');
            if (nl >= 0) {
                const qint64 lineStart = chunkStart + nl + 1;
                *out = buf.mid(nl + 1);
                m_pos = lineStart;
                if (out->endsWith('\r'))
                    out->chop(1);
                return true;
            }
            if (chunkStart == 0) {
                *out = buf;
                m_pos = 0;
                if (out->endsWith('\r'))
                    out->chop(1);
                return true;
            }
            chunkSize *= 2;
            chunkStart = qMax<qint64>(0, end - chunkSize);
        }
    }
    return false;
}

void HistoryCursor::appendMessageItems(const QJsonObject &msg,
                                       QVector<std::shared_ptr<HistoryItem>> &items)
{
    const QString role = msg.value(QStringLiteral("role")).toString();
    if (role == QLatin1String("user")) {
        auto item = std::make_shared<HistoryItem>();
        item->kind = HistoryKind::User;
        QString text;
        bool hasImage = false;
        const QJsonValue content = msg.value(QStringLiteral("content"));
        if (content.isString()) {
            text = content.toString();
        } else if (content.isArray()) {
            for (const QJsonValue &v : content.toArray()) {
                if (!v.isObject())
                    continue;
                const QJsonObject b = v.toObject();
                const QString bt = b.value(QStringLiteral("type")).toString();
                if (bt == QLatin1String("text"))
                    text += b.value(QStringLiteral("text")).toString();
                else if (bt == QLatin1String("image"))
                    hasImage = true;
            }
        }
        if (hasImage)
            text.prepend(QStringLiteral("[图片] "));
        item->text = text;
        items.push_back(item);
    } else if (role == QLatin1String("assistant")) {
        QString text;
        QString thinking;
        SessionState::extractMessageContent(msg, &text, &thinking);
        if (!text.isEmpty() || !thinking.isEmpty()) {
            auto item = std::make_shared<HistoryItem>();
            item->kind = HistoryKind::Assistant;
            item->text = text;
            item->thinking = thinking;
            items.push_back(item);
        }
        const QJsonValue content = msg.value(QStringLiteral("content"));
        if (content.isArray()) {
            for (const QJsonValue &v : content.toArray()) {
                if (!v.isObject())
                    continue;
                const QJsonObject b = v.toObject();
                if (b.value(QStringLiteral("type")).toString() != QLatin1String("toolCall"))
                    continue;
                auto item = std::make_shared<HistoryItem>();
                item->kind = HistoryKind::Tool;
                item->toolPhase = ToolPhase::Run;
                QString title = b.value(QStringLiteral("name")).toString();
                if (title.isEmpty())
                    title = QStringLiteral("?");
                const QJsonValue args = b.value(QStringLiteral("arguments"));
                const QString argsText = compactJson(args);
                if (!argsText.isEmpty())
                    title += QLatin1Char(' ') + argsText;
                item->toolTitle = title;
                items.push_back(item);
            }
        }
    } else if (role == QLatin1String("toolResult")) {
        auto item = std::make_shared<HistoryItem>();
        item->kind = HistoryKind::Tool;
        const bool isErr = msg.value(QStringLiteral("isError")).toBool();
        item->toolPhase = isErr ? ToolPhase::ResultError : ToolPhase::Result;
        QString tool = msg.value(QStringLiteral("toolName")).toString();
        if (tool.isEmpty())
            tool = QStringLiteral("?");
        item->toolTitle = tool + (isErr ? QStringLiteral(" 失败") : QStringLiteral(" 完成"));
        QString text;
        bool hasImage = false;
        const QJsonValue content = msg.value(QStringLiteral("content"));
        if (content.isString()) {
            text = content.toString();
        } else if (content.isArray()) {
            for (const QJsonValue &v : content.toArray()) {
                if (!v.isObject())
                    continue;
                const QJsonObject b = v.toObject();
                const QString bt = b.value(QStringLiteral("type")).toString();
                if (bt == QLatin1String("text"))
                    text += b.value(QStringLiteral("text")).toString();
                else if (bt == QLatin1String("image"))
                    hasImage = true;
            }
        }
        if (hasImage)
            text.prepend(QStringLiteral("[图片] "));
        item->toolBody = text;
        items.push_back(item);
    }
}

void HistoryCursor::processEntryLine(const QJsonObject &root,
                                     QVector<std::shared_ptr<HistoryItem>> &revItems)
{
    const QString id = root.value(QStringLiteral("id")).toString();
    if (id.isEmpty() || id != m_expectedId)
        return;
    QVector<std::shared_ptr<HistoryItem>> lineItems;
    const QString type = root.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("message")) {
        const QJsonObject msg = root.value(QStringLiteral("message")).toObject();
        if (!msg.isEmpty())
            appendMessageItems(msg, lineItems);
    }
    for (int i = lineItems.size() - 1; i >= 0; --i)
        revItems.push_back(lineItems.at(i));
    m_expectedId = root.value(QStringLiteral("parentId")).toString();
    if (m_expectedId.isEmpty())
        m_eof = true;
}

QVector<std::shared_ptr<HistoryItem>> HistoryCursor::load(int maxItems)
{
    QVector<std::shared_ptr<HistoryItem>> rev;
    if (!m_valid || maxItems <= 0)
        return rev;
    while (!m_eof && m_pos > 0 && rev.size() < maxItems) {
        QByteArray line;
        if (!readPrevLine(&line)) {
            m_eof = true;
            break;
        }
        if (line.trimmed().isEmpty())
            continue;
        QJsonParseError err;
        const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            continue;
        }
        const QJsonObject root = doc.object();
        if (!m_initialized) {
            const QString id = root.value(QStringLiteral("id")).toString();
            if (!id.isEmpty()) {
                m_initialized = true;
                m_expectedId = id;
            }
        }
        if (m_initialized)
            processEntryLine(root, rev);
    }
    QVector<std::shared_ptr<HistoryItem>> result;
    result.reserve(rev.size());
    for (int i = rev.size() - 1; i >= 0; --i)
        result.push_back(rev.at(i));
    return result;
}

} // namespace ada
