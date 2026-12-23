#include "chat_model.h"

#include <algorithm>

namespace ada {

ChatList::ChatList(QObject *parent)
    : QObject(parent)
{
}

ChatMessagePtr ChatList::at(int index) const
{
    if (index < 0 || index >= m_messages.size())
        return nullptr;
    return m_messages.at(index);
}

ChatMessagePtr ChatList::append(ChatMessagePtr msg)
{
    if (!msg)
        msg = std::make_shared<ChatMessage>();
    if (msg->id == 0)
        msg->id = m_nextId++;
    m_messages.push_back(std::move(msg));
    emit messageAppended(m_messages.size() - 1);
    return m_messages.last();
}

void ChatList::appendBatch(const QVector<ChatMessagePtr> &msgs)
{
    if (msgs.isEmpty())
        return;
    const int first = m_messages.size();
    for (const auto &incoming : msgs) {
        ChatMessagePtr msg = incoming;
        if (!msg)
            msg = std::make_shared<ChatMessage>();
        if (msg->id == 0)
            msg->id = m_nextId++;
        m_messages.push_back(std::move(msg));
    }
    emit messagesAppended(first, msgs.size());
}

void ChatList::prepend(const QVector<ChatMessagePtr> &msgs)
{
    if (msgs.isEmpty())
        return;
    emit aboutToPrepend(msgs.size());
    QVector<ChatMessagePtr> ordered;
    ordered.reserve(msgs.size() + m_messages.size());
    for (auto &m : msgs) {
        if (!m)
            continue;
        if (m->id == 0)
            m->id = m_nextId++;
        ordered.push_back(m);
    }
    for (auto &m : m_messages)
        ordered.push_back(m);
    m_messages = ordered;
    emit messagesPrepended(msgs.size());
}

void ChatList::clear()
{
    m_messages.clear();
    emit modelCleared();
}

int ChatList::indexOf(const ChatMessagePtr &msg) const
{
    if (!msg)
        return -1;
    for (int i = 0; i < m_messages.size(); ++i) {
        if (m_messages.at(i) == msg)
            return i;
    }
    return -1;
}

bool ChatList::remove(const ChatMessagePtr &msg)
{
    const int row = indexOf(msg);
    if (row < 0)
        return false;
    m_messages.remove(row);
    emit messageRemoved(row);
    return true;
}

void ChatList::notifyUpdated(const ChatMessagePtr &msg)
{
    const int row = indexOf(msg);
    if (row >= 0)
        emit messageUpdated(row);
}

} // namespace ada
