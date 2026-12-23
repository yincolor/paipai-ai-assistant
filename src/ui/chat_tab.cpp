#include "chat_tab.h"

#include "bash_panel.h"
#include "virtual_chat_view.h"

#include "core/session_store.h"
#include "core/util.h"

#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QDialog>
#include <QLineEdit>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QMimeData>
#include <QMimeDatabase>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

namespace ada {
namespace {
const int kInitialHistoryItems = 30;
const int kOlderBatch = 30;
const int kMaxHistoryLoaded = 300;
const int kMaxChatBubbles = 350;
}

ChatTab::ChatTab(const AppConfig &config, const QString &sessionPath, QWidget *parent)
    : QWidget(parent)
    , m_config(config)
    , m_state(std::make_shared<SessionState>())
    , m_sessionPath(sessionPath)
{
    m_rpc = new PiRpc(this);
    m_list = new ChatList(this);
    m_streamTimer = new QTimer(this);
    m_streamTimer->setSingleShot(true);
    connect(m_streamTimer, &QTimer::timeout, this, &ChatTab::updateStreamMessage);
    buildUi();

    connect(m_list, &ChatList::messageAppended, this, [this](int) {
        if (m_list->size() > kMaxChatBubbles) {
            // Trim from the top; the virtual view only holds visible widgets.
            while (m_list->size() > kMaxChatBubbles) {
                const ChatMessagePtr first = m_list->at(0);
                if (!m_list->remove(first))
                    break;
            }
        }
    });

    connect(m_rpc, &PiRpc::processExited, this, &ChatTab::onProcessExited);

    if (!m_sessionPath.isEmpty())
        loadHistoryTail();
    refreshTitle();
    updateUi();
}

ChatTab::~ChatTab()
{
    m_closing = true;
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
    m_statusLabel = new QLabel(QStringLiteral("状态: 空闲"), this);
    top->addWidget(m_statusLabel);
    m_modelLabel = new QLabel(this);
    top->addWidget(m_modelLabel);
    m_thinkingLabel = new QLabel(this);
    top->addWidget(m_thinkingLabel);
    m_cwdLabel = new QLabel(this);
    top->addWidget(m_cwdLabel, 1);
    m_abortButton = new QPushButton(QStringLiteral("中止"), this);
    m_abortButton->setEnabled(false);
    top->addWidget(m_abortButton);
    root->addLayout(top);

    m_chat = new VirtualChatView(m_list, this);
    root->addWidget(m_chat, 1);
    connect(m_chat, &VirtualChatView::loadOlderRequested, this, &ChatTab::onLoadOlder);

    m_attachBar = new QWidget(this);
    m_attachLayout = new QHBoxLayout(m_attachBar);
    m_attachLayout->setContentsMargins(0, 0, 0, 0);
    m_attachLayout->setSpacing(4);
    m_attachBar->hide();
    root->addWidget(m_attachBar);

    auto *toolRow = new QHBoxLayout();
    auto *imageBtn = new QPushButton(QStringLiteral("图片"), this);
    auto *fileBtn = new QPushButton(QStringLiteral("文件"), this);
    auto *clearBtn = new QPushButton(QStringLiteral("清空"), this);
    toolRow->addWidget(imageBtn);
    toolRow->addWidget(fileBtn);
    toolRow->addWidget(clearBtn);
    toolRow->addStretch(1);
    root->addLayout(toolRow);

    auto *composerRow = new QHBoxLayout();
    m_composer = new QPlainTextEdit(this);
    m_composer->setPlaceholderText(QStringLiteral("输入消息…（Enter 发送，Shift+Enter 换行）"));
    m_composer->setFixedHeight(74);
    m_composer->setAcceptDrops(false);
    m_composer->viewport()->setAcceptDrops(false);
    m_composer->installEventFilter(this);
    composerRow->addWidget(m_composer, 1);
    auto *buttons = new QVBoxLayout();
    m_sendButton = new QPushButton(QStringLiteral("发送"), this);
    buttons->addWidget(m_sendButton);
    buttons->addStretch(1);
    composerRow->addLayout(buttons);
    root->addLayout(composerRow);

    m_bash = new BashPanel(this);
    root->addWidget(m_bash);

    connect(m_sendButton, &QPushButton::clicked, this, &ChatTab::onSendClicked);
    connect(m_abortButton, &QPushButton::clicked, this, &ChatTab::onAbortClicked);
    connect(imageBtn, &QPushButton::clicked, this, [this]() {
        const QStringList files = QFileDialog::getOpenFileNames(
            this, QStringLiteral("选择图片"), QString(),
            QStringLiteral("图片 (*.png *.jpg *.jpeg *.webp *.gif)"));
        for (const QString &path : files) {
            QString err;
            if (!addAttachment(path, &err))
                QMessageBox::warning(this, QStringLiteral("附件"), err);
        }
    });
    connect(fileBtn, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("选择文件"));
        if (!path.isEmpty())
            addFileReference(path);
    });
    connect(clearBtn, &QPushButton::clicked, this, [this]() {
        if (m_composer)
            m_composer->clear();
        clearAttachments();
    });
    setAcceptDrops(true);
    connect(m_bash, &BashPanel::runRequested, this, &ChatTab::onBashRunRequested);
    connect(m_bash, &BashPanel::abortRequested, this, &ChatTab::onBashAbortRequested);
}

bool ChatTab::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == m_composer && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            if (!(ke->modifiers() & Qt::ShiftModifier)) {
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
            appendSystemMessage(err.isEmpty() ? QStringLiteral("添加图片失败") : err, true);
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
            *errorOut = QStringLiteral("最多添加 4 张图片附件");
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
        rm->setText(QStringLiteral("×"));
        rm->setAutoRaise(true);
        connect(rm, &QToolButton::clicked, this, [this, i]() { removeAttachment(i); });
        lay->addWidget(label);
        lay->addWidget(rm);
        m_attachLayout->addWidget(chip);
    }
    m_attachLayout->addStretch(1);
    m_attachBar->setVisible(!m_attachments.empty());
}

void ChatTab::focusComposer()
{
    if (m_composer)
        m_composer->setFocus();
}

void ChatTab::start()
{
    m_rpc->setEventCallback([this](const QJsonObject &obj) { onEvent(obj); });
    startPi(m_sessionPath);
}

void ChatTab::stop()
{
    m_closing = true;
    if (m_rpc) {
        m_rpc->setEventCallback({});
        m_rpc->stop(300);
    }
}

void ChatTab::startPi(const QString &sessionPath)
{
    QStringList parts = QProcess::splitCommand(m_config.piCommand.trimmed());
    if (parts.isEmpty())
        parts << QStringLiteral("pi");
    const QString program = parts.takeFirst();
    QStringList args = parts;
    args << QStringLiteral("--mode") << QStringLiteral("rpc");
    if (!sessionPath.isEmpty())
        args << QStringLiteral("--session") << sessionPath;
    QString cwd = m_config.cwd.trimmed();
    if (cwd.isEmpty() || !QDir(cwd).exists())
        cwd = QDir::currentPath();

    QString err;
    if (!m_rpc->start(program, args, cwd, &err)) {
        appendSystemMessage(QStringLiteral("启动 pi 失败: ") + err, true);
        updateUi();
        return;
    }
    updateUi();
    requestState();
}

void ChatTab::requestState()
{
    m_rpc->request(QStringLiteral("get_state"), QJsonObject(), 10000,
                   [this](const PiRpc::Response &resp) {
        if (m_closing)
            return;
        if (!resp.success) {
            appendSystemMessage(QStringLiteral("get_state 失败: ") + resp.error, true);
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
        refreshTitle();
        updateUi();
    });
}

void ChatTab::updateUi()
{
    if (!m_state || !m_rpc)
        return;
    const bool running = m_state->isRunning();
    if (m_statusLabel)
        m_statusLabel->setText(running ? QStringLiteral("状态: 运行中") : QStringLiteral("状态: 空闲"));
    if (m_abortButton)
        m_abortButton->setEnabled(running);
    if (m_sendButton)
        m_sendButton->setEnabled(m_rpc->isRunning() && !running && !m_sendPending);
    if (m_modelLabel) {
        QString model;
        if (!m_state->provider.isEmpty())
            model = m_state->provider + QLatin1Char('/');
        model += m_state->modelId;
        m_modelLabel->setText(model.isEmpty() ? QStringLiteral("模型: -")
                                              : QStringLiteral("模型: ") + model);
    }
    if (m_thinkingLabel)
        m_thinkingLabel->setText(QStringLiteral("思考: ") +
                                 (m_state->thinkingLevel.isEmpty() ? QStringLiteral("-")
                                                                   : m_state->thinkingLevel));
    if (m_cwdLabel) {
        QString cwd = m_config.cwd;
        if (cwd.isEmpty())
            cwd = QDir::currentPath();
        m_cwdLabel->setText(cwd);
    }
    emit runningChanged(running);
}

void ChatTab::refreshTitle()
{
    QString title = m_titleOverride;
    if (title.isEmpty() && !m_state->sessionName.isEmpty())
        title = m_state->sessionName;
    if (title.isEmpty() && !m_sessionPath.isEmpty()) {
        SessionInfo info;
        if (SessionStore::parseFile(m_sessionPath, &info))
            title = info.displayName();
    }
    if (title.isEmpty()) {
        for (int i = 0; i < m_list->size(); ++i) {
            ChatMessagePtr m = m_list->at(i);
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
        title = QStringLiteral("新会话");
    if (title != m_title) {
        m_title = title;
        emit titleChanged(m_title);
    }
}

void ChatTab::appendSystemMessage(const QString &text, bool error)
{
    auto msg = std::make_shared<ChatMessage>();
    msg->role = MsgRole::System;
    msg->text = error ? QStringLiteral("[错误] ") + text : text;
    m_list->append(msg);
}

ChatMessagePtr ChatTab::convertHistoryItem(const std::shared_ptr<HistoryItem> &item)
{
    auto msg = std::make_shared<ChatMessage>();
    if (!item) {
        msg->role = MsgRole::System;
        return msg;
    }
    switch (item->kind) {
    case HistoryKind::User:
        msg->role = MsgRole::User;
        msg->text = item->text;
        break;
    case HistoryKind::Assistant:
        msg->role = MsgRole::Assistant;
        msg->text = item->text;
        msg->thinking = item->thinking;
        break;
    case HistoryKind::Tool:
        msg->role = MsgRole::Tool;
        msg->toolTitle = item->toolTitle;
        msg->toolBody = item->toolBody;
        msg->toolError = item->toolPhase == ToolPhase::ResultError;
        break;
    }
    return msg;
}

void ChatTab::loadHistoryTail()
{
    if (m_sessionPath.isEmpty() || !QFileInfo::exists(m_sessionPath))
        return;
    m_loadingHistory = true;
    auto cursor = std::make_unique<HistoryCursor>(m_sessionPath);
    if (!cursor->isValid()) {
        m_loadingHistory = false;
        return;
    }
    m_history = std::move(cursor);
    const auto items = m_history->load(kInitialHistoryItems);
    for (const auto &it : items)
        m_list->append(convertHistoryItem(it));
    m_loadingHistory = false;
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

void ChatTab::onLoadOlder()
{
    if (m_loadingOlder || m_loadingHistory || !m_history || m_history->atEof())
        return;
    if (m_list->size() >= kMaxHistoryLoaded)
        return;
    m_loadingOlder = true;
    const int remain = kMaxHistoryLoaded - m_list->size();
    const int take = qMin(kOlderBatch, remain);
    const auto items = m_history->load(take);
    if (!items.isEmpty()) {
        QVector<ChatMessagePtr> msgs;
        for (const auto &it : items)
            msgs.push_back(convertHistoryItem(it));
        m_list->prepend(msgs);
    }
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
    m_closing = false;
    if (m_streamTimer)
        m_streamTimer->stop();
    m_streamMessage.reset();
    m_sendPending = false;
    m_state = std::make_shared<SessionState>();
    m_rpc->setEventCallback([this](const QJsonObject &obj) { onEvent(obj); });
    startPi(m_sessionPath);
}

void ChatTab::onSendClicked()
{
    sendPrompt();
}

void ChatTab::sendPrompt()
{
    if (!m_rpc || !m_rpc->isRunning()) {
        appendSystemMessage(QStringLiteral("pi 进程未运行"), true);
        return;
    }
    if (m_sendPending || m_state->isRunning()) {
        appendSystemMessage(QStringLiteral("当前正在处理上一条消息，请等待或中止"), true);
        return;
    }
    const QString text = m_composer ? m_composer->toPlainText().trimmed() : QString();
    if (text.isEmpty() && m_attachments.empty())
        return;
    const QString messageText = text.isEmpty() ? QStringLiteral("请看图片") : text;
    if (m_composer)
        m_composer->clear();

    auto msg = std::make_shared<ChatMessage>();
    msg->role = MsgRole::User;
    msg->text = messageText;
    m_list->append(msg);
    if (m_chat)
        m_chat->scrollToBottom();
    refreshTitle();

    m_sendPending = true;
    m_state->status = AgentStatus::Running;
    updateUi();
    QJsonObject payload;
    payload.insert(QStringLiteral("message"), messageText);
    if (!m_attachments.empty()) {
        QJsonArray images;
        for (const Attachment &att : m_attachments) {
            QJsonObject img;
            img.insert(QStringLiteral("type"), QStringLiteral("image"));
            img.insert(QStringLiteral("data"), QString::fromLatin1(att.base64));
            img.insert(QStringLiteral("mimeType"), att.mime);
            images.append(img);
        }
        payload.insert(QStringLiteral("images"), images);
    }
    clearAttachments();
    const bool ok = m_rpc->request(QStringLiteral("prompt"), payload, 30000,
                                   [this](const PiRpc::Response &resp) {
        m_sendPending = false;
        if (m_closing)
            return;
        if (!resp.success) {
            m_state->status = AgentStatus::Idle;
            appendSystemMessage(QStringLiteral("发送失败: ") + resp.error, true);
        }
        updateUi();
    });
    if (!ok) {
        m_sendPending = false;
        m_state->status = AgentStatus::Idle;
        appendSystemMessage(QStringLiteral("发送失败: 进程不可用"), true);
        updateUi();
    }
}

void ChatTab::renameSession(const QString &name)
{
    if (!m_rpc || !m_rpc->isRunning()) {
        emit notifyMessage(QStringLiteral("重命名失败: pi 进程未运行"), QStringLiteral("error"));
        return;
    }
    QJsonObject payload;
    payload.insert(QStringLiteral("name"), name);
    m_rpc->request(QStringLiteral("set_session_name"), payload, 10000,
                   [this, name](const PiRpc::Response &resp) {
        if (m_closing)
            return;
        if (!resp.success) {
            emit notifyMessage(QStringLiteral("重命名失败: ") + resp.error, QStringLiteral("error"));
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
    if (!m_rpc || !m_state->isRunning())
        return;
    m_rpc->request(QStringLiteral("abort"), QJsonObject(), 10000,
                   [this](const PiRpc::Response &resp) {
        if (!resp.success && !m_closing)
            appendSystemMessage(QStringLiteral("中止失败: ") + resp.error, true);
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
    if (!m_streamMessage) {
        m_streamMessage = std::make_shared<ChatMessage>();
        m_streamMessage->role = MsgRole::Assistant;
        m_streamMessage->streaming = true;
        m_list->append(m_streamMessage);
    }
    m_streamMessage->text = text;
    m_streamMessage->thinking = thinking;
    m_streamMessage->cachedHtml.clear();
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
            m_streamMessage->cachedHtml.clear();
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
        updateUi();
    } else if (type == QLatin1String("message_start")) {
        const QJsonObject msg = record.value(QStringLiteral("message")).toObject();
        if (msg.value(QStringLiteral("role")).toString() == QLatin1String("assistant")) {
            if (m_streamTimer)
                m_streamTimer->stop();
            m_streamMessage.reset();
        }
        updateUi();
    } else if (type == QLatin1String("message_update")) {
        if (m_streamTimer && !m_streamTimer->isActive())
            m_streamTimer->start(25);
    } else if (type == QLatin1String("message_end")) {
        const QJsonObject msg = record.value(QStringLiteral("message")).toObject();
        if (msg.value(QStringLiteral("role")).toString() == QLatin1String("assistant")) {
            if (m_streamTimer)
                m_streamTimer->stop();
            handleAssistantMessageEnd(msg);
            if (m_chat && m_chat->isStickBottom())
                m_chat->scrollToBottom();
        }
    } else if (type == QLatin1String("agent_settled")) {
        updateUi();
    } else if (type == QLatin1String("thinking_level_changed") ||
               type == QLatin1String("model_change") ||
               type == QLatin1String("model_changed")) {
        updateUi();
    } else if (type == QLatin1String("tool_execution_start")) {
        const QString name = record.value(QStringLiteral("toolName")).toString();
        QString title = name.isEmpty() ? QStringLiteral("?") : name;
        const QString argsText = compactJson(record.value(QStringLiteral("args")));
        if (!argsText.isEmpty())
            title += QLatin1Char(' ') + argsText;
        auto msg = std::make_shared<ChatMessage>();
        msg->role = MsgRole::Tool;
        msg->toolTitle = title;
        m_list->append(msg);
        if (m_streamMessage)
            m_streamMessage.reset();
    } else if (type == QLatin1String("tool_execution_end")) {
        const QString name = record.value(QStringLiteral("toolName")).toString();
        const bool isError = record.value(QStringLiteral("isError")).toBool();
        const qint64 duration = record.contains(QStringLiteral("durationMs"))
                                    ? static_cast<qint64>(record.value(QStringLiteral("durationMs")).toDouble())
                                    : -1;
        QString title = (name.isEmpty() ? QStringLiteral("?") : name) +
                        (isError ? QStringLiteral(" 失败") : QStringLiteral(" 完成"));
        if (duration >= 0)
            title += QStringLiteral(" (%1ms)").arg(duration);
        QString body;
        const QJsonObject result = record.value(QStringLiteral("result")).toObject();
        if (!result.isEmpty()) {
            QString text;
            SessionState::extractMessageContent(result, &text, nullptr);
            body = text;
        }
        auto msg = std::make_shared<ChatMessage>();
        msg->role = MsgRole::Tool;
        msg->toolTitle = title;
        msg->toolBody = body;
        msg->toolError = isError;
        m_list->append(msg);
    } else if (type == QLatin1String("bash_execution_update")) {
        const QString id = record.value(QStringLiteral("id")).toString();
        const QString delta = record.value(QStringLiteral("delta")).toString();
        if (!m_bashRequestId.isEmpty() && id != m_bashRequestId)
            return;
        if (m_bash)
            m_bash->appendOutput(delta, true);
    } else if (type == QLatin1String("extension_ui_request")) {
        handleExtensionUiRequest(record);
    } else if (type == QLatin1String("extension_error")) {
        const QString em = record.value(QStringLiteral("error")).toString();
        appendSystemMessage(QStringLiteral("扩展错误: ") + (em.isEmpty() ? QStringLiteral("?") : em), true);
    } else if (type == QLatin1String("auto_retry_start")) {
        const QString em = record.value(QStringLiteral("errorMessage")).toString();
        const int attempt = record.value(QStringLiteral("attempt")).toInt();
        const int maxAttempts = record.value(QStringLiteral("maxAttempts")).toInt();
        appendSystemMessage(QStringLiteral("重试 %1/%2: %3").arg(attempt).arg(maxAttempts).arg(em));
    } else if (type == QLatin1String("compaction_start")) {
        appendSystemMessage(QStringLiteral("压缩上下文…"));
    } else if (type == QLatin1String("compaction_end")) {
        const QString em = record.value(QStringLiteral("errorMessage")).toString();
        appendSystemMessage(em.isEmpty() ? QStringLiteral("上下文压缩完成")
                                         : QStringLiteral("压缩失败: ") + em, !em.isEmpty());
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
    if (normal)
        appendSystemMessage(QStringLiteral("[PI 进程退出，退出码 %1]").arg(exitCode), exitCode != 0);
    else
        appendSystemMessage(QStringLiteral("[PI 进程异常退出]"), true);
    const QString se = m_rpc ? m_rpc->stderrTail().trimmed() : QString();
    if (!se.isEmpty())
        appendSystemMessage(QStringLiteral("[PI 错误输出]\n") + se, true);
    m_sendPending = false;
    m_state->status = AgentStatus::Idle;
    updateUi();
}

void ChatTab::onBashRunRequested(const QString &command, bool excludeFromContext)
{
    if (!m_rpc || !m_rpc->isRunning()) {
        appendSystemMessage(QStringLiteral("bash 失败: pi 进程未运行"), true);
        return;
    }
    QJsonObject payload;
    payload.insert(QStringLiteral("command"), command);
    payload.insert(QStringLiteral("excludeFromContext"), excludeFromContext);
    m_bashTimer.start();
    if (m_bash)
        m_bash->setRunning(true);
    QString id;
    const bool ok = m_rpc->request(QStringLiteral("bash"), payload, 0,
                                   [this](const PiRpc::Response &resp) {
        updateBashFromResponse(QString(), resp);
    }, &id);
    if (ok) {
        m_bashRequestId = id;
    } else {
        if (m_bash)
            m_bash->finishResponse(false, false, -1, false, QString(), QStringLiteral("发送失败"),
                                   m_bashTimer.elapsed(), QString());
        appendSystemMessage(QStringLiteral("bash 发送失败"), true);
    }
}

void ChatTab::updateBashFromResponse(const QString &requestId, const PiRpc::Response &resp)
{
    Q_UNUSED(requestId);
    const QJsonObject data = resp.data.toObject();
    const bool cancelled = data.value(QStringLiteral("cancelled")).toBool();
    const int exitCode = data.contains(QStringLiteral("exitCode"))
                             ? data.value(QStringLiteral("exitCode")).toInt()
                             : -1;
    const bool truncated = data.value(QStringLiteral("truncated")).toBool();
    const QString fullPath = data.value(QStringLiteral("fullOutputPath")).toString();
    const QString output = data.value(QStringLiteral("output")).toString();
    m_bashRequestId.clear();
    if (m_bash) {
        m_bash->finishResponse(resp.success, cancelled, exitCode, truncated,
                               fullPath, resp.error, m_bashTimer.elapsed(), output);
    }
    if (!resp.success && !m_closing)
        appendSystemMessage(QStringLiteral("bash 失败: ") + resp.error, true);
}

void ChatTab::onBashAbortRequested()
{
    if (!m_rpc || !m_rpc->isRunning())
        return;
    m_rpc->request(QStringLiteral("abort_bash"), QJsonObject(), 10000,
                   [this](const PiRpc::Response &resp) {
        if (!resp.success && !m_closing) {
            if (m_bash)
                m_bash->appendStatusLine(QStringLiteral("\n[中止失败: ") + resp.error + QStringLiteral("]\n"));
        }
    });
}

void ChatTab::sendExtensionResponse(const QString &id, const QJsonObject &payload)
{
    if (!m_rpc || id.isEmpty())
        return;
    m_rpc->sendRaw(QStringLiteral("extension_ui_response"), id, payload);
}

void ChatTab::handleExtensionUiRequest(const QJsonObject &record)
{
    const QString method = record.value(QStringLiteral("method")).toString();
    if (method == QLatin1String("notify")) {
        const QString msg = record.value(QStringLiteral("message")).toString();
        const QString ntype = record.value(QStringLiteral("notifyType")).toString();
        emit notifyMessage(msg, ntype);
        return;
    }
    if (method == QLatin1String("setTitle")) {
        const QString t = record.value(QStringLiteral("title")).toString();
        if (!t.isEmpty()) {
            m_titleOverride = t;
            refreshTitle();
        }
        return;
    }
    if (method == QLatin1String("set_editor_text")) {
        if (m_composer)
            m_composer->setPlainText(record.value(QStringLiteral("text")).toString());
        return;
    }
    if (method == QLatin1String("setStatus")) {
        const QString text = record.value(QStringLiteral("statusText")).toString();
        if (!text.isEmpty())
            emit notifyMessage(text, QStringLiteral("status"));
        return;
    }
    if (method == QLatin1String("setWidget"))
        return;

    const QString id = record.value(QStringLiteral("id")).toString();
    if (id.isEmpty())
        return;
    QJsonObject payload;
    if (method == QLatin1String("select")) {
        QStringList options;
        const QJsonArray arr = record.value(QStringLiteral("options")).toArray();
        for (const QJsonValue &v : arr) {
            if (v.isString())
                options << v.toString();
        }
        const QString title = record.value(QStringLiteral("title")).toString();
        bool ok = false;
        const QString choice = QInputDialog::getItem(this, title,
                                                     record.value(QStringLiteral("message")).toString(),
                                                     options, 0, false, &ok);
        if (ok) {
            payload.insert(QStringLiteral("value"), choice);
        } else {
            payload.insert(QStringLiteral("cancelled"), true);
        }
        sendExtensionResponse(id, payload);
    } else if (method == QLatin1String("confirm")) {
        const QString title = record.value(QStringLiteral("title")).toString();
        const QString message = record.value(QStringLiteral("message")).toString();
        const auto ans = QMessageBox::question(this, title, message,
                                               QMessageBox::Yes | QMessageBox::No,
                                               QMessageBox::Yes);
        payload.insert(QStringLiteral("confirmed"), ans == QMessageBox::Yes);
        sendExtensionResponse(id, payload);
    } else if (method == QLatin1String("input")) {
        const QString title = record.value(QStringLiteral("title")).toString();
        const QString placeholder = record.value(QStringLiteral("placeholder")).toString();
        bool ok = false;
        const QString value = QInputDialog::getText(this, title, placeholder,
                                                    QLineEdit::Normal, QString(), &ok);
        if (ok) {
            payload.insert(QStringLiteral("value"), value);
        } else {
            payload.insert(QStringLiteral("cancelled"), true);
        }
        sendExtensionResponse(id, payload);
    } else if (method == QLatin1String("editor")) {
        QDialog dlg(this);
        dlg.setWindowTitle(record.value(QStringLiteral("title")).toString());
        auto *lay = new QVBoxLayout(&dlg);
        auto *edit = new QPlainTextEdit(&dlg);
        edit->setPlainText(record.value(QStringLiteral("prefill")).toString());
        edit->setMinimumSize(420, 200);
        lay->addWidget(edit);
        auto *row = new QHBoxLayout();
        auto *cancel = new QPushButton(QStringLiteral("取消"), &dlg);
        auto *okBtn = new QPushButton(QStringLiteral("确定"), &dlg);
        row->addStretch(1);
        row->addWidget(cancel);
        row->addWidget(okBtn);
        lay->addLayout(row);
        connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
        connect(okBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
        if (dlg.exec() == QDialog::Accepted) {
            payload.insert(QStringLiteral("value"), edit->toPlainText());
        } else {
            payload.insert(QStringLiteral("cancelled"), true);
        }
        sendExtensionResponse(id, payload);
    } else {
        payload.insert(QStringLiteral("cancelled"), true);
        sendExtensionResponse(id, payload);
    }
}

} // namespace ada
