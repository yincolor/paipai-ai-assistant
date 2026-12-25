#include "chat_tab.h"
#include "core/app_log.h"
#include "core/i18n.h"

#include "clipboard_history.h"
#include "virtual_chat_view.h"

#include "core/session_store.h"
#include "core/util.h"
#include "theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QResizeEvent>
#include <QInputDialog>
#include <QDialog>
#include <QLineEdit>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QMimeData>
#include <QMenu>
#include <QMimeDatabase>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QStackedWidget>
#include <QProcess>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStandardPaths>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

namespace ada {
namespace {
class ElidedLabel : public QLabel {
public:
    explicit ElidedLabel(QWidget *parent = nullptr) : QLabel(parent) {}

    void setFullText(const QString &text)
    {
        m_fullText = text;
        setToolTip(text);
        setAccessibleName(text);
        updateElidedText();
    }

    QString fullText() const { return m_fullText; }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QLabel::resizeEvent(event);
        updateElidedText();
    }

    void changeEvent(QEvent *event) override
    {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange ||
            event->type() == QEvent::ApplicationFontChange ||
            event->type() == QEvent::StyleChange)
            updateElidedText();
    }

private:
    void updateElidedText()
    {
        const QString shown = m_fullText.isEmpty()
                                  ? QString()
                                  : fontMetrics().elidedText(m_fullText, Qt::ElideRight,
                                                             qMax(0, width()));
        if (QLabel::text() != shown)
            QLabel::setText(shown);
    }

    QString m_fullText;
};

const int kInitialHistoryItems = 30;
const int kOlderBatch = 30;
const int kMaxHistoryLoaded = 300;
const int kMaxChatBubbles = 350;

QStringList terminalWorkdirArgs(const QString &program, const QString &cwd)
{
    QString base = QFileInfo(program).fileName().toLower();
    const QString canon = QFileInfo(program).canonicalFilePath();
    if (!canon.isEmpty()) {
        const QString cbase = QFileInfo(canon).fileName().toLower();
        if (!cbase.isEmpty() && cbase != base)
            base = cbase;
    }
    if (base == QLatin1String("qterminal") || base == QLatin1String("konsole"))
        return {QStringLiteral("--workdir"), cwd};
    if (base == QLatin1String("gnome-terminal") || base == QLatin1String("xfce4-terminal") ||
        base == QLatin1String("lxterminal") || base == QLatin1String("terminator"))
        return {QStringLiteral("--working-directory=") + cwd};
    if (base == QLatin1String("kitty"))
        return {QStringLiteral("--directory"), cwd};
    if (base == QLatin1String("alacritty"))
        return {QStringLiteral("--working-directory"), cwd};
    if (base == QLatin1String("foot"))
        return {QStringLiteral("--working-directory=") + cwd};
    if (base == QLatin1String("wezterm"))
        return {QStringLiteral("start"), QStringLiteral("--cwd"), cwd};
    return {};
}
}

ChatTab::ChatTab(const AppConfig &config, const QString &sessionPath, QWidget *parent,
                 bool deferHistoryLoad, const QString &initialTitle)
    : QWidget(parent)
    , m_config(config)
    , m_state(std::make_unique<SessionState>())
    , m_sessionPath(sessionPath)
    , m_initialTitle(initialTitle)
{
    m_rpc = new PiRpc(this);
    m_list = new ChatList(this);
    m_foldMode = m_sessionPath.isEmpty() ? QStringLiteral("errors")
                                         : m_config.sessionFoldMode(m_sessionPath);
    m_streamTimer = new QTimer(this);
    m_streamTimer->setSingleShot(true);
    connect(m_streamTimer, &QTimer::timeout, this, &ChatTab::updateStreamMessage);
    buildUi();
    updateIcons();
    connect(&themeManager(), &ThemeManager::themeChanged, this, [this]() { retranslateUi(); });

    connect(m_list, &ChatList::messageAppended, this, [this](int) {
        if (m_list->size() > kMaxChatBubbles) {
            // Trim from the top; the virtual view only holds visible widgets.
            while (m_list->size() > kMaxChatBubbles) {
                const ChatMessagePtr first = m_list->at(0);
                for (auto it = m_toolCards.begin(); it != m_toolCards.end();) {
                    if (it.value() == first)
                        it = m_toolCards.erase(it);
                    else
                        ++it;
                }
                if (!m_list->remove(first))
                    break;
            }
        }
    });

    connect(m_rpc, &PiRpc::processExited, this, &ChatTab::onProcessExited);

    if (!m_sessionPath.isEmpty()) {
        if (deferHistoryLoad && QFileInfo::exists(m_sessionPath)) {
            setHistoryLoading(true);
            QTimer::singleShot(60, this, [this]() {
                if (m_closing)
                    return;
                if (m_history == nullptr && !m_loadingHistory)
                    beginDeferredHistoryLoad();
                else
                    setHistoryLoading(false);
            });
        } else {
            loadHistoryTail();
        }
    }
    refreshTitle();
    updateUi();
}

ChatTab::~ChatTab()
{
    m_closing = true;
    cancelPendingExtensionDialogs();
    if (m_rpc) {
        m_rpc->setEventCallback({});
        m_rpc->stop(200);
    }
}

void ChatTab::buildUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);

    auto *top = new QHBoxLayout();
    m_statusLabel = new QLabel(T("状态: 空闲", "Status: idle"), this);
    top->addWidget(m_statusLabel);
    m_modelCombo = new QComboBox(this);
    m_modelCombo->setMinimumWidth(220);
    m_modelCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_modelCombo->setToolTip(T("当前模型", "Current model"));
    top->addWidget(m_modelCombo);
    m_thinkingCombo = new QComboBox(this);
    m_thinkingCombo->setMinimumWidth(100);
    m_thinkingCombo->setToolTip(T("当前模型支持的思考等级", "Thinking levels supported by the current model"));
    top->addWidget(m_thinkingCombo);
    m_autoCompactCheck = new QCheckBox(T("自动压缩", "Auto compact"), this);
    m_autoCompactCheck->setChecked(true);
    m_autoCompactCheck->setToolTip(T("自动压缩上下文", "Auto-compact context"));
    top->addWidget(m_autoCompactCheck);
    m_autoRetryCheck = new QCheckBox(T("自动重试", "Auto retry"), this);
    m_autoRetryCheck->setChecked(true);
    m_autoRetryCheck->setToolTip(T("请求失败时自动重试", "Automatically retry failed requests"));
    top->addWidget(m_autoRetryCheck);
    m_collapseAllButton = new QPushButton(T("全部折叠", "Collapse all"), this);
    m_collapseAllButton->setToolTip(T("折叠所有工具调用与思考过程", "Collapse all tool calls and thinking sections"));
    top->addWidget(m_collapseAllButton);
    m_compactButton = new QPushButton(T("压缩", "Compact"), this);
    m_compactButton->setToolTip(T("手动压缩上下文", "Manually compact context"));
    top->addWidget(m_compactButton);
    m_abortButton = new QPushButton(T("中止", "Abort"), this);
    m_abortButton->setEnabled(false);
    top->addWidget(m_abortButton);
    root->addLayout(top);

    auto *meta = new QHBoxLayout();
    m_extensionStatusLabel = new ElidedLabel(this);
    m_extensionStatusLabel->setObjectName(QStringLiteral("extensionStatusLabel"));
    m_extensionStatusLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_extensionStatusLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_extensionStatusLabel->setMinimumWidth(0);
    m_extensionStatusLabel->hide();
    meta->addWidget(m_extensionStatusLabel, 1);
    m_statsLabel = new QLabel(this);
    m_statsLabel->setToolTip(T("会话 token / 成本统计", "Session token / cost stats"));
    meta->addWidget(m_statsLabel, 0, Qt::AlignRight);
    root->addLayout(meta);

    m_queueBar = new QWidget(this);
    auto *queueLayout = new QHBoxLayout(m_queueBar);
    queueLayout->setContentsMargins(0, 0, 0, 0);
    m_queueLabel = new QLabel(m_queueBar);
    m_queueLabel->setWordWrap(true);
    queueLayout->addWidget(m_queueLabel, 1);
    m_clearQueueButton = new QPushButton(T("清空队列", "Clear queue"), m_queueBar);
    queueLayout->addWidget(m_clearQueueButton);
    m_queueBar->hide();
    root->addWidget(m_queueBar);

    m_findBar = new QWidget(this);
    auto *findLayout = new QHBoxLayout(m_findBar);
    findLayout->setContentsMargins(0, 0, 0, 0);
    m_findEdit = new QLineEdit(m_findBar);
    m_findEdit->setPlaceholderText(T("在当前会话中查找…", "Find in this session…"));
    findLayout->addWidget(m_findEdit, 1);
    m_findLabel = new QLabel(m_findBar);
    findLayout->addWidget(m_findLabel);
    m_findPrevButton = new QPushButton(T("上一个", "Previous"), m_findBar);
    m_findNextButton = new QPushButton(T("下一个", "Next"), m_findBar);
    m_findCloseButton = new QPushButton(T("关闭", "Close"), m_findBar);
    findLayout->addWidget(m_findPrevButton);
    findLayout->addWidget(m_findNextButton);
    findLayout->addWidget(m_findCloseButton);
    m_findBar->hide();

    m_chat = new VirtualChatView(m_list, this);
    m_chatStack = new QStackedWidget(this);
    m_chatStack->addWidget(m_chat);
    m_loadingPage = new QWidget(m_chatStack);
    auto *loadingLayout = new QVBoxLayout(m_loadingPage);
    m_loadingLabel = new QLabel(T("正在加载会话…", "Loading session…"), m_loadingPage);
    m_loadingLabel->setObjectName(QStringLiteral("historyLoadingLabel"));
    m_loadingLabel->setAlignment(Qt::AlignCenter);
    QFont loadingFont = m_loadingLabel->font();
    loadingFont.setPointSize(loadingFont.pointSize() + 2);
    m_loadingLabel->setFont(loadingFont);
    loadingLayout->addStretch(1);
    loadingLayout->addWidget(m_loadingLabel);
    m_loadingProgress = new QProgressBar(m_loadingPage);
    m_loadingProgress->setRange(0, 0);
    m_loadingProgress->setTextVisible(false);
    m_loadingProgress->setFixedWidth(220);
    auto *loadingBarRow = new QHBoxLayout();
    loadingBarRow->addStretch(1);
    loadingBarRow->addWidget(m_loadingProgress);
    loadingBarRow->addStretch(1);
    loadingLayout->addLayout(loadingBarRow);
    loadingLayout->addStretch(1);
    m_chatStack->addWidget(m_loadingPage);
    m_chatStack->setCurrentWidget(m_chat);
    root->addWidget(m_chatStack, 1);
    connect(m_chat, &VirtualChatView::loadOlderRequested, this, &ChatTab::onLoadOlder);
    connect(m_chat, &VirtualChatView::exportSessionRequested, this, &ChatTab::exportMarkdownRequested);
    connect(m_chat, &VirtualChatView::copySessionMarkdownRequested, this, &ChatTab::copyMarkdownRequested);

    root->addWidget(m_findBar);

    m_attachBar = new QWidget(this);
    m_attachLayout = new QHBoxLayout(m_attachBar);
    m_attachLayout->setContentsMargins(0, 0, 0, 0);
    m_attachLayout->setSpacing(4);
    m_attachBar->hide();
    root->addWidget(m_attachBar);

    m_extensionWidgetBar = new QWidget(this);
    auto *extLayout = new QHBoxLayout(m_extensionWidgetBar);
    extLayout->setContentsMargins(4, 2, 4, 2);
    m_extensionWidgetLabel = new QLabel(m_extensionWidgetBar);
    m_extensionWidgetLabel->setWordWrap(true);
    m_extensionWidgetLabel->setTextFormat(Qt::PlainText);
    m_extensionWidgetLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    extLayout->addWidget(m_extensionWidgetLabel, 1);
    m_extensionWidgetBar->hide();
    root->addWidget(m_extensionWidgetBar);

    m_composerCard = new QFrame(this);
    m_composerCard->setObjectName(QStringLiteral("composerCard"));
    m_composerCard->setFrameShape(QFrame::NoFrame);
    auto *composerLayout = new QVBoxLayout(m_composerCard);
    composerLayout->setContentsMargins(10, 8, 10, 8);
    composerLayout->setSpacing(6);

    m_composer = new QPlainTextEdit(m_composerCard);
    m_composer->setObjectName(QStringLiteral("composerEdit"));
    m_composer->setFrameShape(QFrame::NoFrame);
    m_composer->setPlaceholderText(T("输入消息…（Enter 发送，Shift+Enter 换行）", "Type a message… (Enter to send, Shift+Enter for newline)"));
    m_composer->setFixedHeight(74);
    m_composer->setAcceptDrops(false);
    m_composer->viewport()->setAcceptDrops(false);
    m_composer->installEventFilter(this);
    composerLayout->addWidget(m_composer);

    auto *toolRow = new QHBoxLayout();
    toolRow->setContentsMargins(0, 0, 0, 0);
    toolRow->setSpacing(4);
    auto setupToolButton = [this](const QString &iconName, const QString &tip) {
        auto *btn = new QToolButton(m_composerCard);
        btn->setAutoRaise(true);
        btn->setToolButtonStyle(Qt::ToolButtonIconOnly);
        btn->setIconSize(QSize(18, 18));
        btn->setFixedSize(30, 30);
        btn->setToolTip(tip);
        btn->setAccessibleName(tip);
        btn->setAccessibleDescription(tip);
        btn->setObjectName(iconName);
        return btn;
    };
    m_imageButton = setupToolButton(QStringLiteral("imageButton"), T("添加图片", "Add image"));
    m_fileButton = setupToolButton(QStringLiteral("fileButton"), T("附加文件", "Attach file"));
    m_pasteButton = setupToolButton(QStringLiteral("pasteButton"), T("粘贴板", "Clipboard"));
    m_clearButton = setupToolButton(QStringLiteral("clearButton"), T("清空输入框内容", "Clear input"));
    m_findButton = setupToolButton(QStringLiteral("findButton"), T("在对话中查找..", "Find in conversation.."));
    m_terminalButton = setupToolButton(QStringLiteral("terminalButton"), T("打开终端", "Open terminal"));
    m_cwdButton = new QToolButton(m_composerCard);
    m_cwdButton->setObjectName(QStringLiteral("cwdButton"));
    m_cwdButton->setAutoRaise(true);
    m_cwdButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_cwdButton->setIconSize(QSize(16, 16));
    m_cwdButton->setFixedHeight(30);
    m_cwdButton->setMaximumWidth(320);
    m_cwdButton->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    m_cwdButton->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_cwdButton, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        const QString cwd = sessionWorkingDirectory();
        QMenu menu;
        QAction *copyAct = menu.addAction(T("复制工作目录路径", "Copy working directory path"));
        QAction *chosen = menu.exec(m_cwdButton->mapToGlobal(pos));
        if (chosen == copyAct)
            QApplication::clipboard()->setText(cwd);
    });
    toolRow->addWidget(m_imageButton);
    toolRow->addWidget(m_fileButton);
    toolRow->addWidget(m_pasteButton);
    toolRow->addWidget(m_clearButton);
    toolRow->addWidget(m_findButton);
    toolRow->addWidget(m_terminalButton);
    toolRow->addWidget(m_cwdButton);
    toolRow->addStretch(1);
    m_followUpButton = new QPushButton(T("排队", "Follow up"), m_composerCard);
    m_followUpButton->setToolTip(T("在当前任务结束后再发送（Follow up）", "Queue to send after the current run finishes (Follow up)"));
    m_followUpButton->hide();
    toolRow->addWidget(m_followUpButton);
    m_sendButton = new QPushButton(T("发送", "Send"), m_composerCard);
    m_sendButton->setMinimumWidth(76);
    m_sendButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    toolRow->addWidget(m_sendButton);
    composerLayout->addLayout(toolRow);
    root->addWidget(m_composerCard);

    connect(m_terminalButton, &QToolButton::clicked, this, &ChatTab::openTerminal);
    connect(m_cwdButton, &QToolButton::clicked, this, &ChatTab::onCwdButtonClicked);
    connect(m_sendButton, &QPushButton::clicked, this, &ChatTab::onSendClicked);
    connect(m_followUpButton, &QPushButton::clicked, this, &ChatTab::sendFollowUp);
    connect(m_collapseAllButton, &QPushButton::clicked, this, &ChatTab::collapseAll);
    connect(m_compactButton, &QPushButton::clicked, this, &ChatTab::compactContext);
    connect(m_clearQueueButton, &QPushButton::clicked, this, &ChatTab::clearQueuedMessages);
    connect(m_findButton, &QToolButton::clicked, this, &ChatTab::openFindBar);
    connect(m_findCloseButton, &QPushButton::clicked, this, [this]() {
        if (m_findBar)
            m_findBar->hide();
    });
    connect(m_findEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        findInChat(text);
    });
    connect(m_findEdit, &QLineEdit::returnPressed, this, &ChatTab::findNext);
    connect(m_findPrevButton, &QPushButton::clicked, this, &ChatTab::findPrevious);
    connect(m_findNextButton, &QPushButton::clicked, this, &ChatTab::findNext);
    auto *findShortcut = new QShortcut(QKeySequence::Find, this);
    findShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(findShortcut, &QShortcut::activated, this, &ChatTab::openFindBar);
    connect(m_abortButton, &QPushButton::clicked, this, &ChatTab::onAbortClicked);
    connect(m_modelCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ChatTab::onModelChanged);
    connect(m_thinkingCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ChatTab::onThinkingChanged);
    connect(m_autoCompactCheck, &QCheckBox::toggled,
            this, &ChatTab::onAutoCompactionToggled);
    connect(m_autoRetryCheck, &QCheckBox::toggled,
            this, &ChatTab::onAutoRetryToggled);
    connect(m_pasteButton, &QToolButton::clicked, this, [this]() { showPasteMenu(); });
    connect(m_imageButton, &QToolButton::clicked, this, [this]() {
        const QStringList files = QFileDialog::getOpenFileNames(
            this, T("选择图片", "Choose images"), QString(),
            T("图片 (*.png *.jpg *.jpeg *.webp *.gif)", "Images (*.png *.jpg *.jpeg *.webp *.gif)"));
        for (const QString &path : files) {
            QString err;
            if (!addAttachment(path, &err))
                QMessageBox::warning(this, T("附件", "Attachment"), err);
        }
    });
    connect(m_fileButton, &QToolButton::clicked, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(this, T("选择文件", "Choose file"));
        if (!path.isEmpty())
            addFileReference(path);
    });
    connect(m_clearButton, &QToolButton::clicked, this, [this]() {
        if (m_composer)
            m_composer->clear();
        clearAttachments();
    });
    setAcceptDrops(true);
}

bool ChatTab::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == m_composer && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        const Qt::KeyboardModifiers mods = ke->modifiers();
        if ((mods & Qt::ControlModifier) && ke->key() == Qt::Key_Up) {
            historyPrev();
            return true;
        }
        if ((mods & Qt::ControlModifier) && ke->key() == Qt::Key_Down) {
            historyNext();
            return true;
        }
        if ((mods & Qt::ControlModifier) && ke->key() == Qt::Key_L) {
            focusComposer();
            return true;
        }
        if (ke->key() == Qt::Key_Escape) {
            if (m_state && m_state->isRunning()) {
                abortAndClearQueue();
                return true;
            }
            if (m_findBar && m_findBar->isVisible()) {
                m_findBar->hide();
                return true;
            }
        }
        if (ke->key() == Qt::Key_Tab &&
            !(mods & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier))) {
            if (tryCompleteCommand())
                return true;
        }
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            if (!(mods & Qt::ShiftModifier)) {
                if ((mods & Qt::ControlModifier) && m_state && m_state->isRunning())
                    sendFollowUp();
                else
                    onSendClicked();
                return true;
            }
        }
    }
    if (event->type() == QEvent::DragEnter) {
        auto *de = static_cast<QDragEnterEvent *>(event);
        if (de->mimeData() && de->mimeData()->hasUrls()) {
            de->acceptProposedAction();
            return true;
        }
    }
    if (event->type() == QEvent::Drop) {
        auto *de = static_cast<QDropEvent *>(event);
        for (const QUrl &url : de->mimeData()->urls()) {
            if (url.isLocalFile())
                addFileReference(url.toLocalFile());
        }
        de->acceptProposedAction();
        return true;
    }
    return QWidget::eventFilter(obj, event);
}

void ChatTab::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData() && event->mimeData()->hasUrls())
        event->acceptProposedAction();
    else
        event->ignore();
}

void ChatTab::dropEvent(QDropEvent *event)
{
    if (!event->mimeData())
        return;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile())
            addFileReference(url.toLocalFile());
    }
    event->acceptProposedAction();
}

void ChatTab::addFileReference(const QString &path)
{
    QString err;
    QMimeDatabase db;
    const QString mime = db.mimeTypeForFile(path).name();
    if (Attachments::mimeAllowed(mime)) {
        if (!addAttachment(path, &err))
            appendSystemMessage(err.isEmpty() ? T("添加图片失败", "Failed to add image") : err, true);
        return;
    }
    insertComposerText(QStringLiteral("@") + path + QLatin1Char(' '));
}

void ChatTab::insertComposerText(const QString &text)
{
    if (!m_composer || text.isEmpty())
        return;
    QTextCursor cur = m_composer->textCursor();
    cur.insertText(text);
    m_composer->setTextCursor(cur);
    m_composer->setFocus();
}

bool ChatTab::addAttachment(const QString &path, QString *errorOut)
{
    if (m_attachments.size() >= 4) {
        if (errorOut)
            *errorOut = T("最多添加 4 张图片附件", "Up to 4 image attachments are allowed");
        return false;
    }
    Attachment att;
    QString err;
    if (!Attachments::load(path, &att, &err)) {
        if (errorOut)
            *errorOut = err;
        return false;
    }
    m_attachments.push_back(att);
    rebuildAttachmentChips();
    return true;
}

void ChatTab::removeAttachment(int index)
{
    if (index < 0 || index >= static_cast<int>(m_attachments.size()))
        return;
    m_attachments.erase(m_attachments.begin() + index);
    rebuildAttachmentChips();
}

void ChatTab::clearAttachments()
{
    if (m_attachments.empty())
        return;
    m_attachments.clear();
    rebuildAttachmentChips();
}

void ChatTab::rebuildAttachmentChips()
{
    if (!m_attachBar || !m_attachLayout)
        return;
    while (QLayoutItem *item = m_attachLayout->takeAt(0)) {
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }
    for (int i = 0; i < static_cast<int>(m_attachments.size()); ++i) {
        auto *chip = new QWidget(m_attachBar);
        auto *lay = new QHBoxLayout(chip);
        lay->setContentsMargins(4, 0, 2, 0);
        lay->setSpacing(2);
        auto *label = new QLabel(m_attachments[i].name, chip);
        label->setToolTip(m_attachments[i].path);
        auto *rm = new QToolButton(chip);
        rm->setIcon(themeIcon(QStringLiteral("close")));
        rm->setIconSize(QSize(12, 12));
        rm->setToolTip(T("移除", "Remove"));
        rm->setAutoRaise(true);
        connect(rm, &QToolButton::clicked, this, [this, i]() { removeAttachment(i); });
        lay->addWidget(label);
        lay->addWidget(rm);
        m_attachLayout->addWidget(chip);
    }
    m_attachLayout->addStretch(1);
    m_attachBar->setVisible(!m_attachments.empty());
}

void ChatTab::updateComposerStyle()
{
    if (!m_composerCard)
        return;
    const ThemeColors &c = themeColors();
    m_composerCard->setStyleSheet(QStringLiteral(
        "QFrame#composerCard { background-color: %1; border: 1px solid %2; border-radius: 0px; }"
        "QPlainTextEdit#composerEdit { background: transparent; border: none; }")
        .arg(c.base.name(), c.border.name()));
}

void ChatTab::updateIcons()
{
    updateComposerStyle();
    auto setButtonIcon = [](QAbstractButton *btn, const QString &name, int iconSize = 16) {
        if (!btn)
            return;
        btn->setIcon(themeIcon(name));
        btn->setIconSize(QSize(iconSize, iconSize));
    };
    setButtonIcon(m_collapseAllButton, QStringLiteral("chevrons-left"));
    setButtonIcon(m_compactButton, QStringLiteral("compact"));
    setButtonIcon(m_abortButton, QStringLiteral("stop"));
    setButtonIcon(m_sendButton, QStringLiteral("send"));
    setButtonIcon(m_followUpButton, QStringLiteral("chevrons-down"));
    setButtonIcon(m_clearQueueButton, QStringLiteral("delete"));
    setButtonIcon(m_findButton, QStringLiteral("search"), 18);
    setButtonIcon(m_findPrevButton, QStringLiteral("chevrons-left"));
    setButtonIcon(m_findNextButton, QStringLiteral("chevrons-right"));
    setButtonIcon(m_findCloseButton, QStringLiteral("close"));
    setButtonIcon(m_imageButton, QStringLiteral("image"), 18);
    setButtonIcon(m_fileButton, QStringLiteral("file"), 18);
    setButtonIcon(m_pasteButton, QStringLiteral("paste"), 18);
    setButtonIcon(m_clearButton, QStringLiteral("delete"), 18);
    setButtonIcon(m_terminalButton, QStringLiteral("terminal"), 18);
    setButtonIcon(m_cwdButton, QStringLiteral("folder"), 16);
}

void ChatTab::retranslateUi()
{
    updateIcons();
    if (m_loadingLabel)
        m_loadingLabel->setText(T("正在加载会话…", "Loading session…"));
    if (m_abortButton)
        m_abortButton->setText(T("中止", "Abort"));
    if (m_sendButton)
        m_sendButton->setText(T("发送", "Send"));
    if (m_modelCombo)
        m_modelCombo->setToolTip(T("当前模型", "Current model"));
    if (m_thinkingCombo)
        m_thinkingCombo->setToolTip(T("当前模型支持的思考等级",
                                     "Thinking levels supported by the current model"));
    if (m_autoCompactCheck) {
        m_autoCompactCheck->setText(T("自动压缩", "Auto compact"));
        m_autoCompactCheck->setToolTip(T("自动压缩上下文", "Auto-compact context"));
    }
    if (m_autoRetryCheck) {
        m_autoRetryCheck->setText(T("自动重试", "Auto retry"));
        m_autoRetryCheck->setToolTip(T("请求失败时自动重试",
                                       "Automatically retry failed requests"));
    }
    if (m_statsLabel)
        m_statsLabel->setToolTip(T("会话 token / 成本统计", "Session token / cost stats"));
    auto retranslateToolButton = [](QToolButton *btn, const QString &tip) {
        if (!btn)
            return;
        btn->setToolTip(tip);
        btn->setAccessibleName(tip);
        btn->setAccessibleDescription(tip);
    };
    retranslateToolButton(m_imageButton, T("添加图片", "Add image"));
    retranslateToolButton(m_fileButton, T("附加文件", "Attach file"));
    retranslateToolButton(m_pasteButton, T("粘贴板", "Clipboard"));
    retranslateToolButton(m_clearButton, T("清空输入框内容", "Clear input"));
    if (m_followUpButton) {
        m_followUpButton->setText(T("排队", "Follow up"));
        m_followUpButton->setToolTip(T("在当前任务结束后再发送（Follow up）", "Queue to send after the current run finishes (Follow up)"));
    }
    if (m_collapseAllButton) {
        m_collapseAllButton->setText(T("全部折叠", "Collapse all"));
        m_collapseAllButton->setToolTip(T("折叠所有工具调用与思考过程", "Collapse all tool calls and thinking sections"));
    }
    if (m_compactButton) {
        m_compactButton->setText(T("压缩", "Compact"));
        m_compactButton->setToolTip(T("手动压缩上下文", "Manually compact context"));
    }
    retranslateToolButton(m_findButton, T("在对话中查找..", "Find in conversation.."));
    retranslateToolButton(m_terminalButton, T("打开终端", "Open terminal"));
    updateCwdButton();
    if (m_clearQueueButton)
        m_clearQueueButton->setText(T("清空队列", "Clear queue"));
    if (m_findEdit)
        m_findEdit->setPlaceholderText(T("在当前会话中查找…", "Find in this session…"));
    if (m_findPrevButton)
        m_findPrevButton->setText(T("上一个", "Previous"));
    if (m_findNextButton)
        m_findNextButton->setText(T("下一个", "Next"));
    if (m_findCloseButton)
        m_findCloseButton->setText(T("关闭", "Close"));
    updateFindUi();
    updateQueueUi();
    if (m_composer)
        m_composer->setPlaceholderText(
            T("输入消息…（Enter 发送，Shift+Enter 换行）",
              "Type a message… (Enter to send, Shift+Enter for newline)"));
    if (m_list) {
        for (int i = 0; i < m_list->size(); ++i) {
            if (ChatMessagePtr msg = m_list->at(i)) {
                if (msg->markdown)
                    msg->markdown->reset();
            }
        }
    }
    if (m_chat) {
        m_chat->retranslateAll();
        m_chat->relayoutAll();
    }
    updateUi();
    m_title.clear();
    refreshTitle();
}

void ChatTab::focusComposer()
{
    if (m_composer)
        m_composer->setFocus();
}

void ChatTab::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange ||
        event->type() == QEvent::ApplicationFontChange) {
        updateCwdButton();
        updateExtensionStatusUi();
    }
}

void ChatTab::start()
{
    m_rpc->setEventCallback([this](const QJsonObject &obj) { onEvent(obj); });
    startPi(m_sessionPath);
}

void ChatTab::stop()
{
    m_closing = true;
    cancelPendingExtensionDialogs();
    if (m_rpc) {
        m_rpc->setEventCallback({});
        m_rpc->stop(300);
    }
}

void ChatTab::startPi(const QString &sessionPath)
{
    m_stateReady = false;
    QStringList parts = QProcess::splitCommand(m_config.piCommand.trimmed());
    if (parts.isEmpty())
        parts << QStringLiteral("pi");
    const QString program = parts.takeFirst();
    QStringList args = parts;
    args << QStringLiteral("--mode") << QStringLiteral("rpc");
    if (!m_forkSource.isEmpty()) {
        args << QStringLiteral("--fork") << m_forkSource;
    } else if (!sessionPath.isEmpty()) {
        args << QStringLiteral("--session") << sessionPath;
    }
    const QString cwd = sessionWorkingDirectory();

    QString err;
    if (!m_rpc->start(program, args, cwd, &err)) {
        logError(QStringLiteral("ChatTab 启动 pi 失败: program=%1 args=%2 cwd=%3 error=%4")
                     .arg(program, args.join(QLatin1Char(' ')), cwd, err));
        appendSystemMessage(T("启动 pi 失败: ", "Failed to start pi: ") + err, true);
        updateUi();
        return;
    }
    updateUi();
    requestState();
    requestModels();
    requestThinkingLevels();
    requestStats();
    requestCommands();
}

void ChatTab::requestState()
{
    m_rpc->request(QStringLiteral("get_state"), QJsonObject(), 10000,
                   [this](const PiRpc::Response &resp) {
        if (m_closing)
            return;
        if (!resp.success) {
            appendSystemMessage(T("get_state 失败: ", "get_state failed: ") + resp.error, true);
            if (m_hasPendingRename) {
                emit notifyMessage(T("重命名失败: 无法读取会话状态", "Rename failed: unable to read session state"),
                                   QStringLiteral("error"));
                m_hasPendingRename = false;
                m_pendingRename.clear();
            }
            updateUi();
            return;
        }
        const QJsonObject data = resp.data.toObject();
        m_state->updateFromStateData(data);
        const QString sf = m_state->sessionFile;
        if (!sf.isEmpty() && sf != m_sessionPath) {
            const bool firstPath = m_sessionPath.isEmpty();
            m_sessionPath = sf;
            emit sessionPathChanged(m_sessionPath);
            if (firstPath && QFileInfo::exists(m_sessionPath) &&
                m_history == nullptr && m_list->size() == 0) {
                loadHistoryTail();
            }
        }
        openForkState(data);
        m_stateReady = true;
        if (m_hasPendingRename) {
            const QString pending = m_pendingRename;
            m_hasPendingRename = false;
            m_pendingRename.clear();
            sendRenameRequest(pending);
        }
        syncToolbarControls();
        refreshTitle();
        updateUi();
        if (m_rpc && m_rpc->isRunning())
            requestStats();
    });
}

void ChatTab::updateUi()
{
    if (!m_state || !m_rpc)
        return;
    const bool running = m_state->isRunning();
    if (m_statusLabel) {
        if (m_state->compacting || m_compactPending)
            m_statusLabel->setText(T("状态: 压缩中", "Status: compacting"));
        else
            m_statusLabel->setText(running ? T("状态: 运行中", "Status: running") : T("状态: 空闲", "Status: idle"));
    }
    if (m_abortButton)
        m_abortButton->setEnabled(running && m_rpc->isRunning());
    if (m_sendButton) {
        m_sendButton->setText(running ? T("引导", "Steer") : T("发送", "Send"));
        m_sendButton->setToolTip(running ? T("在当前轮次后、下次模型调用前插入引导消息",
                                           "Insert a steering message after the current turn, before the next model call")
                                         : QString());
        m_sendButton->setEnabled(m_rpc->isRunning() && !m_sendPending);
    }
    if (m_followUpButton) {
        m_followUpButton->setVisible(running);
        m_followUpButton->setEnabled(running && m_rpc->isRunning());
    }
    if (m_compactButton)
        m_compactButton->setEnabled(m_rpc->isRunning() && !running && !m_compactPending &&
                                    !m_state->compacting);
    updateQueueUi();
    const bool alive = m_rpc->isRunning();
    if (m_modelCombo)
        m_modelCombo->setEnabled(alive);
    if (m_thinkingCombo)
        m_thinkingCombo->setEnabled(alive);
    if (m_autoCompactCheck)
        m_autoCompactCheck->setEnabled(alive);
    if (m_autoRetryCheck)
        m_autoRetryCheck->setEnabled(alive);
    updateExtensionStatusUi();
    updateCwdButton();
    if (m_runningNotified != running) {
        m_runningNotified = running;
        emit runningChanged(running);
    }
}

void ChatTab::refreshTitle()
{
    QString title = m_titleOverride;
    if (title.isEmpty() && !m_state->sessionName.isEmpty())
        title = m_state->sessionName;
    if (title.isEmpty() && !m_initialTitle.isEmpty())
        title = m_initialTitle;
    if (title.isEmpty() && !m_sessionPath.isEmpty()) {
        SessionInfo info;
        if (SessionStore::parseFileCached(m_sessionPath, &info))
            title = info.displayName();
    }
    if (title.isEmpty()) {
        for (int i = 0; i < m_list->size(); ++i) {
            ChatMessagePtr m = m_list->at(i);
            if (m && m->role == MsgRole::User)
                hydrateMessageText(m);
            if (m && m->role == MsgRole::User && !m->text.trimmed().isEmpty()) {
                QString line = m->text.simplified();
                if (line.size() > 40)
                    line = line.left(40) + QStringLiteral("…");
                title = line;
                break;
            }
        }
    }
    if (title.isEmpty())
        title = T("新会话", "New session");
    if (title != m_title) {
        m_title = title;
        emit titleChanged(m_title);
    }
}

void ChatTab::appendSystemMessage(const QString &text, bool error)
{
    if (error)
        logError(QStringLiteral("ChatTab: ") + text);
    auto msg = std::make_shared<ChatMessage>();
    msg->role = MsgRole::System;
    msg->text = error ? T("[错误] ", "[Error] ") + text : text;
    m_list->append(msg);
}

ChatMessagePtr ChatTab::convertHistoryItem(const HistoryItemPtr &item)
{
    auto msg = std::make_shared<ChatMessage>();
    if (!item) {
        msg->role = MsgRole::System;
        return msg;
    }
    auto lazyRef = [this, &item]() {
        LazyRef ref;
        ref.path = m_sessionPath;
        ref.offset = item->entryOffset;
        ref.entryId = item->entryId;
        ref.subIndex = item->subIndex;
        ref.pending = item->lazy && item->entryOffset >= 0;
        return ref;
    };
    switch (item->kind) {
    case HistoryKind::User:
        msg->role = MsgRole::User;
        msg->text = item->text;
        msg->hasImage = item->hasImage;
        msg->textLength = item->lazy ? item->textLength : item->text.size();
        if (item->lazy && item->entryOffset >= 0) {
            msg->lazyText = lazyRef();
            if (item->textLength > 0)
                msg->lazyText.pending = true;
        }
        break;
    case HistoryKind::Assistant:
        msg->role = MsgRole::Assistant;
        msg->text = item->text;
        msg->thinking = item->thinking;
        msg->textLength = item->lazy ? item->textLength : item->text.size();
        msg->thinkingLength = item->lazy ? item->thinkingLength : item->thinking.size();
        if (item->lazy && item->entryOffset >= 0) {
            msg->lazyText = lazyRef();
            msg->lazyText.pending = item->textLength > 0;
            msg->lazyThinking = lazyRef();
            msg->lazyThinking.pending = item->thinkingLength > 0;
        }
        break;
    case HistoryKind::Tool:
        msg->role = MsgRole::Tool;
        msg->toolName = item->toolTitle;
        msg->toolCallId = item->toolCallId;
        msg->toolDurationMs = item->toolDurationMs;
        if (item->toolPhase == ToolPhase::Run) {
            msg->toolHasCall = true;
            msg->toolCallBody = item->toolBody;
            msg->toolCallLength = item->lazy ? item->toolBodyLength : item->toolBody.size();
            if (item->lazy && item->entryOffset >= 0) {
                msg->lazyToolCall = lazyRef();
                msg->lazyToolCall.pending = true;
            }
            msg->toolExpanded = false;
        } else {
            msg->toolHasResult = true;
            msg->toolResultBody = item->toolBody;
            msg->toolResultLength = item->lazy ? item->toolBodyLength : item->toolBody.size();
            if (item->lazy && item->entryOffset >= 0) {
                msg->lazyToolResult = lazyRef();
                msg->lazyToolResult.pending = true;
            }
            msg->toolError = item->toolPhase == ToolPhase::ResultError;
            msg->toolExpanded = msg->toolError && expandErrorsByDefault();
        }
        break;
    }
    return msg;
}

void ChatTab::mergeToolCardData(const ChatMessagePtr &target, const ChatMessagePtr &source)
{
    if (!target || !source)
        return;
    if (source->toolHasCall) {
        target->toolHasCall = true;
        if (!source->toolName.isEmpty())
            target->toolName = source->toolName;
        target->toolCallBody = source->toolCallBody;
        target->toolCallLength = source->toolCallLength;
        target->lazyToolCall = source->lazyToolCall;
    }
    if (source->toolHasResult) {
        target->toolHasResult = true;
        if (!source->toolName.isEmpty())
            target->toolName = source->toolName;
        target->toolResultBody = source->toolResultBody;
        target->toolResultLength = source->toolResultLength;
        target->lazyToolResult = source->lazyToolResult;
        if (source->toolDurationMs >= 0)
            target->toolDurationMs = source->toolDurationMs;
        if (source->toolError) {
            target->toolError = true;
            if (expandErrorsByDefault())
                target->toolExpanded = true;
        }
    }
    if (!target->toolCallId.isEmpty() && source->toolCallId.isEmpty())
        ; // keep target id
}

ChatMessagePtr ChatTab::findPendingToolCard() const
{
    if (!m_list)
        return nullptr;
    for (int i = m_list->size() - 1; i >= 0; --i) {
        ChatMessagePtr msg = m_list->at(i);
        if (msg && msg->role == MsgRole::Tool && msg->toolHasCall && !msg->toolHasResult)
            return msg;
    }
    return nullptr;
}

ChatMessagePtr ChatTab::appendOrMergeToolMessage(const ChatMessagePtr &msg)
{
    if (!msg)
        return nullptr;
    if (!m_list)
        return msg;
    ChatMessagePtr target = msg;
    if (!msg->toolCallId.isEmpty()) {
        ChatMessagePtr existing = m_toolCards.value(msg->toolCallId);
        if (existing && m_list->indexOf(existing) < 0)
            existing.reset();
        if (existing) {
            mergeToolCardData(existing, msg);
            m_list->notifyUpdated(existing);
            return existing;
        }
        m_toolCards.insert(msg->toolCallId, msg);
    }
    m_list->append(target);
    return target;
}

void ChatTab::handleHistoryItems(const QVector<HistoryItemPtr> &items, bool prepend)
{
    if (!m_list || items.isEmpty())
        return;
    QVector<ChatMessagePtr> msgs;
    QVector<ChatMessagePtr> updatedExisting;
    QHash<QString, ChatMessagePtr> newMap;
    for (const auto &it : items) {
        ChatMessagePtr msg = convertHistoryItem(it);
        if (msg->role == MsgRole::Tool && !msg->toolCallId.isEmpty()) {
            ChatMessagePtr existing = m_toolCards.value(msg->toolCallId);
            if (existing && m_list->indexOf(existing) >= 0) {
                mergeToolCardData(existing, msg);
                updatedExisting.push_back(existing);
                continue;
            }
            ChatMessagePtr pending = newMap.value(msg->toolCallId);
            if (pending) {
                mergeToolCardData(pending, msg);
                continue;
            }
            newMap.insert(msg->toolCallId, msg);
            msgs.push_back(msg);
        } else {
            msgs.push_back(msg);
        }
    }
    if (prepend) {
        if (!msgs.isEmpty())
            m_list->prepend(msgs);
    } else {
        m_list->appendBatch(msgs);
    }
    for (auto it = newMap.constBegin(); it != newMap.constEnd(); ++it)
        m_toolCards.insert(it.key(), it.value());
    for (const auto &m : updatedExisting)
        m_list->notifyUpdated(m);
}

void ChatTab::setHistoryLoading(bool loading)
{
    m_historyLoading = loading;
    if (!m_chatStack)
        return;
    if (loading) {
        if (m_loadingLabel)
            m_loadingLabel->setText(T("正在加载会话…", "Loading session…"));
        m_chatStack->setCurrentWidget(m_loadingPage);
    } else {
        m_chatStack->setCurrentWidget(m_chat);
    }
}

void ChatTab::loadHistoryTail()
{
    if (m_sessionPath.isEmpty() || !QFileInfo::exists(m_sessionPath)) {
        setHistoryLoading(false);
        return;
    }
    m_loadingHistory = true;
    auto cursor = std::make_unique<HistoryCursor>(m_sessionPath);
    if (!cursor->isValid()) {
        m_loadingHistory = false;
        setHistoryLoading(false);
        return;
    }
    m_history = std::move(cursor);
    m_foldMode = m_config.sessionFoldMode(m_sessionPath);
    const auto items = m_history->load(kInitialHistoryItems, true);
    handleHistoryItems(items, false);
    m_loadingHistory = false;
    setHistoryLoading(false);
    if (m_chat) {
        m_chat->scrollToBottom();
        QTimer::singleShot(0, this, [this]() {
            if (m_chat)
                m_chat->scrollToBottom();
        });
        QTimer::singleShot(80, this, [this]() {
            if (m_chat)
                m_chat->scrollToBottom();
        });
    }
}

void ChatTab::beginDeferredHistoryLoad()
{
    if (m_sessionPath.isEmpty() || !QFileInfo::exists(m_sessionPath)) {
        setHistoryLoading(false);
        return;
    }
    m_loadingHistory = true;
    auto cursor = std::make_unique<HistoryCursor>(m_sessionPath);
    if (!cursor->isValid()) {
        m_loadingHistory = false;
        setHistoryLoading(false);
        return;
    }
    m_history = std::move(cursor);
    m_foldMode = m_config.sessionFoldMode(m_sessionPath);
    m_historyLoadItems = 0;
    loadNextHistoryChunk();
}

void ChatTab::loadNextHistoryChunk()
{
    if (m_closing || !m_history) {
        m_loadingHistory = false;
        setHistoryLoading(false);
        return;
    }
    const bool firstChunk = (m_historyLoadItems == 0);
    const int remain = kInitialHistoryItems - m_historyLoadItems;
    const int take = qMin(4, qMax(1, remain));
    const auto items = m_history->load(take, true);
    if (!items.isEmpty())
        handleHistoryItems(items, !firstChunk);
    m_historyLoadItems += items.size();
    if (!items.isEmpty() && !m_history->atEof() && m_historyLoadItems < kInitialHistoryItems) {
        // Yield back to the event loop between small chunks so the loading page
        // stays responsive and the progress animation can update.
        QTimer::singleShot(0, this, &ChatTab::loadNextHistoryChunk);
        return;
    }
    m_loadingHistory = false;
    setHistoryLoading(false);
    if (m_chat) {
        m_chat->scrollToBottom();
        QTimer::singleShot(0, this, [this]() {
            if (m_chat)
                m_chat->scrollToBottom();
        });
    }
}

void ChatTab::onLoadOlder()
{
    if (m_loadingOlder || m_loadingHistory || !m_history || m_history->atEof())
        return;
    if (m_list->size() >= kMaxHistoryLoaded)
        return;
    m_loadingOlder = true;
    const int remain = kMaxHistoryLoaded - m_list->size();
    const int take = qMin(kOlderBatch, remain);
    const auto items = m_history->load(take, true);
    handleHistoryItems(items, true);
    m_loadingOlder = false;
}

void ChatTab::setPromptText(const QString &text)
{
    if (m_composer)
        m_composer->setPlainText(text);
}

void ChatTab::restartPi()
{
    if (!m_rpc)
        return;
    cancelPendingExtensionDialogs();
    m_closing = false;
    if (m_streamTimer)
        m_streamTimer->stop();
    m_streamMessage.reset();
    m_lastStreamText.clear();
    m_lastStreamThinking.clear();
    m_sendPending = false;
    m_stateReady = false;
    m_hasPendingRename = false;
    m_pendingRename.clear();
    m_state = std::make_unique<SessionState>();
    if (!m_extensionStatuses.isEmpty()) {
        m_extensionStatuses.clear();
        emit extensionStatusChanged(QString());
        updateExtensionStatusUi();
    }
    m_extensionWidgets.clear();
    updateExtensionWidgetUi();
    m_rpc->setEventCallback([this](const QJsonObject &obj) { onEvent(obj); });
    startPi(m_sessionPath);
}

void ChatTab::onSendClicked()
{
    sendInput(false);
}

void ChatTab::sendPrompt()
{
    sendInput(false);
}

void ChatTab::sendFollowUp()
{
    sendInput(true);
}

void ChatTab::sendInput(bool followUp)
{
    if (!m_rpc || !m_rpc->isRunning()) {
        appendSystemMessage(T("pi 进程未运行", "pi process is not running"), true);
        return;
    }
    const bool running = m_state && m_state->isRunning();
    if (!running && m_sendPending) {
        appendSystemMessage(T("当前正在处理上一条消息，请稍候", "Still sending the previous message; wait a moment"), true);
        return;
    }
    const QString originalText = m_composer ? m_composer->toPlainText() : QString();
    const QString text = originalText.trimmed();
    if (text.isEmpty() && m_attachments.empty())
        return;
    const std::vector<Attachment> savedAttachments = m_attachments;
    const QString messageText = text.isEmpty() ? T("请看图片", "Please see the image(s)") : text;
    if (!text.isEmpty())
        historyRecord(text);
    if (m_composer)
        m_composer->clear();

    auto msg = std::make_shared<ChatMessage>();
    msg->role = MsgRole::User;
    msg->text = messageText;
    m_list->append(msg);
    if (m_chat)
        m_chat->scrollToBottom();
    refreshTitle();

    QJsonObject payload;
    payload.insert(QStringLiteral("message"), messageText);
    if (!savedAttachments.empty()) {
        QJsonArray images;
        for (const Attachment &att : savedAttachments) {
            QJsonObject img;
            img.insert(QStringLiteral("type"), QStringLiteral("image"));
            img.insert(QStringLiteral("data"), QString::fromLatin1(att.base64));
            img.insert(QStringLiteral("mimeType"), att.mime);
            images.append(img);
        }
        payload.insert(QStringLiteral("images"), images);
    }
    clearAttachments();

    if (running) {
        payload.insert(QStringLiteral("streamingBehavior"),
                       followUp ? QStringLiteral("followUp") : QStringLiteral("steer"));
        const bool ok = m_rpc->request(
            QStringLiteral("prompt"), payload, 30000,
            [this, followUp, msg, originalText, savedAttachments](const PiRpc::Response &resp) {
                if (m_closing)
                    return;
                if (!resp.success) {
                    rollbackFailedSend(msg, originalText, savedAttachments);
                    appendSystemMessage((followUp ? T("排队失败: ", "Follow-up failed: ")
                                                  : T("引导失败: ", "Steer failed: ")) + resp.error, true);
                } else {
                    const QString disposition = resp.data.toObject()
                                                    .value(QStringLiteral("disposition")).toString();
                    if (disposition == QLatin1String("handled"))
                        appendSystemMessage(T("消息已被扩展处理", "Message handled by an extension"));
                }
                updateUi();
            });
        if (!ok) {
            rollbackFailedSend(msg, originalText, savedAttachments);
            appendSystemMessage((followUp ? T("排队失败: 进程不可用", "Follow-up failed: process unavailable")
                                          : T("引导失败: 进程不可用", "Steer failed: process unavailable")), true);
            updateUi();
        }
        return;
    }

    m_sendPending = true;
    m_state->status = AgentStatus::Running;
    updateUi();
    const bool ok = m_rpc->request(
        QStringLiteral("prompt"), payload, 30000,
        [this, msg, originalText, savedAttachments](const PiRpc::Response &resp) {
            m_sendPending = false;
            if (m_closing)
                return;
            if (!resp.success) {
                m_state->status = AgentStatus::Idle;
                rollbackFailedSend(msg, originalText, savedAttachments);
                appendSystemMessage(T("发送失败: ", "Send failed: ") + resp.error, true);
            } else if (resp.data.toObject().value(QStringLiteral("disposition")).toString() ==
                       QLatin1String("handled")) {
                m_state->status = AgentStatus::Idle;
            }
            updateUi();
        });
    if (!ok) {
        m_sendPending = false;
        m_state->status = AgentStatus::Idle;
        rollbackFailedSend(msg, originalText, savedAttachments);
        appendSystemMessage(T("发送失败: 进程不可用", "Send failed: process unavailable"), true);
        updateUi();
    }
}

void ChatTab::rollbackFailedSend(const ChatMessagePtr &msg, const QString &originalText,
                                 const std::vector<Attachment> &savedAttachments)
{
    if (m_list && msg && m_list->indexOf(msg) >= 0)
        m_list->remove(msg);
    if (m_composer && !originalText.isEmpty()) {
        const QString current = m_composer->toPlainText();
        if (current.trimmed().isEmpty()) {
            m_composer->setPlainText(originalText);
        } else if (!current.contains(originalText)) {
            m_composer->moveCursor(QTextCursor::End);
            if (!current.isEmpty() && !current.endsWith(QLatin1Char('\n')))
                m_composer->insertPlainText(QStringLiteral("\n"));
            m_composer->insertPlainText(originalText);
        }
        m_composer->moveCursor(QTextCursor::End);
    }
    bool attachmentsChanged = false;
    for (const Attachment &att : savedAttachments) {
        if (m_attachments.size() >= 4)
            break;
        bool exists = false;
        for (const Attachment &cur : m_attachments) {
            if (cur.path == att.path && cur.base64 == att.base64) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            m_attachments.push_back(att);
            attachmentsChanged = true;
        }
    }
    if (attachmentsChanged)
        rebuildAttachmentChips();
}

void ChatTab::restoreQueueFromResponse(const QJsonObject &data)
{
    QStringList texts;
    const QJsonArray steering = data.value(QStringLiteral("steering")).toArray();
    for (const QJsonValue &v : steering) {
        if (v.isString())
            texts << v.toString();
    }
    const QJsonArray followUp = data.value(QStringLiteral("followUp")).toArray();
    for (const QJsonValue &v : followUp) {
        if (v.isString())
            texts << v.toString();
    }
    if (texts.isEmpty() || !m_composer)
        return;
    m_composer->moveCursor(QTextCursor::End);
    if (!m_composer->toPlainText().trimmed().isEmpty())
        m_composer->insertPlainText(QStringLiteral("\n"));
    m_composer->insertPlainText(texts.join(QLatin1Char('\n')));
    m_composer->moveCursor(QTextCursor::End);
    appendSystemMessage(T("已恢复 %1 条排队消息到输入框",
                          "Restored %1 queued message(s) to the editor").arg(texts.size()));
}

void ChatTab::clearQueuedMessages()
{
    if (!m_rpc || !m_rpc->isRunning())
        return;
    m_rpc->request(QStringLiteral("clear_queue"), QJsonObject(), 10000,
                   [this](const PiRpc::Response &resp) {
        if (m_closing)
            return;
        if (!resp.success) {
            appendSystemMessage(T("清空队列失败: ", "Clear queue failed: ") + resp.error, true);
            return;
        }
        restoreQueueFromResponse(resp.data.toObject());
        if (m_state) {
            m_state->steeringQueue.clear();
            m_state->followUpQueue.clear();
        }
        updateQueueUi();
    });
}

void ChatTab::collapseAll()
{
    m_foldMode = QStringLiteral("collapsed");
    if (!m_sessionPath.isEmpty()) {
        m_config.setSessionFoldMode(m_sessionPath, m_foldMode);
        emit configChanged();
    }
    if (m_list) {
        for (int i = 0; i < m_list->size(); ++i) {
            ChatMessagePtr msg = m_list->at(i);
            if (!msg)
                continue;
            msg->thinkingExpanded = false;
            msg->toolExpanded = false;
            msg->thinkingShowAll = false;
            msg->toolShowAll = false;
            releaseLazyThinking(msg);
            releaseLazyTool(msg);
        }
    }
    if (m_chat)
        m_chat->relayoutAll();
}

void ChatTab::abortAndClearQueue()
{
    onAbortClicked();
}

void ChatTab::compactContext()
{
    if (!m_rpc || !m_rpc->isRunning() || !m_state || m_state->isRunning())
        return;
    m_compactPending = true;
    updateUi();
    const bool ok = m_rpc->request(QStringLiteral("compact"), QJsonObject(), 0,
                                   [this](const PiRpc::Response &resp) {
        m_compactPending = false;
        if (m_closing)
            return;
        if (!resp.success) {
            appendSystemMessage(T("手动压缩失败: ", "Manual compaction failed: ") + resp.error, true);
        } else {
            const QJsonObject data = resp.data.toObject();
            const bool hasBefore = data.contains(QStringLiteral("tokensBefore"));
            const bool hasAfter = data.contains(QStringLiteral("estimatedTokensAfter"));
            if (hasBefore && hasAfter) {
                const qint64 before = static_cast<qint64>(data.value(QStringLiteral("tokensBefore")).toDouble());
                const qint64 after = static_cast<qint64>(data.value(QStringLiteral("estimatedTokensAfter")).toDouble());
                appendSystemMessage(T("手动压缩完成: %1 → %2 tokens",
                                      "Manual compaction complete: %1 → %2 tokens")
                                        .arg(before).arg(after));
            } else {
                appendSystemMessage(T("手动压缩完成", "Manual compaction complete"));
            }
            requestStats();
        }
        updateUi();
    });
    if (!ok) {
        m_compactPending = false;
        appendSystemMessage(T("手动压缩失败: 进程不可用", "Manual compaction failed: process unavailable"), true);
        updateUi();
    }
}

void ChatTab::updateQueueUi()
{
    if (!m_queueBar || !m_queueLabel)
        return;
    const QStringList steering = m_state ? m_state->steeringQueue : QStringList();
    const QStringList followUp = m_state ? m_state->followUpQueue : QStringList();
    if (steering.isEmpty() && followUp.isEmpty()) {
        m_queueBar->hide();
        return;
    }
    QStringList parts;
    if (!steering.isEmpty())
        parts << T("引导队列: %1", "Steer queue: %1").arg(steering.join(QStringLiteral(" | ")));
    if (!followUp.isEmpty())
        parts << T("后续队列: %1", "Follow-up queue: %1").arg(followUp.join(QStringLiteral(" | ")));
    m_queueLabel->setText(parts.join(QStringLiteral("   ")));
    if (m_clearQueueButton)
        m_clearQueueButton->setEnabled(m_rpc && m_rpc->isRunning());
    m_queueBar->show();
}

void ChatTab::openFindBar()
{
    if (!m_findBar)
        return;
    m_findBar->show();
    if (m_findEdit) {
        m_findEdit->setFocus();
        m_findEdit->selectAll();
    }
}

int ChatTab::findInChat(const QString &text)
{
    m_findMatches.clear();
    m_findIndex = -1;
    const QString needle = text.trimmed();
    if (!needle.isEmpty() && m_list) {
        for (int i = 0; i < m_list->size(); ++i) {
            ChatMessagePtr msg = m_list->at(i);
            if (!msg)
                continue;
            hydrateMessageAll(msg);
            const bool match =
                msg->text.contains(needle, Qt::CaseInsensitive) ||
                msg->thinking.contains(needle, Qt::CaseInsensitive) ||
                msg->toolName.contains(needle, Qt::CaseInsensitive) ||
                msg->toolCallId.contains(needle, Qt::CaseInsensitive) ||
                msg->toolCallBody.contains(needle, Qt::CaseInsensitive) ||
                msg->toolResultBody.contains(needle, Qt::CaseInsensitive);
            if (match)
                m_findMatches.append(i);
        }
    }
    if (!m_findMatches.isEmpty()) {
        m_findIndex = 0;
        if (m_chat)
            m_chat->scrollToRow(m_findMatches.at(m_findIndex));
    }
    updateFindUi();
    return m_findMatches.size();
}

void ChatTab::findNext()
{
    if (m_findMatches.isEmpty())
        return;
    m_findIndex = (m_findIndex + 1) % m_findMatches.size();
    if (m_chat)
        m_chat->scrollToRow(m_findMatches.at(m_findIndex));
    updateFindUi();
}

void ChatTab::findPrevious()
{
    if (m_findMatches.isEmpty())
        return;
    m_findIndex = (m_findIndex - 1 + m_findMatches.size()) % m_findMatches.size();
    if (m_chat)
        m_chat->scrollToRow(m_findMatches.at(m_findIndex));
    updateFindUi();
}

int ChatTab::currentFindRow() const
{
    if (m_findIndex < 0 || m_findIndex >= m_findMatches.size())
        return -1;
    return m_findMatches.at(m_findIndex);
}

void ChatTab::updateFindUi()
{
    if (!m_findLabel)
        return;
    if (m_findMatches.isEmpty()) {
        const bool hasQuery = m_findEdit && !m_findEdit->text().trimmed().isEmpty();
        m_findLabel->setText(hasQuery ? QStringLiteral("0/0") : QString());
    } else {
        m_findLabel->setText(QStringLiteral("%1/%2")
                                 .arg(m_findIndex + 1)
                                 .arg(m_findMatches.size()));
    }
    if (m_findPrevButton)
        m_findPrevButton->setEnabled(!m_findMatches.isEmpty());
    if (m_findNextButton)
        m_findNextButton->setEnabled(!m_findMatches.isEmpty());
}

QString ChatTab::conversationMarkdown() const
{
    QString out;
    out += QStringLiteral("# ") + title() + QStringLiteral("\n\n");
    if (m_list) {
        for (int i = 0; i < m_list->size(); ++i) {
            ChatMessagePtr msg = m_list->at(i);
            if (!msg)
                continue;
            hydrateMessageAll(msg);
            switch (msg->role) {
            case MsgRole::User:
                out += T("## 你\n\n", "## You\n\n") + msg->text + QStringLiteral("\n\n");
                break;
            case MsgRole::Assistant:
                out += T("## PI\n\n", "## PI\n\n");
                if (!msg->thinking.trimmed().isEmpty()) {
                    out += T("### 思考过程\n\n", "### Thinking\n\n");
                    const QStringList lines = msg->thinking.split(QLatin1Char('\n'));
                    for (const QString &line : lines)
                        out += QStringLiteral("> ") + line + QStringLiteral("\n");
                    out += QStringLiteral("\n");
                }
                out += msg->text + QStringLiteral("\n\n");
                break;
            case MsgRole::Tool: {
                const QString heading = (msg->toolHasCall ? T("## 工具调用: ", "## Tool call: ")
                                                           : T("## 工具结果: ", "## Tool result: ")) +
                                         msg->toolName;
                out += heading + QStringLiteral("\n\n");
                auto appendBlock = [&out](const QString &title, const QString &body) {
                    if (body.isEmpty())
                        return;
                    out += title + QStringLiteral("\n\n```text\n") + body;
                    if (!body.endsWith(QLatin1Char('\n')))
                        out += QStringLiteral("\n");
                    out += QStringLiteral("```\n\n");
                };
                if (msg->toolHasCall)
                    appendBlock(T("调用:", "Call:"), msg->toolCallBody);
                if (msg->toolHasResult)
                    appendBlock(T("结果:", "Result:"), msg->toolResultBody);
                break;
            }
            case MsgRole::System:
                out += QStringLiteral("> ") + msg->text + QStringLiteral("\n\n");
                break;
            }
        }
    }
    return out;
}

void ChatTab::renameSession(const QString &name)
{
    if (!m_rpc || !m_rpc->isRunning()) {
        emit notifyMessage(T("重命名失败: pi 进程未运行", "Rename failed: pi process is not running"), QStringLiteral("error"));
        return;
    }
    if (!m_stateReady) {
        m_pendingRename = name;
        m_hasPendingRename = true;
        return;
    }
    sendRenameRequest(name);
}

void ChatTab::sendRenameRequest(const QString &name)
{
    if (!m_rpc || !m_rpc->isRunning()) {
        emit notifyMessage(T("重命名失败: pi 进程未运行", "Rename failed: pi process is not running"), QStringLiteral("error"));
        return;
    }
    QJsonObject payload;
    payload.insert(QStringLiteral("name"), name);
    m_rpc->request(QStringLiteral("set_session_name"), payload, 10000,
                   [this, name](const PiRpc::Response &resp) {
        if (m_closing)
            return;
        if (!resp.success) {
            emit notifyMessage(T("重命名失败: ", "Rename failed: ") + resp.error, QStringLiteral("error"));
            return;
        }
        m_titleOverride = name;
        m_state->sessionName = name;
        refreshTitle();
        emit sessionRenamed(m_sessionPath, name);
    });
}

void ChatTab::onAbortClicked()
{
    if (!m_rpc || !m_rpc->isRunning() || !m_state->isRunning())
        return;
    // Match pi's interactive Esc behavior: clear queued messages first so a
    // queued follow-up cannot continue the run after abort, then restore the
    // cleared texts to the editor.
    m_rpc->request(QStringLiteral("clear_queue"), QJsonObject(), 10000,
                   [this](const PiRpc::Response &resp) {
        if (m_closing)
            return;
        if (resp.success) {
            restoreQueueFromResponse(resp.data.toObject());
            if (m_state) {
                m_state->steeringQueue.clear();
                m_state->followUpQueue.clear();
            }
            updateQueueUi();
        }
        if (!m_rpc || !m_rpc->isRunning())
            return;
        m_rpc->request(QStringLiteral("abort"), QJsonObject(), 10000,
                       [this](const PiRpc::Response &abortResp) {
            if (!abortResp.success && !m_closing)
                appendSystemMessage(T("中止失败: ", "Abort failed: ") + abortResp.error, true);
        });
    });
}

void ChatTab::updateStreamMessage()
{
    if (!m_state)
        return;
    const QString &text = m_state->streamText;
    const QString &thinking = m_state->streamThinking;
    if (text.isEmpty() && thinking.isEmpty())
        return;
    if (m_streamMessage && text == m_lastStreamText &&
        thinking == m_lastStreamThinking)
        return;
    if (!m_streamMessage) {
        m_streamMessage = std::make_shared<ChatMessage>();
        m_streamMessage->role = MsgRole::Assistant;
        m_streamMessage->streaming = true;
        m_list->append(m_streamMessage);
    }
    m_lastStreamText = text;
    m_lastStreamThinking = thinking;
    m_streamMessage->text = text;
    m_streamMessage->thinking = thinking;
    m_list->notifyUpdated(m_streamMessage);
}

void ChatTab::handleAssistantMessageEnd(const QJsonObject &message)
{
    QString text;
    QString thinking;
    SessionState::extractMessageContent(message, &text, &thinking);
    if (m_streamMessage) {
        if (text.isEmpty() && thinking.isEmpty()) {
            m_list->remove(m_streamMessage);
        } else {
            m_streamMessage->text = text;
            m_streamMessage->thinking = thinking;
            m_streamMessage->streaming = false;
                    m_list->notifyUpdated(m_streamMessage);
        }
        m_streamMessage.reset();
    } else if (!text.isEmpty() || !thinking.isEmpty()) {
        auto msg = std::make_shared<ChatMessage>();
        msg->role = MsgRole::Assistant;
        msg->text = text;
        msg->thinking = thinking;
        m_list->append(msg);
    }
}

void ChatTab::onEvent(const QJsonObject &record)
{
    if (m_closing)
        return;
    const QString type = record.value(QStringLiteral("type")).toString();
    m_state->handleEvent(record);

    if (type == QLatin1String("agent_start")) {
        if (m_streamTimer)
            m_streamTimer->stop();
        m_streamMessage.reset();
        m_lastStreamText.clear();
        m_lastStreamThinking.clear();
        updateUi();
    } else if (type == QLatin1String("message_start")) {
        const QJsonObject msg = record.value(QStringLiteral("message")).toObject();
        if (msg.value(QStringLiteral("role")).toString() == QLatin1String("assistant")) {
            if (m_streamTimer)
                m_streamTimer->stop();
            m_streamMessage.reset();
            m_lastStreamText.clear();
            m_lastStreamThinking.clear();
        }
        updateUi();
    } else if (type == QLatin1String("message_update")) {
        if (m_streamTimer && !m_streamTimer->isActive()) {
            const int len = m_state->streamText.size() + m_state->streamThinking.size();
            int delay = len > 64000 ? 160 : (len > 16000 ? 80 : 25);
            // Hidden tabs still keep the model up to date, but repaint less often.
            if (!isVisible())
                delay = qMax(delay, 250);
            m_streamTimer->start(delay);
        }
    } else if (type == QLatin1String("message_end")) {
        const QJsonObject msg = record.value(QStringLiteral("message")).toObject();
        if (msg.value(QStringLiteral("role")).toString() == QLatin1String("assistant")) {
            if (m_streamTimer)
                m_streamTimer->stop();
            handleAssistantMessageEnd(msg);
            m_lastStreamText.clear();
            m_lastStreamThinking.clear();
            if (m_chat && m_chat->isStickBottom())
                m_chat->scrollToBottom();
        }
    } else if (type == QLatin1String("agent_settled")) {
        updateUi();
        if (m_rpc && m_rpc->isRunning())
            requestStats();
    } else if (type == QLatin1String("queue_update")) {
        updateQueueUi();
    } else if (type == QLatin1String("turn_end")) {
        if (m_rpc && m_rpc->isRunning())
            requestStats();
    } else if (type == QLatin1String("thinking_level_changed")) {
        if (!m_state->thinkingLevel.isEmpty()) {
            m_config.thinkingLevel = m_state->thinkingLevel;
            emit configChanged();
        }
        syncToolbarControls();
        updateUi();
    } else if (type == QLatin1String("model_change") ||
               type == QLatin1String("model_changed")) {
        if (m_rpc && m_rpc->isRunning()) {
            requestState();
            requestThinkingLevels();
        }
        syncToolbarControls();
        updateUi();
    } else if (type == QLatin1String("tool_execution_start")) {
        const QString name = record.value(QStringLiteral("toolName")).toString();
        const QString id = record.value(QStringLiteral("toolCallId")).toString();
        auto msg = std::make_shared<ChatMessage>();
        msg->role = MsgRole::Tool;
        msg->toolCallId = id;
        msg->toolName = name.isEmpty() ? QStringLiteral("?") : name;
        msg->toolHasCall = true;
        msg->toolCallBody = formatToolArguments(record.value(QStringLiteral("args")));
        msg->toolCallLength = msg->toolCallBody.size();
        msg->toolExpanded = false;
        if (!id.isEmpty())
            m_toolStartMs.insert(id, QDateTime::currentMSecsSinceEpoch());
        appendOrMergeToolMessage(msg);
        if (m_streamMessage)
            m_streamMessage.reset();
    } else if (type == QLatin1String("tool_execution_end")) {
        QString id = record.value(QStringLiteral("toolCallId")).toString();
        QString name = record.value(QStringLiteral("toolName")).toString();
        ChatMessagePtr existing;
        if (!id.isEmpty())
            existing = m_toolCards.value(id);
        if (!existing && id.isEmpty())
            existing = findPendingToolCard();
        if (existing && id.isEmpty() && !existing->toolCallId.isEmpty())
            id = existing->toolCallId;
        if (name.isEmpty() && existing)
            name = existing->toolName;
        const bool isError = record.value(QStringLiteral("isError")).toBool();
        qint64 duration = record.contains(QStringLiteral("durationMs"))
                              ? static_cast<qint64>(record.value(QStringLiteral("durationMs")).toDouble())
                              : -1;
        if (duration < 0 && !id.isEmpty() && m_toolStartMs.contains(id))
            duration = QDateTime::currentMSecsSinceEpoch() - m_toolStartMs.value(id);
        if (!id.isEmpty())
            m_toolStartMs.remove(id);
        QString body;
        const QJsonObject result = record.value(QStringLiteral("result")).toObject();
        if (!result.isEmpty()) {
            QString text;
            SessionState::extractMessageContent(result, &text, nullptr);
            body = text;
        }
        auto msg = std::make_shared<ChatMessage>();
        msg->role = MsgRole::Tool;
        msg->toolCallId = id;
        msg->toolName = name.isEmpty() ? QStringLiteral("?") : name;
        msg->toolHasResult = true;
        msg->toolResultBody = body;
        msg->toolResultLength = body.size();
        msg->toolError = isError;
        msg->toolDurationMs = duration;
        msg->toolExpanded = isError && expandErrorsByDefault();
        appendOrMergeToolMessage(msg);
    } else if (type == QLatin1String("extension_ui_request")) {
        handleExtensionUiRequest(record);
    } else if (type == QLatin1String("extension_error")) {
        const QString em = record.value(QStringLiteral("error")).toString();
        appendSystemMessage(T("扩展错误: ", "Extension error: ") + (em.isEmpty() ? QStringLiteral("?") : em), true);
    } else if (type == QLatin1String("auto_retry_start")) {
        const QString em = record.value(QStringLiteral("errorMessage")).toString();
        const int attempt = record.value(QStringLiteral("attempt")).toInt();
        const int maxAttempts = record.value(QStringLiteral("maxAttempts")).toInt();
        appendSystemMessage(T("重试 %1/%2: %3", "Retry %1/%2: %3").arg(attempt).arg(maxAttempts).arg(em));
    } else if (type == QLatin1String("compaction_start")) {
        appendSystemMessage(T("压缩上下文…", "Compacting context…"));
    } else if (type == QLatin1String("compaction_end")) {
        const QString em = record.value(QStringLiteral("errorMessage")).toString();
        appendSystemMessage(em.isEmpty() ? T("上下文压缩完成", "Context compaction complete")
                                         : T("压缩失败: ", "Compaction failed: ") + em, !em.isEmpty());
        if (m_rpc && m_rpc->isRunning())
            requestStats();
    } else if (type == QLatin1String("session_info_changed")) {
        if (!m_state->sessionName.isEmpty())
            m_titleOverride = m_state->sessionName;
        refreshTitle();
    } else if (type == QLatin1String("extension_ui_request") ||
               type == QLatin1String("extension_ui_response")) {
        // handled above
    }
    updateUi();
}

void ChatTab::onProcessExited(bool normal, int exitCode)
{
    if (m_closing)
        return;
    cancelPendingExtensionDialogs();
    if (m_state) {
        m_state->steeringQueue.clear();
        m_state->followUpQueue.clear();
    }
    if (!m_extensionStatuses.isEmpty()) {
        m_extensionStatuses.clear();
        emit extensionStatusChanged(QString());
        updateExtensionStatusUi();
    }
    m_extensionWidgets.clear();
    updateExtensionWidgetUi();
    m_compactPending = false;
    if (normal)
        appendSystemMessage(T("[PI 进程退出，退出码 %1]", "[PI process exited with code %1]").arg(exitCode), exitCode != 0);
    else
        appendSystemMessage(T("[PI 进程异常退出]", "[PI process terminated abnormally]"), true);
    const QString se = m_rpc ? m_rpc->stderrTail().trimmed() : QString();
    if (!se.isEmpty())
        appendSystemMessage(T("[PI 错误输出]\n", "[PI error output]\n") + se, true);
    m_sendPending = false;
    m_state->status = AgentStatus::Idle;
    updateUi();
}

QString ChatTab::sessionWorkingDirectory() const
{
    QString cwd = m_config.cwd.trimmed();
    if (cwd.isEmpty() || !QDir(cwd).exists())
        cwd = QDir::currentPath();
    return QDir(cwd).absolutePath();
}

bool ChatTab::hasConversationHistory() const
{
    if (m_historyLoading || m_loadingHistory)
        return true;
    if (!m_list)
        return false;
    for (int i = 0; i < m_list->size(); ++i) {
        const ChatMessagePtr msg = m_list->at(i);
        if (msg && msg->role != MsgRole::System)
            return true;
    }
    return false;
}

bool ChatTab::changeWorkingDirectory(const QString &dir)
{
    if (!m_state || !m_rpc)
        return false;
    if (m_state->isRunning() || m_sendPending || m_state->compacting)
        return false;
    if (hasConversationHistory())
        return false;
    const QString target = QDir(dir).absolutePath();
    if (dir.trimmed().isEmpty() || !QDir(target).exists())
        return false;
    const QString current = sessionWorkingDirectory();
    if (target == current)
        return true;
    m_config.cwd = target;
    // A fresh session has no conversation to preserve: drop the assigned/empty
    // session path so pi starts a new session in the selected directory.
    m_sessionPath.clear();
    m_history.reset();
    m_titleOverride.clear();
    m_forkSource.clear();
    m_deleteForkSource = false;
    restartPi();
    updateCwdButton();
    return true;
}

void ChatTab::onCwdButtonClicked()
{
    if (!m_state || !m_rpc)
        return;
    if (m_state->isRunning() || m_sendPending || m_state->compacting)
        return;
    const QString current = sessionWorkingDirectory();
    const QString dir = QFileDialog::getExistingDirectory(
        this, T("选择新的工作目录", "Choose a new working directory"), current);
    if (dir.isEmpty())
        return;
    const QString target = QDir(dir).absolutePath();
    if (target == current)
        return;
    if (!hasConversationHistory()) {
        if (!changeWorkingDirectory(target)) {
            QMessageBox::warning(this, T("工作目录", "Working directory"),
                                 T("无法切换工作目录", "Unable to change working directory"));
        }
        return;
    }
    if (m_sessionPath.isEmpty() || !QFileInfo::exists(m_sessionPath)) {
        QMessageBox::warning(this, T("工作目录", "Working directory"),
                             T("当前会话文件尚未保存，无法在其它目录继续",
                               "The current session file is not saved yet; cannot continue in another directory"));
        return;
    }
    const QMessageBox::StandardButton reply = QMessageBox::question(
        this, T("在其它目录继续", "Continue in another directory"),
        T("pi 会话创建后不能原地修改工作目录。\n\n将在以下目录创建派生会话并打开新标签页，原会话保留：\n%1\n\n是否继续？",
          "A pi session's working directory cannot be changed in place.\n\nA derived session will be created in the selected directory and opened in a new tab; the original session stays open:\n%1\n\nContinue?")
            .arg(target),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (reply != QMessageBox::Yes)
        return;
    emit continueInDirectoryRequested(target);
}

void ChatTab::updateExtensionStatusUi()
{
    if (!m_extensionStatusLabel)
        return;
    const QString text = extensionStatusText();
    static_cast<ElidedLabel *>(m_extensionStatusLabel)->setFullText(text);
    m_extensionStatusLabel->setVisible(!text.isEmpty());
}

void ChatTab::updateCwdButton()
{
    if (!m_cwdButton)
        return;
    const QString full = sessionWorkingDirectory();
    const bool canChange = m_state && m_rpc && !m_state->isRunning() && !m_sendPending &&
                           !m_state->compacting;
    m_cwdButton->setEnabled(canChange);
    const QString shown = QFontMetrics(m_cwdButton->font()).elidedText(full, Qt::ElideMiddle, 240);
    m_cwdButton->setText(shown);
    QString tip = T("工作目录：", "Working directory: ") + full;
    tip += QLatin1Char('\n');
    tip += canChange ? T("点击选择新的工作目录", "Click to choose a new working directory")
                     : T("会话运行中，无法切换工作目录", "Cannot change working directory while running");
    m_cwdButton->setToolTip(tip);
    m_cwdButton->setAccessibleName(T("工作目录：", "Working directory: ") + full);
    m_cwdButton->setAccessibleDescription(tip);
}

bool ChatTab::openTerminal()
{
    const QString cwd = sessionWorkingDirectory();
    QString envProgram;
    QStringList envArgs;
    const QString envTerminal = QString::fromLocal8Bit(qgetenv("TERMINAL")).trimmed();
    if (!envTerminal.isEmpty()) {
        const QStringList parts = QProcess::splitCommand(envTerminal);
        if (!parts.isEmpty()) {
            envProgram = parts.first();
            envArgs = parts.mid(1);
        }
    }

    QStringList candidates;
    if (!envProgram.isEmpty())
        candidates << envProgram;
    candidates << QStringLiteral("x-terminal-emulator")
               << QStringLiteral("qterminal")
               << QStringLiteral("lxterminal")
               << QStringLiteral("xfce4-terminal")
               << QStringLiteral("konsole")
               << QStringLiteral("gnome-terminal")
               << QStringLiteral("kitty")
               << QStringLiteral("alacritty")
               << QStringLiteral("foot")
               << QStringLiteral("wezterm")
               << QStringLiteral("xterm");

    for (const QString &prog : candidates) {
        const QString exe = QStandardPaths::findExecutable(prog);
        if (exe.isEmpty())
            continue;
        QStringList args;
        if (!envProgram.isEmpty() && prog == envProgram)
            args = envArgs;
        if (args.isEmpty())
            args = terminalWorkdirArgs(exe, cwd);
        if (QProcess::startDetached(exe, args, cwd))
            return true;
    }
    appendSystemMessage(T("未找到可用的终端程序，无法打开终端",
                          "No terminal emulator found"), true);
    return false;
}

void ChatTab::sendExtensionResponse(const QString &id, const QJsonObject &payload)
{
    if (!m_rpc || id.isEmpty())
        return;
    m_rpc->sendRaw(QStringLiteral("extension_ui_response"), id, payload);
}

void ChatTab::updateExtensionWidgetUi()
{
    if (!m_extensionWidgetLabel || !m_extensionWidgetBar)
        return;
    QStringList allLines;
    for (auto it = m_extensionWidgets.constBegin(); it != m_extensionWidgets.constEnd(); ++it) {
        for (const QString &line : it.value())
            allLines << line;
    }
    if (allLines.isEmpty()) {
        m_extensionWidgetLabel->clear();
        m_extensionWidgetBar->hide();
        return;
    }
    m_extensionWidgetLabel->setText(allLines.join(QLatin1Char('\n')));
    m_extensionWidgetBar->show();
}

QString ChatTab::extensionStatusText() const
{
    return m_extensionStatuses.values().join(QStringLiteral(" | "));
}

QString ChatTab::extensionWidgetText() const
{
    QStringList allLines;
    for (auto it = m_extensionWidgets.constBegin(); it != m_extensionWidgets.constEnd(); ++it)
        allLines << it.value();
    return allLines.join(QLatin1Char('\n'));
}

int ChatTab::pendingExtensionDialogCount() const
{
    int n = 0;
    for (const QPointer<QDialog> &dlg : m_extensionDialogs) {
        if (dlg)
            ++n;
    }
    return n;
}

void ChatTab::updateWaitingForInteraction()
{
    const bool waiting = pendingExtensionDialogCount() > 0;
    if (m_waitingForInteraction == waiting)
        return;
    m_waitingForInteraction = waiting;
    emit extensionInteractionChanged(waiting);
}

void ChatTab::cancelPendingExtensionDialogs()
{
    const auto copy = m_extensionDialogs;
    for (const QPointer<QDialog> &dlg : copy) {
        if (dlg)
            dlg->reject();
    }
    m_extensionDialogs.clear();
    updateWaitingForInteraction();
}

void ChatTab::handleExtensionUiRequest(const QJsonObject &record)
{
    const QString method = record.value(QStringLiteral("method")).toString();
    if (method == QLatin1String("notify")) {
        const QString msg = sanitizeTerminalText(record.value(QStringLiteral("message")).toString());
        const QString ntype = record.value(QStringLiteral("notifyType")).toString();
        emit notifyMessage(msg, ntype);
        return;
    }
    if (method == QLatin1String("setTitle")) {
        const QString t = sanitizeTerminalText(record.value(QStringLiteral("title")).toString()).trimmed();
        if (!t.isEmpty()) {
            m_titleOverride = t;
            refreshTitle();
        }
        return;
    }
    if (method == QLatin1String("set_editor_text")) {
        if (m_composer)
            m_composer->setPlainText(sanitizeTerminalText(record.value(QStringLiteral("text")).toString()));
        return;
    }
    if (method == QLatin1String("setStatus")) {
        const QString key = record.value(QStringLiteral("statusKey")).toString().isEmpty()
                                ? QStringLiteral("__default")
                                : record.value(QStringLiteral("statusKey")).toString();
        const QJsonValue statusValue = record.value(QStringLiteral("statusText"));
        const QString statusText = statusValue.isString()
                                       ? sanitizeTerminalText(statusValue.toString()).simplified()
                                       : QString();
        if (!statusText.isEmpty())
            m_extensionStatuses.insert(key, statusText);
        else
            m_extensionStatuses.remove(key);
        emit extensionStatusChanged(extensionStatusText());
        updateExtensionStatusUi();
        return;
    }
    if (method == QLatin1String("setWidget")) {
        const QString key = record.value(QStringLiteral("widgetKey")).toString().isEmpty()
                                ? QStringLiteral("__default")
                                : record.value(QStringLiteral("widgetKey")).toString();
        const QJsonValue linesValue = record.value(QStringLiteral("widgetLines"));
        if (linesValue.isArray()) {
            QStringList lines;
            const QJsonArray arr = linesValue.toArray();
            for (const QJsonValue &v : arr) {
                if (v.isString()) {
                    const QString line = sanitizeTerminalText(v.toString());
                    if (!line.isEmpty())
                        lines << line;
                }
            }
            if (lines.isEmpty())
                m_extensionWidgets.remove(key);
            else
                m_extensionWidgets.insert(key, lines);
        } else {
            m_extensionWidgets.remove(key);
        }
        updateExtensionWidgetUi();
        return;
    }

    const QString id = record.value(QStringLiteral("id")).toString();
    if (id.isEmpty())
        return;
    const QString title = record.value(QStringLiteral("title")).toString().isEmpty()
                              ? T("扩展请求", "Extension request")
                              : record.value(QStringLiteral("title")).toString();
    const QString sessionLabel = this->title().trimmed().isEmpty()
                                     ? T("会话", "Session")
                                     : this->title().trimmed();
    const QString dialogTitle = QStringLiteral("%1 — %2").arg(sessionLabel, title);
    QWidget *dialogParent = window() ? window() : this;
    auto makeDialog = [dialogParent, dialogTitle]() {
        auto *dlg = new QDialog(dialogParent);
        dlg->setWindowTitle(dialogTitle);
        return dlg;
    };

    auto registerDialog = [this](QDialog *dlg, int timeoutMs) {
        dlg->setAttribute(Qt::WA_DeleteOnClose, true);
        m_extensionDialogs.append(dlg);
        connect(dlg, &QDialog::finished, this, [this, dlg]() {
            for (int i = m_extensionDialogs.size() - 1; i >= 0; --i) {
                if (m_extensionDialogs.at(i).data() == dlg)
                    m_extensionDialogs.removeAt(i);
            }
            updateWaitingForInteraction();
        });
        if (timeoutMs > 0) {
            QTimer::singleShot(timeoutMs, dlg, [dlg]() {
                if (dlg)
                    dlg->reject();
            });
        }
        dlg->setModal(false);
        const bool tabVisible = isVisible();
        dlg->show();
        dlg->raise();
        if (tabVisible) {
            dlg->activateWindow();
        } else {
            // Background tab: draw attention without stealing focus from the
            // session the user is currently working in.
            QApplication::alert(window() ? window() : dlg, 0);
        }
        updateWaitingForInteraction();
    };

    auto addButtons = [](QDialog *dlg, QVBoxLayout *lay) {
        auto *row = new QHBoxLayout();
        auto *cancel = new QPushButton(T("取消", "Cancel"), dlg);
        auto *ok = new QPushButton(T("确定", "OK"), dlg);
        row->addStretch(1);
        row->addWidget(cancel);
        row->addWidget(ok);
        lay->addLayout(row);
        QObject::connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
        QObject::connect(ok, &QPushButton::clicked, dlg, &QDialog::accept);
    };

    const int timeoutMs = record.value(QStringLiteral("timeout")).toInt(0);

    if (method == QLatin1String("select")) {
        auto *dlg = makeDialog();
        auto *lay = new QVBoxLayout(dlg);
        const QString message = record.value(QStringLiteral("message")).toString();
        if (!message.isEmpty()) {
            auto *lbl = new QLabel(message, dlg);
            lbl->setWordWrap(true);
            lay->addWidget(lbl);
        }
        auto *combo = new QComboBox(dlg);
        const QJsonArray arr = record.value(QStringLiteral("options")).toArray();
        for (const QJsonValue &v : arr) {
            if (v.isString())
                combo->addItem(v.toString());
        }
        lay->addWidget(combo);
        addButtons(dlg, lay);
        connect(dlg, &QDialog::finished, this, [this, id, combo](int result) {
            QJsonObject payload;
            if (result == QDialog::Accepted && combo->count() > 0)
                payload.insert(QStringLiteral("value"), combo->currentText());
            else
                payload.insert(QStringLiteral("cancelled"), true);
            sendExtensionResponse(id, payload);
            updateUi();
        });
        registerDialog(dlg, timeoutMs);
    } else if (method == QLatin1String("confirm")) {
        auto *dlg = makeDialog();
        auto *lay = new QVBoxLayout(dlg);
        auto *lbl = new QLabel(record.value(QStringLiteral("message")).toString(), dlg);
        lbl->setWordWrap(true);
        lay->addWidget(lbl);
        auto *row = new QHBoxLayout();
        auto *no = new QPushButton(T("否", "No"), dlg);
        auto *yes = new QPushButton(T("是", "Yes"), dlg);
        row->addStretch(1);
        row->addWidget(no);
        row->addWidget(yes);
        lay->addLayout(row);
        connect(no, &QPushButton::clicked, dlg, [dlg]() { dlg->done(2); });
        connect(yes, &QPushButton::clicked, dlg, [dlg]() { dlg->done(1); });
        connect(dlg, &QDialog::finished, this, [this, id](int result) {
            QJsonObject payload;
            if (result == 1)
                payload.insert(QStringLiteral("confirmed"), true);
            else if (result == 2)
                payload.insert(QStringLiteral("confirmed"), false);
            else
                payload.insert(QStringLiteral("cancelled"), true);
            sendExtensionResponse(id, payload);
        });
        registerDialog(dlg, timeoutMs);
    } else if (method == QLatin1String("input")) {
        auto *dlg = makeDialog();
        auto *lay = new QVBoxLayout(dlg);
        const QString message = record.value(QStringLiteral("message")).toString();
        if (!message.isEmpty()) {
            auto *lbl = new QLabel(message, dlg);
            lbl->setWordWrap(true);
            lay->addWidget(lbl);
        }
        auto *edit = new QLineEdit(dlg);
        edit->setPlaceholderText(record.value(QStringLiteral("placeholder")).toString());
        lay->addWidget(edit);
        addButtons(dlg, lay);
        connect(dlg, &QDialog::finished, this, [this, id, edit](int result) {
            QJsonObject payload;
            if (result == QDialog::Accepted)
                payload.insert(QStringLiteral("value"), edit->text());
            else
                payload.insert(QStringLiteral("cancelled"), true);
            sendExtensionResponse(id, payload);
        });
        registerDialog(dlg, timeoutMs);
    } else if (method == QLatin1String("editor")) {
        auto *dlg = makeDialog();
        auto *lay = new QVBoxLayout(dlg);
        auto *edit = new QPlainTextEdit(dlg);
        edit->setPlainText(record.value(QStringLiteral("prefill")).toString());
        edit->setMinimumSize(420, 200);
        lay->addWidget(edit);
        addButtons(dlg, lay);
        connect(dlg, &QDialog::finished, this, [this, id, edit](int result) {
            QJsonObject payload;
            if (result == QDialog::Accepted)
                payload.insert(QStringLiteral("value"), edit->toPlainText());
            else
                payload.insert(QStringLiteral("cancelled"), true);
            sendExtensionResponse(id, payload);
        });
        registerDialog(dlg, timeoutMs);
    } else {
        QJsonObject payload;
        payload.insert(QStringLiteral("cancelled"), true);
        sendExtensionResponse(id, payload);
    }
}

void ChatTab::setForkSource(const QString &sourcePath, bool deleteOld)
{
    m_forkSource = sourcePath;
    m_deleteForkSource = deleteOld;
}

void ChatTab::openForkState(const QJsonObject &data)
{
    Q_UNUSED(data);
    if (m_forkSource.isEmpty())
        return;
    const QString sf = m_state ? m_state->sessionFile : QString();
    if (!sf.isEmpty() && sf != m_forkSource && QFileInfo::exists(sf)) {
        const QString oldPath = m_forkSource;
        const bool deleteOld = m_deleteForkSource;
        m_forkSource.clear();
        m_deleteForkSource = false;
        emit forkFinished(oldPath, sf, deleteOld);
    } else if (!sf.isEmpty() && sf == m_forkSource) {
        appendSystemMessage(T("派生会话未生成，已保留原会话", "Derived session was not created; kept the original session"), true);
        m_forkSource.clear();
        m_deleteForkSource = false;
    }
}

void ChatTab::requestModels()
{
    if (!m_rpc || !m_rpc->isRunning())
        return;
    m_rpc->request(QStringLiteral("get_available_models"), QJsonObject(), 10000,
                   [this](const PiRpc::Response &resp) {
        if (m_closing || !resp.success)
            return;
        const QJsonObject data = resp.data.toObject();
        const QJsonArray arr = data.value(QStringLiteral("models")).toArray();
        m_models.clear();
        for (const QJsonValue &v : arr) {
            if (!v.isObject())
                continue;
            const QJsonObject mo = v.toObject();
            const QString id = mo.value(QStringLiteral("id")).toString();
            if (id.isEmpty())
                continue;
            ModelItem item;
            item.id = id;
            item.provider = mo.value(QStringLiteral("provider")).toString();
            item.name = mo.value(QStringLiteral("name")).toString();
            if (item.name.isEmpty())
                item.name = id;
            m_models.push_back(item);
        }
        m_populatingControls = true;
        m_modelCombo->clear();
        for (const ModelItem &m : m_models) {
            const QString label = m.provider.isEmpty()
                ? m.name
                : QStringLiteral("%1 (%2/%3)").arg(m.name, m.provider, m.id);
            m_modelCombo->addItem(label);
        }
        m_populatingControls = false;
        syncToolbarControls();
    });
}

void ChatTab::requestThinkingLevels()
{
    if (!m_rpc || !m_rpc->isRunning())
        return;
    m_rpc->request(QStringLiteral("get_available_thinking_levels"), QJsonObject(), 10000,
                   [this](const PiRpc::Response &resp) {
        if (m_closing || !resp.success)
            return;
        const QJsonObject data = resp.data.toObject();
        const QJsonArray arr = data.value(QStringLiteral("levels")).toArray();
        QStringList levels;
        for (const QJsonValue &v : arr) {
            if (!v.isString())
                continue;
            const QString lvl = v.toString();
            if (!lvl.isEmpty() && !levels.contains(lvl))
                levels << lvl;
        }
        if (levels.isEmpty())
            levels << QStringLiteral("off");
        m_thinkingLevels = levels;
        m_populatingControls = true;
        m_thinkingCombo->clear();
        m_thinkingCombo->addItems(levels);
        m_populatingControls = false;
        syncToolbarControls();
    });
}

void ChatTab::requestStats()
{
    if (!m_rpc || !m_rpc->isRunning())
        return;
    m_rpc->request(QStringLiteral("get_session_stats"), QJsonObject(), 10000,
                   [this](const PiRpc::Response &resp) {
        if (m_closing || !resp.success)
            return;
        const QJsonObject data = resp.data.toObject();
        const QJsonObject tokens = data.value(QStringLiteral("tokens")).toObject();
        const qint64 total = static_cast<qint64>(tokens.value(QStringLiteral("total")).toDouble());
        const qint64 input = static_cast<qint64>(tokens.value(QStringLiteral("input")).toDouble());
        const qint64 output = static_cast<qint64>(tokens.value(QStringLiteral("output")).toDouble());
        const double cost = data.value(QStringLiteral("cost")).toDouble();
        QString text = QStringLiteral("tok %1 (in %2 / out %3) · $%4")
                           .arg(total).arg(input).arg(output)
                           .arg(cost, 0, 'f', 4);
        const QJsonObject ctx = data.value(QStringLiteral("contextUsage")).toObject();
        const QJsonValue tokensVal = ctx.value(QStringLiteral("tokens"));
        const QJsonValue windowVal = ctx.value(QStringLiteral("contextWindow"));
        const QJsonValue percentVal = ctx.value(QStringLiteral("percent"));
        qint64 ctxTokens = -1;
        qint64 ctxWindow = 0;
        double pct = 0.0;
        if (tokensVal.isDouble())
            ctxTokens = static_cast<qint64>(tokensVal.toDouble());
        if (windowVal.isDouble())
            ctxWindow = static_cast<qint64>(windowVal.toDouble());
        if (percentVal.isDouble())
            pct = percentVal.toDouble();
        if (ctxTokens >= 0 && ctxWindow > 0 && pct <= 0.0)
            pct = 100.0 * static_cast<double>(ctxTokens) / static_cast<double>(ctxWindow);

        if (!ctx.isEmpty()) {
            const QString tokensText = tokensVal.isDouble() ? QString::number(ctxTokens)
                                                             : QStringLiteral("null");
            const QString windowText = windowVal.isDouble() ? QString::number(ctxWindow)
                                                             : QStringLiteral("null");
            const QString percentText = percentVal.isDouble()
                                            ? QString::number(pct, 'f', 1)
                                            : QStringLiteral("null");
            logInfo(QStringLiteral("contextUsage: tokens=%1 contextWindow=%2 percent=%3")
                        .arg(tokensText, windowText, percentText));
        }

        const bool nearLimit = ctxTokens >= 0 && ctxWindow > 0 && pct >= 80.0;
        if (pct > 0.0)
            text += QStringLiteral(" · ctx %1%").arg(pct, 0, 'f', 0);
        if (nearLimit)
            text += QStringLiteral(" ⚠");
        if (m_statsLabel) {
            if (nearLimit) {
                m_statsLabel->setToolTip(
                    T("当前上下文已使用 %1 / %2 tokens（%3%），接近模型上限。请提前压缩上下文或切换模型。",
                      "Current context uses %1 / %2 tokens (%3%), close to the model limit. Compact early or switch models.")
                        .arg(ctxTokens).arg(ctxWindow).arg(pct, 0, 'f', 1));
            } else {
                m_statsLabel->setToolTip(T("会话 token / 成本统计", "Session token / cost stats"));
            }
            m_statsLabel->setText(text);
        }

        if (ctxTokens >= 0 && ctxWindow > 0) {
            const int level = pct >= 90.0 ? 2 : (pct >= 80.0 ? 1 : 0);
            if (level > m_lastContextWarningLevel) {
                m_lastContextWarningLevel = level;
                const QString warning =
                    level >= 2
                        ? T("⚠ 上下文已使用 %1 / %2 tokens（%3%），非常接近模型上限。请立即压缩上下文、切换更大上下文模型，或新建会话，避免后续压缩失败。",
                            "⚠ Context uses %1 / %2 tokens (%3%), very close to the model limit. Compact now, switch to a larger-context model, or start a new session to avoid compaction failure.")
                              .arg(ctxTokens).arg(ctxWindow).arg(pct, 0, 'f', 1)
                        : T("⚠ 上下文已使用 %1 / %2 tokens（%3%），已接近模型上限。建议提前压缩上下文，或准备切换模型/新建会话。",
                            "⚠ Context uses %1 / %2 tokens (%3%), approaching the model limit. Consider compacting early or switching models / starting a new session.")
                              .arg(ctxTokens).arg(ctxWindow).arg(pct, 0, 'f', 1);
                appendSystemMessage(warning);
                logWarning(QStringLiteral("上下文接近模型上限: tokens=%1 contextWindow=%2 percent=%3")
                               .arg(ctxTokens).arg(ctxWindow).arg(pct, 0, 'f', 1));
            } else if (pct < 75.0 && m_lastContextWarningLevel > 0) {
                m_lastContextWarningLevel = 0;
            }
        } else if (!ctx.isEmpty() && (!tokensVal.isDouble() || tokensVal.isNull())) {
            // After compaction or before the first usage report, reset so a
            // future crossing of the threshold warns again.
            m_lastContextWarningLevel = 0;
        }
    });
}

void ChatTab::requestCommands()
{
    if (!m_rpc || !m_rpc->isRunning())
        return;
    m_rpc->request(QStringLiteral("get_commands"), QJsonObject(), 10000,
                   [this](const PiRpc::Response &resp) {
        if (m_closing || !resp.success)
            return;
        const QJsonArray arr = resp.data.toObject()
                                   .value(QStringLiteral("commands")).toArray();
        m_commandNames.clear();
        for (const QJsonValue &v : arr) {
            if (!v.isObject())
                continue;
            const QString name = v.toObject().value(QStringLiteral("name")).toString();
            if (!name.isEmpty())
                m_commandNames << name;
        }
    });
}

void ChatTab::syncToolbarControls()
{
    if (!m_state)
        return;
    m_populatingControls = true;
    if (m_modelCombo) {
        int pick = -1;
        for (int i = 0; i < m_models.size(); ++i) {
            if (m_models.at(i).id == m_state->modelId &&
                (m_state->provider.isEmpty() || m_models.at(i).provider == m_state->provider)) {
                pick = i;
                break;
            }
        }
        if (pick < 0) {
            for (int i = 0; i < m_models.size(); ++i) {
                if (m_models.at(i).id == m_state->modelId) {
                    pick = i;
                    break;
                }
            }
        }
        if (pick >= 0)
            m_modelCombo->setCurrentIndex(pick);
    }
    if (m_thinkingCombo && !m_state->thinkingLevel.isEmpty()) {
        int idx = m_thinkingLevels.indexOf(m_state->thinkingLevel);
        if (idx < 0)
            idx = m_thinkingLevels.indexOf(QStringLiteral("off"));
        if (idx < 0 && m_thinkingCombo->count() > 0)
            idx = 0;
        if (idx >= 0)
            m_thinkingCombo->setCurrentIndex(idx);
    }
    if (m_autoCompactCheck)
        m_autoCompactCheck->setChecked(m_state->autoCompaction);
    if (m_autoRetryCheck)
        m_autoRetryCheck->setChecked(m_state->autoRetry);
    m_populatingControls = false;
}

void ChatTab::onModelChanged(int index)
{
    if (m_populatingControls || index < 0 || index >= m_models.size())
        return;
    if (!m_rpc || !m_rpc->isRunning())
        return;
    const ModelItem item = m_models.at(index);
    if (item.id == m_state->modelId && item.provider == m_state->provider)
        return;
    QJsonObject payload;
    payload.insert(QStringLiteral("provider"), item.provider);
    payload.insert(QStringLiteral("modelId"), item.id);
    m_rpc->request(QStringLiteral("set_model"), payload, 30000,
                   [this, item](const PiRpc::Response &resp) {
        if (m_closing)
            return;
        if (!resp.success) {
            appendSystemMessage(T("切换模型失败: ", "Failed to switch model: ") + resp.error, true);
            syncToolbarControls();
            return;
        }
        m_state->provider = item.provider;
        m_state->modelId = item.id;
        m_config.modelProvider = item.provider;
        m_config.modelId = item.id;
        emit configChanged();
        requestState();
        requestThinkingLevels();
        requestStats();
        syncToolbarControls();
    });
}

void ChatTab::onThinkingChanged(int index)
{
    if (m_populatingControls || index < 0 || index >= m_thinkingLevels.size())
        return;
    if (!m_rpc || !m_rpc->isRunning())
        return;
    const QString level = m_thinkingLevels.at(index);
    if (level == m_state->thinkingLevel)
        return;
    QJsonObject payload;
    payload.insert(QStringLiteral("level"), level);
    m_rpc->request(QStringLiteral("set_thinking_level"), payload, 30000,
                   [this, level](const PiRpc::Response &resp) {
        if (m_closing)
            return;
        if (!resp.success) {
            appendSystemMessage(T("切换思考等级失败: ", "Failed to switch thinking level: ") + resp.error, true);
            syncToolbarControls();
            return;
        }
        m_state->thinkingLevel = level;
        m_config.thinkingLevel = level;
        emit configChanged();
        syncToolbarControls();
    });
}

void ChatTab::onAutoCompactionToggled(bool checked)
{
    if (m_populatingControls || !m_rpc || !m_rpc->isRunning())
        return;
    QJsonObject payload;
    payload.insert(QStringLiteral("enabled"), checked);
    m_rpc->request(QStringLiteral("set_auto_compaction"), payload, 30000,
                   [this, checked](const PiRpc::Response &resp) {
        if (m_closing)
            return;
        if (!resp.success) {
            appendSystemMessage(T("设置自动压缩失败: ", "Failed to set auto compaction: ") + resp.error, true);
            syncToolbarControls();
            return;
        }
        m_state->autoCompaction = checked;
    });
}

void ChatTab::onAutoRetryToggled(bool checked)
{
    if (m_populatingControls || !m_rpc || !m_rpc->isRunning())
        return;
    QJsonObject payload;
    payload.insert(QStringLiteral("enabled"), checked);
    m_rpc->request(QStringLiteral("set_auto_retry"), payload, 30000,
                   [this, checked](const PiRpc::Response &resp) {
        if (m_closing)
            return;
        if (!resp.success) {
            appendSystemMessage(T("设置自动重试失败: ", "Failed to set auto retry: ") + resp.error, true);
            syncToolbarControls();
            return;
        }
        m_state->autoRetry = checked;
    });
}

QString ChatTab::promptText() const
{
    return m_composer ? m_composer->toPlainText() : QString();
}

void ChatTab::historyRecord(const QString &text)
{
    if (text.isEmpty())
        return;
    if (m_inputHistory.isEmpty() || m_inputHistory.last() != text) {
        m_inputHistory.append(text);
        while (m_inputHistory.size() > 200)
            m_inputHistory.removeFirst();
    }
    m_historyPos = m_inputHistory.size();
    m_historyDraft.clear();
}

void ChatTab::historyPrev()
{
    if (m_inputHistory.isEmpty())
        return;
    if (m_historyPos >= m_inputHistory.size()) {
        m_historyDraft = promptText();
        m_historyPos = m_inputHistory.size();
    }
    if (m_historyPos > 0)
        --m_historyPos;
    if (m_composer)
        m_composer->setPlainText(m_inputHistory.at(m_historyPos));
}

void ChatTab::historyNext()
{
    if (m_inputHistory.isEmpty())
        return;
    int pos = m_historyPos;
    if (pos < m_inputHistory.size())
        ++pos;
    m_historyPos = pos;
    if (m_composer) {
        if (pos >= m_inputHistory.size())
            m_composer->setPlainText(m_historyDraft);
        else
            m_composer->setPlainText(m_inputHistory.at(pos));
    }
}

bool ChatTab::tryCompleteCommand()
{
    if (m_commandNames.isEmpty() || !m_composer)
        return false;
    const QString text = m_composer->toPlainText();
    if (!text.startsWith(QLatin1Char('/')) || text.contains(QLatin1Char('\n')) ||
        text.contains(QLatin1Char(' ')))
        return false;
    QStringList matches;
    for (const QString &name : m_commandNames) {
        const QString full = QLatin1Char('/') + name;
        if (full.startsWith(text))
            matches << full;
    }
    if (matches.isEmpty())
        return false;
    QString replacement = matches.first();
    if (matches.size() > 1) {
        int common = matches.first().size();
        for (int i = 1; i < matches.size(); ++i) {
            const QString &other = matches.at(i);
            int j = 0;
            while (j < common && j < other.size() &&
                   matches.first().at(j) == other.at(j))
                ++j;
            common = j;
        }
        if (common > text.size())
            replacement = matches.first().left(common);
    }
    m_composer->setPlainText(replacement);
    m_composer->moveCursor(QTextCursor::End);
    if (matches.size() > 1) {
        QStringList shown = matches.mid(0, 12);
        QString msg = T("[补全] ", "[Completion] ") + shown.join(QLatin1Char(' '));
        if (matches.size() > 12)
            msg += QStringLiteral(" …");
        emit notifyMessage(msg, QStringLiteral("status"));
    }
    return true;
}

void ChatTab::showPasteMenu()
{
    if (!m_clipHistory) {
        if (QClipboard *cb = QApplication::clipboard()) {
            const QString text = cb->text();
            if (!text.isEmpty())
                insertComposerText(text);
        }
        return;
    }
    if (QClipboard *cb = QApplication::clipboard()) {
        const QString current = cb->text().trimmed();
        if (!current.isEmpty())
            m_clipHistory->pushText(current);
    }
    QMenu menu;
    QAction *titleAct = menu.addAction(T("剪贴板历史", "Clipboard history"));
    titleAct->setEnabled(false);
    const QStringList entries = m_clipHistory->entries();
    if (entries.isEmpty()) {
        QAction *empty = menu.addAction(T("暂无剪贴板历史", "No clipboard history"));
        empty->setEnabled(false);
    } else {
        for (const QString &entry : entries) {
            QAction *act = menu.addAction(ClipboardHistory::previewOf(entry));
            act->setToolTip(entry);
            connect(act, &QAction::triggered, this, [this, entry]() {
                insertComposerText(entry);
            });
        }
        menu.addSeparator();
        QAction *clearAct = menu.addAction(T("清空历史", "Clear history"));
        connect(clearAct, &QAction::triggered, m_clipHistory, &ClipboardHistory::clear);
    }
    menu.exec(QCursor::pos());
}

} // namespace ada
