#pragma once

#include <QObject>
#include <QString>
#include <QVector>

#include <memory>

namespace ada {

enum class MsgRole { User, Assistant, Tool, System };

struct ChatMessage {
    quint64 id = 0;
    MsgRole role = MsgRole::Assistant;
    QString text;
    QString thinking;
    QString toolTitle;
    QString toolBody;
    bool toolError = false;
    bool streaming = false;
    bool hasImage = false;
    bool thinkingExpanded = false;
    bool toolExpanded = false;
    QString cachedHtml;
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
    void prepend(const QVector<ChatMessagePtr> &msgs);
    void clear();
    int indexOf(const ChatMessagePtr &msg) const;
    bool remove(const ChatMessagePtr &msg);
    void notifyUpdated(const ChatMessagePtr &msg);

signals:
    void aboutToPrepend(int count);
    void messageAppended(int row);
    void messagesPrepended(int count);
    void messageUpdated(int row);
    void messageRemoved(int row);
    void modelCleared();

private:
    QVector<ChatMessagePtr> m_messages;
    quint64 m_nextId = 1;
};

} // namespace ada
