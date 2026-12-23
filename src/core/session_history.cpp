#include "session_history.h"
#include "i18n.h"

#include "util.h"
#include "session_state.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSet>

#include <algorithm>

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

bool HistoryCursor::readPrevLine(QByteArray *out, qint64 *lineStart)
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
                const qint64 start = chunkStart + nl + 1;
                *out = buf.mid(nl + 1);
                m_pos = start;
                if (lineStart)
                    *lineStart = start;
                if (out->endsWith('\r'))
                    out->chop(1);
                return true;
            }
            if (chunkStart == 0) {
                *out = buf;
                m_pos = 0;
                if (lineStart)
                    *lineStart = 0;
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

static void appendMessageItemsFromMsg(const QJsonObject &msg,
                                       const QString &entryId, qint64 entryOffset,
                                       bool lazy,
                                       QVector<HistoryItemPtr> &items)
{
    const QString role = msg.value(QStringLiteral("role")).toString();
    if (role == QLatin1String("user")) {
        auto item = std::make_shared<HistoryItem>();
        item->kind = HistoryKind::User;
        item->entryId = entryId;
        item->entryOffset = entryOffset;
        item->lazy = lazy;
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
        const QString prefix = hasImage ? T("[图片] ", "[Image] ") : QString();
        item->hasImage = hasImage;
        item->textLength = prefix.size() + text.size();
        if (lazy) {
            item->text.clear();
        } else {
            if (hasImage)
                text.prepend(prefix);
            item->text = text;
        }
        items.push_back(item);
    } else if (role == QLatin1String("assistant")) {
        QString text;
        QString thinking;
        SessionState::extractMessageContent(msg, &text, &thinking);
        if (!text.isEmpty() || !thinking.isEmpty()) {
            auto item = std::make_shared<HistoryItem>();
            item->kind = HistoryKind::Assistant;
            item->entryId = entryId;
            item->entryOffset = entryOffset;
            item->lazy = lazy;
            item->textLength = text.size();
            item->thinkingLength = thinking.size();
            if (!lazy) {
                item->text = text;
                item->thinking = thinking;
            }
            items.push_back(item);
        }
        const QJsonValue content = msg.value(QStringLiteral("content"));
        if (content.isArray()) {
            const QJsonArray arr = content.toArray();
            for (int idx = 0; idx < arr.size(); ++idx) {
                const QJsonValue &v = arr.at(idx);
                if (!v.isObject())
                    continue;
                const QJsonObject b = v.toObject();
                if (b.value(QStringLiteral("type")).toString() != QLatin1String("toolCall"))
                    continue;
                auto item = std::make_shared<HistoryItem>();
                item->kind = HistoryKind::Tool;
                item->toolPhase = ToolPhase::Run;
                item->entryId = entryId;
                item->entryOffset = entryOffset;
                item->subIndex = idx;
                item->lazy = lazy;
                QString title = b.value(QStringLiteral("name")).toString();
                if (title.isEmpty())
                    title = QStringLiteral("?");
                item->toolTitle = title;
                item->toolCallId = b.value(QStringLiteral("id")).toString();
                const QJsonValue args = b.value(QStringLiteral("arguments"));
                const QString body = formatToolArguments(args);
                item->toolBodyLength = body.size();
                if (!lazy)
                    item->toolBody = body;
                items.push_back(item);
            }
        }
    } else if (role == QLatin1String("toolResult")) {
        auto item = std::make_shared<HistoryItem>();
        item->kind = HistoryKind::Tool;
        item->entryId = entryId;
        item->entryOffset = entryOffset;
        item->lazy = lazy;
        const bool isErr = msg.value(QStringLiteral("isError")).toBool();
        item->toolPhase = isErr ? ToolPhase::ResultError : ToolPhase::Result;
        QString tool = msg.value(QStringLiteral("toolName")).toString();
        if (tool.isEmpty())
            tool = QStringLiteral("?");
        item->toolTitle = tool;
        item->toolCallId = msg.value(QStringLiteral("toolCallId")).toString();
        if (msg.contains(QStringLiteral("durationMs")))
            item->toolDurationMs = static_cast<qint64>(msg.value(QStringLiteral("durationMs")).toDouble());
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
        const QString prefix = hasImage ? T("[图片] ", "[Image] ") : QString();
        item->hasImage = hasImage;
        item->toolBodyLength = prefix.size() + text.size();
        if (lazy) {
            item->toolBody.clear();
        } else {
            if (hasImage)
                text.prepend(prefix);
            item->toolBody = text;
        }
        items.push_back(item);
    }
}

void HistoryCursor::appendMessageItems(const QJsonObject &msg, const QString &entryId,
                                       qint64 entryOffset, bool lazy,
                                       QVector<HistoryItemPtr> &items)
{
    appendMessageItemsFromMsg(msg, entryId, entryOffset, lazy, items);
}


namespace {

QString truncatePreview(const QString &text)
{
    QString line = text.simplified();
    if (line.size() > 80)
        line = line.left(80) + QStringLiteral("…");
    return line;
}

QJsonObject readEntries(const QString &path, QHash<QString, QJsonObject> *entries,
                        QStringList *order, QString *lastId)
{
    QJsonObject header;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return header;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine();
        if (line.trimmed().isEmpty())
            continue;
        QJsonParseError err;
        const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject())
            continue;
        const QJsonObject obj = doc.object();
        const QString type = obj.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("session")) {
            header = obj;
            continue;
        }
        const QString id = obj.value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            continue;
        entries->insert(id, obj);
        order->append(id);
        if (lastId)
            *lastId = id;
    }
    return header;
}

QStringList buildChain(const QHash<QString, QJsonObject> &entries, const QString &leafId)
{
    QStringList rev;
    QSet<QString> seen;
    QString cur = leafId;
    while (!cur.isEmpty() && entries.contains(cur) && !seen.contains(cur)) {
        seen.insert(cur);
        const QJsonObject obj = entries.value(cur);
        rev.append(cur);
        cur = obj.value(QStringLiteral("parentId")).toString();
    }
    std::reverse(rev.begin(), rev.end());
    return rev;
}

QVector<HistoryItemPtr> itemsForChain(
    const QHash<QString, QJsonObject> &entries, const QStringList &chain,
    QString *previewOut = nullptr, int *messageCount = nullptr)
{
    QVector<HistoryItemPtr> items;
    QString preview;
    int count = 0;
    for (const QString &id : chain) {
        const QJsonObject entry = entries.value(id);
        if (entry.value(QStringLiteral("type")).toString() != QLatin1String("message"))
            continue;
        const QJsonObject msg = entry.value(QStringLiteral("message")).toObject();
        if (msg.isEmpty())
            continue;
        QVector<HistoryItemPtr> lineItems;
        appendMessageItemsFromMsg(msg, id, -1, false, lineItems);
        for (auto &it : lineItems) {
            if (it && it->kind == HistoryKind::User && !it->text.trimmed().isEmpty())
                preview = truncatePreview(it->text);
            items.push_back(std::move(it));
            ++count;
        }
    }
    if (previewOut)
        *previewOut = preview;
    if (messageCount)
        *messageCount = count;
    return items;
}

} // namespace

QString SessionHistory::activeLeafId(const QString &path)
{
    QHash<QString, QJsonObject> entries;
    QStringList order;
    QString lastId;
    readEntries(path, &entries, &order, &lastId);
    return lastId;
}

QVector<BranchInfo> SessionHistory::branches(const QString &path)
{
    QHash<QString, QJsonObject> entries;
    QStringList order;
    QString lastId;
    readEntries(path, &entries, &order, &lastId);
    QSet<QString> parents;
    for (auto it = entries.constBegin(); it != entries.constEnd(); ++it) {
        const QString parent = it.value().value(QStringLiteral("parentId")).toString();
        if (!parent.isEmpty())
            parents.insert(parent);
    }
    QVector<BranchInfo> result;
    for (const QString &id : order) {
        if (parents.contains(id))
            continue;
        const QStringList chain = buildChain(entries, id);
        if (chain.isEmpty())
            continue;
        BranchInfo info;
        info.leafId = id;
        info.active = (id == lastId);
        itemsForChain(entries, chain, &info.preview, &info.messageCount);
        if (info.messageCount <= 0)
            continue;
        if (info.preview.isEmpty()) {
            // Use the last assistant text if the branch has no user message.
            const auto items = itemsForChain(entries, chain);
            for (int i = items.size() - 1; i >= 0; --i) {
                if (items.at(i) && !items.at(i)->text.trimmed().isEmpty()) {
                    info.preview = truncatePreview(items.at(i)->text);
                    break;
                }
            }
        }
        result.push_back(info);
    }
    std::sort(result.begin(), result.end(), [](const BranchInfo &a, const BranchInfo &b) {
        if (a.active != b.active)
            return a.active;
        return a.leafId < b.leafId;
    });
    return result;
}

QVector<HistoryItemPtr> SessionHistory::branchItems(const QString &path,
                                                                   const QString &leafId)
{
    QHash<QString, QJsonObject> entries;
    QStringList order;
    QString lastId;
    readEntries(path, &entries, &order, &lastId);
    const QString selected = leafId.isEmpty() ? lastId : leafId;
    if (!entries.contains(selected))
        return {};
    const QStringList chain = buildChain(entries, selected);
    return itemsForChain(entries, chain);
}

void HistoryCursor::processEntryLine(const QJsonObject &root, qint64 lineStart,
                                     QVector<HistoryItemPtr> &revItems,
                                     bool lazy)
{
    const QString id = root.value(QStringLiteral("id")).toString();
    if (id.isEmpty() || id != m_expectedId)
        return;
    QVector<HistoryItemPtr> lineItems;
    const QString type = root.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("message")) {
        const QJsonObject msg = root.value(QStringLiteral("message")).toObject();
        if (!msg.isEmpty())
            appendMessageItems(msg, id, lineStart, lazy, lineItems);
    }
    std::reverse(lineItems.begin(), lineItems.end());
    for (auto &it : lineItems)
        revItems.push_back(std::move(it));
    m_expectedId = root.value(QStringLiteral("parentId")).toString();
    if (m_expectedId.isEmpty())
        m_eof = true;
}

QVector<HistoryItemPtr> HistoryCursor::load(int maxItems, bool lazy)
{
    QVector<HistoryItemPtr> rev;
    if (!m_valid || maxItems <= 0)
        return rev;
    while (!m_eof && m_pos > 0 && rev.size() < maxItems) {
        QByteArray line;
        qint64 lineStart = -1;
        if (!readPrevLine(&line, &lineStart)) {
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
            processEntryLine(root, lineStart, rev, lazy);
    }
    std::reverse(rev.begin(), rev.end());
    return rev;
}

namespace {

bool readLazyMessage(const LazyRef &ref, QJsonObject *messageOut)
{
    if (!ref.pending || ref.path.isEmpty() || ref.offset < 0)
        return false;
    QFile f(ref.path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    if (!f.seek(ref.offset))
        return false;
    const QByteArray line = f.readLine();
    if (line.trimmed().isEmpty())
        return false;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return false;
    const QJsonObject root = doc.object();
    if (!ref.entryId.isEmpty() &&
        root.value(QStringLiteral("id")).toString() != ref.entryId)
        return false;
    const QJsonObject msg = root.value(QStringLiteral("message")).toObject();
    if (msg.isEmpty())
        return false;
    if (messageOut)
        *messageOut = msg;
    return true;
}

QString extractTextContent(const QJsonObject &msg, bool *hasImageOut = nullptr)
{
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
    if (hasImageOut)
        *hasImageOut = hasImage;
    return text;
}

} // namespace

void hydrateMessageText(const ChatMessagePtr &msg)
{
    if (!msg)
        return;
    if (msg->role == MsgRole::Tool || !msg->lazyText.pending)
        return;
    QJsonObject message;
    if (!readLazyMessage(msg->lazyText, &message)) {
        msg->lazyText.pending = false;
        return;
    }
    bool hasImage = false;
    QString text = extractTextContent(message, &hasImage);
    if (hasImage)
        text.prepend(T("[图片] ", "[Image] "));
    msg->text = text;
    msg->hasImage = hasImage;
    msg->textLength = text.size();
    msg->lazyText.pending = false;
}

void hydrateMessageThinking(const ChatMessagePtr &msg)
{
    if (!msg)
        return;
    if (msg->role != MsgRole::Assistant || !msg->lazyThinking.pending)
        return;
    QJsonObject message;
    if (!readLazyMessage(msg->lazyThinking, &message)) {
        msg->lazyThinking.pending = false;
        return;
    }
    QString text;
    QString thinking;
    SessionState::extractMessageContent(message, &text, &thinking);
    msg->thinking = thinking;
    msg->thinkingLength = thinking.size();
    msg->lazyThinking.pending = false;
}

void hydrateToolCall(const ChatMessagePtr &msg)
{
    if (!msg || !msg->lazyToolCall.pending)
        return;
    QJsonObject message;
    if (!readLazyMessage(msg->lazyToolCall, &message)) {
        msg->lazyToolCall.pending = false;
        return;
    }
    const QJsonArray arr = message.value(QStringLiteral("content")).toArray();
    QString body;
    if (msg->lazyToolCall.subIndex >= 0 && msg->lazyToolCall.subIndex < arr.size()) {
        const QJsonObject block = arr.at(msg->lazyToolCall.subIndex).toObject();
        if (block.value(QStringLiteral("type")).toString() == QLatin1String("toolCall"))
            body = formatToolArguments(block.value(QStringLiteral("arguments")));
    } else {
        // Standalone call item stored at entry level.
        body = formatToolArguments(message);
    }
    msg->toolCallBody = body;
    msg->toolCallLength = body.size();
    msg->lazyToolCall.pending = false;
}

void hydrateToolResult(const ChatMessagePtr &msg)
{
    if (!msg || !msg->lazyToolResult.pending)
        return;
    QJsonObject message;
    if (!readLazyMessage(msg->lazyToolResult, &message)) {
        msg->lazyToolResult.pending = false;
        return;
    }
    bool hasImage = false;
    QString text = extractTextContent(message, &hasImage);
    if (hasImage)
        text.prepend(T("[图片] ", "[Image] "));
    msg->toolResultBody = text;
    msg->toolResultLength = text.size();
    msg->lazyToolResult.pending = false;
}

void hydrateMessageAll(const ChatMessagePtr &msg)
{
    if (!msg)
        return;
    hydrateMessageText(msg);
    hydrateMessageThinking(msg);
    hydrateToolCall(msg);
    hydrateToolResult(msg);
}

void releaseLazyThinking(const ChatMessagePtr &msg)
{
    if (!msg)
        return;
    if (msg->lazyThinking.offset >= 0 && !msg->lazyThinking.pending) {
        msg->thinking.clear();
        msg->lazyThinking.pending = true;
    }
}

void releaseLazyTool(const ChatMessagePtr &msg)
{
    if (!msg)
        return;
    if (msg->lazyToolCall.offset >= 0 && !msg->lazyToolCall.pending) {
        msg->toolCallBody.clear();
        msg->lazyToolCall.pending = true;
    }
    if (msg->lazyToolResult.offset >= 0 && !msg->lazyToolResult.pending) {
        msg->toolResultBody.clear();
        msg->lazyToolResult.pending = true;
    }
}


} // namespace ada
