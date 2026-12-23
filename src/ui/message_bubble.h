#pragma once

#include "core/chat_model.h"

#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QWidget>

class QPaintEvent;
class QPoint;
class QToolButton;
class QVBoxLayout;

namespace ada {

class MessageBubble : public QWidget {
    Q_OBJECT
public:
    explicit MessageBubble(QWidget *parent = nullptr);

    void setMessage(const ChatMessagePtr &msg);
    ChatMessagePtr message() const { return m_msg; }
    void retranslate();
    int preferredHeightForWidth(int width);

    // Context-menu helpers (also used by tests).
    QString selectedText() const;
    bool hasSelectedText() const;
    QString fullTextForCopy();

protected:
    void paintEvent(QPaintEvent *event) override;

signals:
    void heightChanged();
    void exportSessionRequested();
    void copySessionMarkdownRequested();

private slots:
    void onThinkToggled(bool checked);
    void onToolToggled(bool checked);

private:
    void applyMessage();
    void ensureThinkLabel();
    void clearThinkLabel();
    void ensureToolBodyLabel();
    void clearToolBodyLabel();
    void ensureThinkMoreButton();
    void clearThinkMoreButton();
    void ensureToolMoreButton();
    void clearToolMoreButton();
    void showContextMenu(QWidget *origin, QLabel *label, const QPoint &globalPos);

    QString mergedToolText(bool sanitize) const;
    int toolTotalChars() const;

    ChatMessagePtr m_msg;
    QVBoxLayout *m_layout = nullptr;
    QLabel *m_roleLabel = nullptr;
    QLabel *m_contentLabel = nullptr;
    QToolButton *m_thinkToggle = nullptr;
    QPointer<QLabel> m_thinkLabel;
    QPointer<QToolButton> m_thinkMore;
    QToolButton *m_toolToggle = nullptr;
    QPointer<QLabel> m_toolBodyLabel;
    QPointer<QToolButton> m_toolMore;
    QString m_lastContent;
    Qt::TextFormat m_lastFormat = Qt::PlainText;
};

} // namespace ada
