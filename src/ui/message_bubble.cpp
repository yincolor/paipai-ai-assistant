#include "message_bubble.h"

#include "core/markdown.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QFont>
#include <QLayout>
#include <QMenu>
#include <QSignalBlocker>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

namespace ada {

MessageBubble::MessageBubble(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 4, 6, 4);
    layout->setSpacing(3);

    m_roleLabel = new QLabel(this);
    QFont roleFont = m_roleLabel->font();
    roleFont.setBold(true);
    m_roleLabel->setFont(roleFont);
    layout->addWidget(m_roleLabel);

    m_thinkToggle = new QToolButton(this);
    m_thinkToggle->setCheckable(true);
    m_thinkToggle->setText(QStringLiteral("思考过程"));
    m_thinkToggle->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_thinkToggle->setAutoRaise(true);
    layout->addWidget(m_thinkToggle, 0, Qt::AlignLeft);

    m_thinkLabel = new QLabel(this);
    m_thinkLabel->setWordWrap(true);
    m_thinkLabel->setTextFormat(Qt::PlainText);
    m_thinkLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_thinkLabel->setVisible(false);
    layout->addWidget(m_thinkLabel);

    m_toolToggle = new QToolButton(this);
    m_toolToggle->setCheckable(true);
    m_toolToggle->setText(QStringLiteral("查看详情"));
    m_toolToggle->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_toolToggle->setAutoRaise(true);
    layout->addWidget(m_toolToggle, 0, Qt::AlignLeft);

    m_contentLabel = new QLabel(this);
    m_contentLabel->setWordWrap(true);
    m_contentLabel->setTextFormat(Qt::PlainText);
    m_contentLabel->setTextInteractionFlags(Qt::TextBrowserInteraction | Qt::TextSelectableByMouse);
    m_contentLabel->setOpenExternalLinks(false);
    m_contentLabel->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(m_contentLabel);

    m_toolBodyLabel = new QLabel(this);
    m_toolBodyLabel->setWordWrap(true);
    m_toolBodyLabel->setTextFormat(Qt::PlainText);
    m_toolBodyLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QFont mono(QStringLiteral("monospace"));
    mono.setStyleHint(QFont::Monospace);
    m_toolBodyLabel->setFont(mono);
    m_toolBodyLabel->setVisible(false);
    layout->addWidget(m_toolBodyLabel);

    connect(m_thinkToggle, &QToolButton::toggled, this, &MessageBubble::onThinkToggled);
    connect(m_toolToggle, &QToolButton::toggled, this, &MessageBubble::onToolToggled);
    connect(m_contentLabel, &QLabel::linkActivated, this, [](const QString &url) {
        QDesktopServices::openUrl(QUrl(url));
    });
    connect(m_contentLabel, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QMenu menu(this);
        QAction *all = menu.addAction(QStringLiteral("复制全文"));
        QAction *chosen = menu.exec(m_contentLabel->mapToGlobal(pos));
        if (chosen == all) {
            QString plain = m_contentLabel->text();
            if (m_lastFormat == Qt::RichText)
                plain = m_msg ? m_msg->text : plain;
            QApplication::clipboard()->setText(plain);
        }
    });
}

void MessageBubble::setMessage(const ChatMessagePtr &msg)
{
    m_msg = msg;
    if (!m_msg) {
        m_roleLabel->clear();
        m_contentLabel->clear();
        m_thinkLabel->clear();
        m_toolBodyLabel->clear();
        return;
    }

    {
        QSignalBlocker b1(m_thinkToggle);
        QSignalBlocker b2(m_toolToggle);
        m_thinkToggle->setChecked(m_msg->thinkingExpanded);
        m_toolToggle->setChecked(m_msg->toolExpanded);
    }
    applyMessage();
}

void MessageBubble::applyMessage()
{
    if (!m_msg)
        return;

    switch (m_msg->role) {
    case MsgRole::User:
        m_roleLabel->setText(QStringLiteral("你"));
        break;
    case MsgRole::Assistant:
        m_roleLabel->setText(m_msg->streaming ? QStringLiteral("PI（生成中…）") : QStringLiteral("PI"));
        break;
    case MsgRole::Tool:
        m_roleLabel->setText(QStringLiteral("工具"));
        break;
    case MsgRole::System:
        m_roleLabel->setText(QStringLiteral("系统"));
        break;
    }

    const bool isAssistant = m_msg->role == MsgRole::Assistant;
    const bool isTool = m_msg->role == MsgRole::Tool;
    const QString content = isTool ? m_msg->toolTitle : m_msg->text;
    const Qt::TextFormat format = isAssistant ? Qt::RichText : Qt::PlainText;

    if (isAssistant) {
        if (m_msg->cachedHtml.isEmpty() && !m_msg->text.isEmpty())
            m_msg->cachedHtml = markdownToHtml(m_msg->text);
        const QString html = m_msg->cachedHtml;
        if (m_lastFormat != format || m_lastContent != html) {
            m_contentLabel->setTextFormat(format);
            m_contentLabel->setText(html);
            m_lastContent = html;
            m_lastFormat = format;
        }
        m_contentLabel->setVisible(!html.isEmpty());
    } else {
        if (m_lastFormat != format || m_lastContent != content) {
            m_contentLabel->setTextFormat(format);
            m_contentLabel->setText(content);
            m_lastContent = content;
            m_lastFormat = format;
        }
        m_contentLabel->setVisible(!content.isEmpty());
    }

    const bool hasThinking = !m_msg->thinking.isEmpty();
    m_thinkToggle->setVisible(hasThinking);
    m_thinkToggle->setText(hasThinking
                               ? QStringLiteral("思考过程（%1 字）").arg(m_msg->thinking.size())
                               : QStringLiteral("思考过程"));
    if (hasThinking && m_msg->thinkingExpanded) {
        m_thinkLabel->setText(m_msg->thinking);
        m_thinkLabel->setVisible(true);
    } else {
        m_thinkLabel->clear();
        m_thinkLabel->setVisible(false);
    }

    const bool hasBody = isTool && !m_msg->toolBody.isEmpty();
    m_toolToggle->setVisible(hasBody);
    if (hasBody && m_msg->toolExpanded) {
        m_toolBodyLabel->setText(m_msg->toolBody);
        m_toolBodyLabel->setVisible(true);
    } else {
        m_toolBodyLabel->clear();
        m_toolBodyLabel->setVisible(false);
    }
}

void MessageBubble::onThinkToggled(bool checked)
{
    if (m_msg) {
        m_msg->thinkingExpanded = checked;
        applyMessage();
        emit heightChanged();
    }
}

void MessageBubble::onToolToggled(bool checked)
{
    if (m_msg) {
        m_msg->toolExpanded = checked;
        applyMessage();
        emit heightChanged();
    }
}

int MessageBubble::preferredHeightForWidth(int width)
{
    if (width < 80)
        width = 80;
    setFixedWidth(width);
    if (QLayout *lay = layout()) {
        lay->invalidate();
        lay->activate();
        const int h = lay->heightForWidth(width);
        if (h > 0)
            return h;
        return lay->sizeHint().height();
    }
    return sizeHint().height();
}

} // namespace ada
