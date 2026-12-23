#pragma once

#include "core/chat_model.h"

#include <QLabel>
#include <QPushButton>
#include <QWidget>

class QToolButton;

namespace ada {

class MessageBubble : public QWidget {
    Q_OBJECT
public:
    explicit MessageBubble(QWidget *parent = nullptr);

    void setMessage(const ChatMessagePtr &msg);
    ChatMessagePtr message() const { return m_msg; }
    int preferredHeightForWidth(int width);

signals:
    void heightChanged();

private slots:
    void onThinkToggled(bool checked);
    void onToolToggled(bool checked);

private:
    void applyMessage();
    void updateToggleVisibility();

    ChatMessagePtr m_msg;
    QLabel *m_roleLabel = nullptr;
    QLabel *m_contentLabel = nullptr;
    QToolButton *m_thinkToggle = nullptr;
    QLabel *m_thinkLabel = nullptr;
    QToolButton *m_toolToggle = nullptr;
    QLabel *m_toolBodyLabel = nullptr;
    QString m_lastContent;
    Qt::TextFormat m_lastFormat = Qt::PlainText;
};

} // namespace ada
