#pragma once

#include "markdown.h"

#include <QObject>
#include <QString>
#include <QVector>

#include <memory>

namespace ada {

enum class MsgRole { User, Assistant, Tool, System };

struct LazyRef {
    QString path;
    qint64 offset = -1;
    QString entryId;
    int subIndex = -1;
    bool pending = false;
};

struct ChatMessage {
    quint64 id = 0;
    MsgRole role = MsgRole::Assistant;
    QString text;
    QString thinking;

    // A tool card merges a tool call and its matching result (by toolCallId).
    QString toolCallId;
    QString toolName;
    QString toolCallBody;
    QString toolResultBody;
    qint64 toolDurationMs = -1;
    bool toolHasCall = false;
    bool toolHasResult = false;
    bool toolError = false;

    bool streaming = false;
    bool hasImage = false;
    bool thinkingExpanded = false;
    bool toolExpanded = false;
    bool thinkingShowAll = false;
    bool toolShowAll = false;

    // Lengths known while the full content is still folded/lazy.
    int textLength = 0;
    int thinkingLength = 0;
    int toolCallLength = 0;
    int toolResultLength = 0;

    // Lazy content references into the session JSONL file.
    LazyRef lazyText;
    LazyRef lazyThinking;
    LazyRef lazyToolCall;
    LazyRef lazyToolResult;

    // Per-message incremental markdown cache; survives virtual-list recycling.
    std::shared_ptr<IncrementalMarkdown> markdown;
};

using ChatMessagePtr = std::shared_ptr<ChatMessage>;

class ChatList : public QObject {
    Q_OBJECT
public:
    explicit ChatList(QObject *parent = nullptr);

    int size() const { return m_messages.size(); }
    ChatMessagePtr at(int index) const;
    const QVector<ChatMessagePtr> &messages() const { return m_messages; }

    ChatMessagePtr append(ChatMessagePtr msg);
    void appendBatch(const QVector<ChatMessagePtr> &msgs);
    void prepend(const QVector<ChatMessagePtr> &msgs);
    void clear();
    int indexOf(const ChatMessagePtr &msg) const;
    bool remove(const ChatMessagePtr &msg);
    void notifyUpdated(const ChatMessagePtr &msg);

signals:
    void aboutToPrepend(int count);
    void messageAppended(int row);
    void messagesAppended(int firstRow, int count);
    void messagesPrepended(int count);
    void messageUpdated(int row);
    void messageRemoved(int row);
    void modelCleared();

private:
    QVector<ChatMessagePtr> m_messages;
    quint64 m_nextId = 1;
};

} // namespace ada
