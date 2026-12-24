#include "message_bubble.h"

#include "core/markdown.h"
#include "core/i18n.h"
#include "core/session_history.h"
#include "core/util.h"
#include "theme.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QFont>
#include <QLabel>
#include <QPainter>
#include <QPaintEvent>
#include <QLayout>
#include <QMenu>
#include <QSignalBlocker>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

namespace ada {
namespace {
const int kPreviewChars = 4096;

QString moreButtonText(int totalChars)
{
    return T("显示全部（共 %1 字）", "Show all (%1 chars)").arg(totalChars);
}

bool previewText(const QString &text, bool showAll, QString *shown)
{
    if (!showAll && text.size() > kPreviewChars) {
        *shown = text.left(kPreviewChars);
        return true;
    }
    *shown = text;
    return false;
}
}

MessageBubble::MessageBubble(QWidget *parent)
    : QWidget(parent)
{
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(6, 4, 6, 4);
    m_layout->setSpacing(3);

    setContextMenuPolicy(Qt::CustomContextMenu);

    m_roleLabel = new QLabel(this);
    QFont roleFont = m_roleLabel->font();
    roleFont.setBold(true);
    m_roleLabel->setFont(roleFont);
    m_roleLabel->setWordWrap(true);
    m_roleLabel->setContextMenuPolicy(Qt::CustomContextMenu);
    m_layout->addWidget(m_roleLabel);

    m_thinkToggle = new QToolButton(this);
    m_thinkToggle->setObjectName(QStringLiteral("thinkToggle"));
    m_thinkToggle->setCheckable(true);
    m_thinkToggle->setText(T("思考过程", "Thinking process"));
    m_thinkToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_thinkToggle->setArrowType(Qt::RightArrow);
    m_thinkToggle->setAutoRaise(true);
    m_thinkToggle->setIconSize(QSize(16, 16));
    m_thinkToggle->hide();
    m_layout->addWidget(m_thinkToggle, 0, Qt::AlignLeft);

    m_contentLabel = new QLabel(this);
    m_contentLabel->setObjectName(QStringLiteral("contentLabel"));
    m_contentLabel->setWordWrap(true);
    m_contentLabel->setTextFormat(Qt::PlainText);
    m_contentLabel->setTextInteractionFlags(Qt::TextBrowserInteraction | Qt::TextSelectableByMouse);
    m_contentLabel->setOpenExternalLinks(false);
    m_contentLabel->setContextMenuPolicy(Qt::CustomContextMenu);
    m_layout->addWidget(m_contentLabel);

    m_toolToggle = new QToolButton(this);
    m_toolToggle->setObjectName(QStringLiteral("toolToggle"));
    m_toolToggle->setCheckable(true);
    m_toolToggle->setText(T("查看详情", "View details"));
    m_toolToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_toolToggle->setArrowType(Qt::RightArrow);
    m_toolToggle->setAutoRaise(true);
    m_toolToggle->setIconSize(QSize(16, 16));
    m_toolToggle->hide();
    m_layout->addWidget(m_toolToggle, 0, Qt::AlignLeft);

    connect(m_thinkToggle, &QToolButton::toggled, this, &MessageBubble::onThinkToggled);
    connect(m_toolToggle, &QToolButton::toggled, this, &MessageBubble::onToolToggled);
    connect(m_contentLabel, &QLabel::linkActivated, this, [](const QString &url) {
        QDesktopServices::openUrl(QUrl(url));
    });
    connect(m_contentLabel, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        showContextMenu(m_contentLabel, m_contentLabel, m_contentLabel->mapToGlobal(pos));
    });
    connect(m_roleLabel, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        showContextMenu(m_roleLabel, nullptr, m_roleLabel->mapToGlobal(pos));
    });
    connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        showContextMenu(this, nullptr, mapToGlobal(pos));
    });
    connect(&themeManager(), &ThemeManager::themeChanged, this, [this]() { retranslate(); });
}

void MessageBubble::ensureThinkLabel()
{
    if (m_thinkLabel)
        return;
    auto *label = new QLabel(this);
    label->setObjectName(QStringLiteral("thinkBody"));
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(label, &QWidget::customContextMenuRequested, this, [this, label](const QPoint &pos) {
        showContextMenu(label, label, label->mapToGlobal(pos));
    });
    const int index = m_layout->indexOf(m_thinkToggle);
    m_layout->insertWidget(index >= 0 ? index + 1 : 0, label);
    m_thinkLabel = label;
}

void MessageBubble::clearThinkLabel()
{
    if (m_thinkLabel) {
        delete m_thinkLabel.data();
        m_thinkLabel = nullptr;
    }
}

void MessageBubble::ensureToolBodyLabel()
{
    if (m_toolBodyLabel)
        return;
    auto *label = new QLabel(this);
    label->setObjectName(QStringLiteral("toolBody"));
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setContextMenuPolicy(Qt::CustomContextMenu);
    QFont mono(QStringLiteral("monospace"));
    mono.setStyleHint(QFont::Monospace);
    label->setFont(mono);
    connect(label, &QWidget::customContextMenuRequested, this, [this, label](const QPoint &pos) {
        showContextMenu(label, label, label->mapToGlobal(pos));
    });
    const int index = m_layout->indexOf(m_toolToggle);
    m_layout->insertWidget(index >= 0 ? index + 1 : m_layout->count(), label);
    m_toolBodyLabel = label;
}

void MessageBubble::clearToolBodyLabel()
{
    if (m_toolBodyLabel) {
        delete m_toolBodyLabel.data();
        m_toolBodyLabel = nullptr;
    }
}

void MessageBubble::ensureThinkMoreButton()
{
    if (!m_thinkMore) {
        auto *btn = new QToolButton(this);
        btn->setObjectName(QStringLiteral("thinkMore"));
        btn->setAutoRaise(true);
        btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        btn->setIconSize(QSize(16, 16));
        btn->setIcon(themeIcon(QStringLiteral("chevrons-down")));
        connect(btn, &QToolButton::clicked, this, [this]() {
            if (!m_msg)
                return;
            m_msg->thinkingShowAll = true;
            applyMessage();
            emit heightChanged();
        });
        m_thinkMore = btn;
    }
    if (m_thinkLabel) {
        const int index = m_layout->indexOf(m_thinkLabel);
        if (index >= 0)
            m_layout->insertWidget(index + 1, m_thinkMore);
    }
}

void MessageBubble::clearThinkMoreButton()
{
    if (m_thinkMore)
        m_thinkMore->hide();
}

void MessageBubble::ensureToolMoreButton()
{
    if (!m_toolMore) {
        auto *btn = new QToolButton(this);
        btn->setObjectName(QStringLiteral("toolMore"));
        btn->setAutoRaise(true);
        btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        btn->setIconSize(QSize(16, 16));
        btn->setIcon(themeIcon(QStringLiteral("chevrons-down")));
        connect(btn, &QToolButton::clicked, this, [this]() {
            if (!m_msg)
                return;
            m_msg->toolShowAll = true;
            applyMessage();
            emit heightChanged();
        });
        m_toolMore = btn;
    }
    if (m_toolBodyLabel) {
        const int index = m_layout->indexOf(m_toolBodyLabel);
        if (index >= 0)
            m_layout->insertWidget(index + 1, m_toolMore);
    }
}

void MessageBubble::clearToolMoreButton()
{
    if (m_toolMore)
        m_toolMore->hide();
}

int MessageBubble::toolTotalChars() const
{
    if (!m_msg)
        return 0;
    const int callLen = !m_msg->toolCallBody.isEmpty()
                            ? m_msg->toolCallBody.size()
                            : m_msg->toolCallLength;
    const int resultLen = !m_msg->toolResultBody.isEmpty()
                              ? m_msg->toolResultBody.size()
                              : m_msg->toolResultLength;
    return callLen + resultLen;
}

QString MessageBubble::mergedToolText(bool sanitize) const
{
    if (!m_msg)
        return QString();
    QString call = m_msg->toolCallBody;
    QString result = m_msg->toolResultBody;
    if (sanitize) {
        call = sanitizeTerminalText(call);
        result = sanitizeTerminalText(result);
    }
    QString out;
    if (m_msg->toolHasCall) {
        out += T("调用:\n", "Call:\n");
        out += call;
    }
    if (m_msg->toolHasResult) {
        if (!out.isEmpty())
            out += QStringLiteral("\n\n");
        out += T("结果:\n", "Result:\n");
        out += result;
    }
    return out;
}

void MessageBubble::setMessage(const ChatMessagePtr &msg)
{
    const bool changed = (m_msg != msg);
    m_msg = msg;
    if (changed) {
        m_lastContent.clear();
        m_lastFormat = Qt::PlainText;
    }
    if (!m_msg) {
        m_roleLabel->clear();
        m_roleLabel->setStyleSheet(QString());
        m_contentLabel->clear();
        m_contentLabel->hide();
        clearThinkLabel();
        clearThinkMoreButton();
        clearToolBodyLabel();
        clearToolMoreButton();
        m_thinkToggle->hide();
        m_toolToggle->hide();
        update();
        return;
    }

    {
        QSignalBlocker b1(m_thinkToggle);
        QSignalBlocker b2(m_toolToggle);
        m_thinkToggle->setChecked(m_msg->thinkingExpanded);
        m_toolToggle->setChecked(m_msg->toolExpanded);
    }
    applyMessage();
    update();
}

void MessageBubble::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    if (!m_msg)
        return;

    const ThemeColors &colors = themeColors();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);

    const bool isUser = m_msg->role == MsgRole::User;
    if (isUser) {
        p.setBrush(colors.userBg);
        p.drawRoundedRect(QRectF(0.5, 0.5, width() - 1.0, height() - 1.0), 6.0, 6.0);
    }

    QColor accent;
    if (isUser) {
        accent = colors.userBar;
    } else if (m_msg->role == MsgRole::Assistant) {
        accent = colors.aiBar;
    } else if (m_msg->role == MsgRole::Tool) {
        accent = m_msg->toolError ? colors.errorColor : colors.toolBar;
    } else {
        accent = colors.systemBar;
    }
    if (!accent.isValid())
        accent = QColor(120, 120, 120);

    const qreal barWidth = 3.0;
    const qreal margin = 2.0;
    const QRectF bar(1.0, margin, barWidth,
                     qMax<qreal>(0.0, height() - 2.0 * margin));
    p.setBrush(accent);
    p.drawRoundedRect(bar, 1.5, 1.5);
}

void MessageBubble::applyMessage()
{
    if (!m_msg)
        return;

    const bool isAssistant = m_msg->role == MsgRole::Assistant;
    const bool isTool = m_msg->role == MsgRole::Tool;

    const ThemeColors &colors = themeColors();
    m_roleLabel->setStyleSheet(QString());
    m_contentLabel->setStyleSheet(QString());
    m_toolToggle->setStyleSheet(QString());
    m_thinkToggle->setIcon(themeIcon(QStringLiteral("thinking")));
    m_toolToggle->setIcon(themeIcon(QStringLiteral("tool")));
    if (m_thinkMore)
        m_thinkMore->setIcon(themeIcon(QStringLiteral("chevrons-down")));
    if (m_toolMore)
        m_toolMore->setIcon(themeIcon(QStringLiteral("chevrons-down")));
    if (m_msg->role == MsgRole::User) {
        const QString color = colors.userText.name();
        m_roleLabel->setStyleSheet(QStringLiteral("color: %1;").arg(color));
        m_contentLabel->setStyleSheet(QStringLiteral("color: %1;").arg(color));
    }

    if (isTool) {
        QString header = m_msg->toolHasCall ? T("工具调用", "Tool call")
                                            : T("工具结果", "Tool result");
        const QString status = !m_msg->toolHasResult
                                   ? T("执行中", "running")
                                   : (m_msg->toolError ? T("失败", "failed")
                                                       : T("已完成", "done"));
        header += QStringLiteral(" (%1)").arg(status);
        if (m_msg->toolHasResult && m_msg->toolDurationMs >= 0)
            header += QStringLiteral(" %1ms").arg(m_msg->toolDurationMs);
        const int chars = toolTotalChars();
        if (chars > 0)
            header += T(" (%1字)", " (%1 chars)").arg(chars);
        m_roleLabel->setText(header);
        if (m_msg->toolError) {
            const QString color = colors.errorColor.name();
            m_roleLabel->setStyleSheet(QStringLiteral("color: %1;").arg(color));
            m_toolToggle->setStyleSheet(QStringLiteral("color: %1;").arg(color));
        }
        m_contentLabel->hide();
        m_lastContent.clear();
        m_lastFormat = Qt::PlainText;
    } else {
        switch (m_msg->role) {
        case MsgRole::User:
            m_roleLabel->setText(T("你", "You"));
            break;
        case MsgRole::Assistant:
            m_roleLabel->setText(m_msg->streaming ? T("PI（生成中…）", "PI (generating…)") : QStringLiteral("PI"));
            break;
        case MsgRole::System:
            m_roleLabel->setText(T("系统", "System"));
            break;
        case MsgRole::Tool:
            break;
        }
        hydrateMessageText(m_msg);
        const QString content = m_msg->text;
        const Qt::TextFormat format = isAssistant ? Qt::RichText : Qt::PlainText;

        if (isAssistant) {
            if (!m_msg->markdown)
                m_msg->markdown = std::make_shared<IncrementalMarkdown>();
            const QString html = m_msg->markdown->update(m_msg->text);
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
    }

    const int thinkLen = !m_msg->thinking.isEmpty()
                             ? m_msg->thinking.size()
                             : m_msg->thinkingLength;
    const bool hasThinking = thinkLen > 0;
    m_thinkToggle->setVisible(hasThinking);
    m_thinkToggle->setArrowType(Qt::NoArrow);
    const QString thinkArrow = m_msg->thinkingExpanded ? QStringLiteral(" ▾") : QStringLiteral(" ▸");
    m_thinkToggle->setText((hasThinking
                                ? T("思考过程（%1 字）", "Thinking (%1 chars)").arg(thinkLen)
                                : T("思考过程", "Thinking process")) + thinkArrow);
    if (hasThinking && m_msg->thinkingExpanded) {
        hydrateMessageThinking(m_msg);
        const QString full = sanitizeTerminalText(m_msg->thinking);
        QString shown;
        const bool truncated = previewText(full, m_msg->thinkingShowAll, &shown);
        ensureThinkLabel();
        m_thinkLabel->setText(shown);
        m_thinkLabel->show();
        if (truncated) {
            ensureThinkMoreButton();
            m_thinkMore->setText(moreButtonText(full.size()));
            m_thinkMore->show();
        } else {
            clearThinkMoreButton();
        }
    } else {
        clearThinkLabel();
        clearThinkMoreButton();
    }

    const bool hasBody = isTool && (toolTotalChars() > 0);
    m_toolToggle->setVisible(hasBody);
    m_toolToggle->setArrowType(Qt::NoArrow);
    const QString toolArrow = m_msg->toolExpanded ? QStringLiteral(" ▾") : QStringLiteral(" ▸");
    m_toolToggle->setText((hasBody
                               ? T("查看详情 (%1字)", "View details (%1 chars)").arg(toolTotalChars())
                               : T("查看详情", "View details")) + toolArrow);
    if (hasBody && m_msg->toolExpanded) {
        hydrateToolCall(m_msg);
        hydrateToolResult(m_msg);
        const QString full = mergedToolText(true);
        QString shown;
        const bool truncated = previewText(full, m_msg->toolShowAll, &shown);
        ensureToolBodyLabel();
        m_toolBodyLabel->setText(shown);
        m_toolBodyLabel->show();
        if (truncated) {
            ensureToolMoreButton();
            m_toolMore->setText(moreButtonText(full.size()));
            m_toolMore->show();
        } else {
            clearToolMoreButton();
        }
    } else {
        clearToolBodyLabel();
        clearToolMoreButton();
    }
}

QString MessageBubble::selectedText() const
{
    if (m_contentLabel && m_contentLabel->hasSelectedText())
        return m_contentLabel->selectedText();
    if (m_thinkLabel && m_thinkLabel->hasSelectedText())
        return m_thinkLabel->selectedText();
    if (m_toolBodyLabel && m_toolBodyLabel->hasSelectedText())
        return m_toolBodyLabel->selectedText();
    return QString();
}

bool MessageBubble::hasSelectedText() const
{
    return !selectedText().isEmpty();
}

QString MessageBubble::fullTextForCopy()
{
    if (!m_msg)
        return QString();
    if (m_msg->role == MsgRole::Tool) {
        hydrateToolCall(m_msg);
        hydrateToolResult(m_msg);
        return mergedToolText(false);
    }
    hydrateMessageText(m_msg);
    return m_msg->text;
}

void MessageBubble::showContextMenu(QWidget *origin, QLabel *label, const QPoint &globalPos)
{
    // Keep the stack-owned menu parentless: while exec() runs a nested event
    // loop, the bubble can be deleted by deleteLater() (e.g. when streaming
    // updates scroll it out of the visible range). If the menu were a child of
    // this bubble, QWidget::~QWidget would try to delete the stack object.
    QMenu menu;
    QString sel = label && label->hasSelectedText() ? label->selectedText() : QString();
    if (sel.isEmpty())
        sel = selectedText();
    QAction *selAct = menu.addAction(themeIcon(QStringLiteral("copy")), T("复制所选区域", "Copy selection"));
    selAct->setEnabled(!sel.isEmpty());
    QAction *allAct = menu.addAction(themeIcon(QStringLiteral("copy")), T("复制全文", "Copy all"));
    menu.addSeparator();
    QAction *copySessionAct = menu.addAction(themeIcon(QStringLiteral("copy")),
                                             T("复制当前会话为 Markdown", "Copy current session as Markdown"));
    QAction *exportSessionAct = menu.addAction(themeIcon(QStringLiteral("file")),
                                               T("导出当前会话为 Markdown…", "Export current session as Markdown…"));
    QPointer<MessageBubble> self(this);
    QAction *chosen = menu.exec(globalPos);
    if (!chosen)
        return;
    if (chosen == selAct) {
        if (!sel.isEmpty())
            QApplication::clipboard()->setText(sel);
        return;
    }
    if (!self)
        return;
    if (chosen == allAct) {
        QApplication::clipboard()->setText(fullTextForCopy());
    } else if (chosen == copySessionAct) {
        emit copySessionMarkdownRequested();
    } else if (chosen == exportSessionAct) {
        emit exportSessionRequested();
    }
    Q_UNUSED(origin);
}

void MessageBubble::retranslate()
{
    applyMessage();
    update();
}

void MessageBubble::onThinkToggled(bool checked)
{
    if (m_msg) {
        m_msg->thinkingExpanded = checked;
        if (!checked) {
            m_msg->thinkingShowAll = false;
            releaseLazyThinking(m_msg);
        }
        applyMessage();
        emit heightChanged();
    }
}

void MessageBubble::onToolToggled(bool checked)
{
    if (m_msg) {
        m_msg->toolExpanded = checked;
        if (!checked) {
            m_msg->toolShowAll = false;
            releaseLazyTool(m_msg);
        }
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
