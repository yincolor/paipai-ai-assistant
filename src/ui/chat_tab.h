#pragma once

#include "core/attachments.h"
#include "core/chat_model.h"
#include "core/config.h"
#include "core/pi_rpc.h"
#include "core/session_history.h"
#include "core/session_state.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QWidget>

#include <memory>
#include <vector>

class QHBoxLayout;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTimer;
class QWidget;

namespace ada {

class BashPanel;
class VirtualChatView;

class ChatTab : public QWidget {
    Q_OBJECT
public:
    explicit ChatTab(const AppConfig &config, const QString &sessionPath = QString(),
                     QWidget *parent = nullptr);
    ~ChatTab() override;

    void start();
    void stop();
    void focusComposer();

    QString title() const { return m_title; }
    QString sessionPath() const { return m_sessionPath; }
    bool isAgentRunning() const { return m_state && m_state->isRunning(); }
    bool isProcessRunning() const { return m_rpc && m_rpc->isRunning(); }
    ChatList *chatList() const { return m_list; }
    VirtualChatView *chatView() const { return m_chat; }
    void sendPrompt();
    void loadHistoryTail();
    void renameSession(const QString &name);
    void setPromptText(const QString &text);
    void restartPi();
    bool addAttachment(const QString &path, QString *errorOut = nullptr);
    int attachmentCount() const { return static_cast<int>(m_attachments.size()); }

signals:
    void titleChanged(const QString &title);
    void sessionPathChanged(const QString &path);
    void runningChanged(bool running);
    void notifyMessage(const QString &message, const QString &type);
    void requestCloseTab(ChatTab *tab);
    void sessionRenamed(const QString &path, const QString &name);

protected:
    bool eventFilter(QObject *obj, QEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private slots:
    void onLoadOlder();
    void onSendClicked();
    void onAbortClicked();
    void onBashRunRequested(const QString &command, bool excludeFromContext);
    void onBashAbortRequested();
    void onProcessExited(bool normal, int exitCode);

private:
    void buildUi();
    void startPi(const QString &sessionPath);
    void requestState();
    void onEvent(const QJsonObject &record);
    void handleExtensionUiRequest(const QJsonObject &record);
    void handleAssistantMessageEnd(const QJsonObject &message);
    void updateStreamMessage();
    void updateUi();
    void refreshTitle();
    void appendSystemMessage(const QString &text, bool error = false);
    ChatMessagePtr convertHistoryItem(const std::shared_ptr<HistoryItem> &item);
    void updateBashFromResponse(const QString &requestId, const PiRpc::Response &resp);
    void sendExtensionResponse(const QString &id, const QJsonObject &payload);
    void addFileReference(const QString &path);
    void rebuildAttachmentChips();
    void clearAttachments();
    void removeAttachment(int index);
    void insertComposerText(const QString &text);

    AppConfig m_config;
    std::shared_ptr<SessionState> m_state;
    PiRpc *m_rpc = nullptr;
    ChatList *m_list = nullptr;
    VirtualChatView *m_chat = nullptr;
    BashPanel *m_bash = nullptr;
    QPlainTextEdit *m_composer = nullptr;
    QWidget *m_attachBar = nullptr;
    QHBoxLayout *m_attachLayout = nullptr;
    std::vector<Attachment> m_attachments;
    QPushButton *m_sendButton = nullptr;
    QPushButton *m_abortButton = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_modelLabel = nullptr;
    QLabel *m_thinkingLabel = nullptr;
    QLabel *m_cwdLabel = nullptr;

    QString m_sessionPath;
    QString m_title = QStringLiteral("新会话");
    QString m_titleOverride;
    std::unique_ptr<HistoryCursor> m_history;
    std::shared_ptr<ChatMessage> m_streamMessage;
    bool m_loadingOlder = false;
    bool m_loadingHistory = false;
    bool m_closing = false;
    bool m_sendPending = false;

    QString m_bashRequestId;
    QElapsedTimer m_bashTimer;
    QTimer *m_streamTimer = nullptr;
};

} // namespace ada
