#pragma once

#include "core/attachments.h"
#include "core/chat_model.h"
#include "core/config.h"
#include "core/pi_rpc.h"
#include "core/session_history.h"
#include "core/session_state.h"

#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QPointer>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <memory>
#include <vector>

class QCheckBox;
class QComboBox;
class QDialog;
class QFrame;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTimer;
class QToolButton;
class QProgressBar;
class QStackedWidget;
class QWidget;

namespace ada {

class ClipboardHistory;
class VirtualChatView;

class ChatTab : public QWidget {
    Q_OBJECT
public:
    explicit ChatTab(const AppConfig &config, const QString &sessionPath = QString(),
                     QWidget *parent = nullptr, bool deferHistoryLoad = false,
                     const QString &initialTitle = QString());
    ~ChatTab() override;

    void start();
    void stop();
    void focusComposer();

    QString title() const { return m_title; }
    QString sessionPath() const { return m_sessionPath; }
    const AppConfig &config() const { return m_config; }
    bool isAgentRunning() const { return m_state && m_state->isRunning(); }
    bool isProcessRunning() const { return m_rpc && m_rpc->isRunning(); }
    ChatList *chatList() const { return m_list; }
    VirtualChatView *chatView() const { return m_chat; }
    void sendPrompt();
    void sendFollowUp();
    void compactContext();
    void clearQueuedMessages();
    void collapseAll();
    QString foldMode() const { return m_foldMode; }
    bool isHistoryLoading() const { return m_historyLoading; }
    QString sessionWorkingDirectory() const;
    bool hasConversationHistory() const;
    bool changeWorkingDirectory(const QString &dir);
    bool openTerminal();
    void abortAndClearQueue();
    void loadHistoryTail();
    void setHistoryLoading(bool loading);
    void beginDeferredHistoryLoad();
    void loadNextHistoryChunk();
    void renameSession(const QString &name);
    void setPromptText(const QString &text);
    QString promptText() const;
    void restartPi();
    void retranslateUi();
    void updateIcons();
    bool addAttachment(const QString &path, QString *errorOut = nullptr);
    int attachmentCount() const { return static_cast<int>(m_attachments.size()); }
    QString conversationMarkdown() const;
    void openFindBar();
    int findInChat(const QString &text);
    void findNext();
    void findPrevious();
    int findMatchCount() const { return m_findMatches.size(); }
    int currentFindRow() const;
    QString extensionStatusText() const;
    QString extensionWidgetText() const;
    int pendingExtensionDialogCount() const;
    bool isWaitingForExtension() const { return m_waitingForInteraction; }
    QStringList steeringQueue() const { return m_state ? m_state->steeringQueue : QStringList(); }
    QStringList followUpQueue() const { return m_state ? m_state->followUpQueue : QStringList(); }

    void setClipboardHistory(ClipboardHistory *history) { m_clipHistory = history; }
    void setForkSource(const QString &sourcePath, bool deleteOld);
    bool isForking() const { return !m_forkSource.isEmpty(); }

signals:
    void titleChanged(const QString &title);
    void sessionPathChanged(const QString &path);
    void runningChanged(bool running);
    void notifyMessage(const QString &message, const QString &type);
    void requestCloseTab(ChatTab *tab);
    void sessionRenamed(const QString &path, const QString &name);
    void configChanged();
    void extensionStatusChanged(const QString &text);
    void extensionInteractionChanged(bool waiting);
    void continueInDirectoryRequested(const QString &targetDir);
    void forkFinished(const QString &sourcePath, const QString &newPath,
                      bool deleteOld);
    void exportMarkdownRequested();
    void copyMarkdownRequested();

protected:
    bool eventFilter(QObject *obj, QEvent *event) override;
    void changeEvent(QEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private slots:
    void onLoadOlder();
    void onSendClicked();
    void onAbortClicked();
    void onCwdButtonClicked();
    void onProcessExited(bool normal, int exitCode);
    void onModelChanged(int index);
    void onThinkingChanged(int index);
    void onAutoCompactionToggled(bool checked);
    void onAutoRetryToggled(bool checked);

private:
    struct ModelItem {
        QString provider;
        QString id;
        QString name;
    };

    void buildUi();
    void startPi(const QString &sessionPath);
    void requestState();
    void requestModels();
    void requestThinkingLevels();
    void requestStats();
    void requestCommands();
    void onEvent(const QJsonObject &record);
    void handleExtensionUiRequest(const QJsonObject &record);
    void updateWaitingForInteraction();
    void handleAssistantMessageEnd(const QJsonObject &message);
    void updateStreamMessage();
    void updateComposerStyle();
    void updateUi();
    void syncToolbarControls();
    void refreshTitle();
    void appendSystemMessage(const QString &text, bool error = false);
    ChatMessagePtr convertHistoryItem(const HistoryItemPtr &item);
    ChatMessagePtr appendOrMergeToolMessage(const ChatMessagePtr &msg);
    ChatMessagePtr findPendingToolCard() const;
    void mergeToolCardData(const ChatMessagePtr &target, const ChatMessagePtr &source);
    void handleHistoryItems(const QVector<HistoryItemPtr> &items, bool prepend);
    bool expandErrorsByDefault() const { return m_foldMode != QLatin1String("collapsed"); }
    void sendExtensionResponse(const QString &id, const QJsonObject &payload);
    void sendInput(bool followUp);
    void rollbackFailedSend(const ChatMessagePtr &msg, const QString &originalText,
                            const std::vector<Attachment> &savedAttachments);
    void sendRenameRequest(const QString &name);
    void updateQueueUi();
    void restoreQueueFromResponse(const QJsonObject &data);
    void updateFindUi();
    void updateExtensionStatusUi();
    void updateCwdButton();
    void updateExtensionWidgetUi();
    void cancelPendingExtensionDialogs();
    void addFileReference(const QString &path);
    void rebuildAttachmentChips();
    void clearAttachments();
    void removeAttachment(int index);
    void insertComposerText(const QString &text);
    void historyRecord(const QString &text);
    void historyPrev();
    void historyNext();
    bool tryCompleteCommand();
    void showPasteMenu();
    void openForkState(const QJsonObject &data);

    AppConfig m_config;
    std::unique_ptr<SessionState> m_state;
    PiRpc *m_rpc = nullptr;
    ChatList *m_list = nullptr;
    VirtualChatView *m_chat = nullptr;
    QStackedWidget *m_chatStack = nullptr;
    QWidget *m_loadingPage = nullptr;
    QLabel *m_loadingLabel = nullptr;
    QProgressBar *m_loadingProgress = nullptr;
    QFrame *m_composerCard = nullptr;
    QPlainTextEdit *m_composer = nullptr;
    QWidget *m_attachBar = nullptr;
    QHBoxLayout *m_attachLayout = nullptr;
    std::vector<Attachment> m_attachments;
    QPushButton *m_sendButton = nullptr;
    QPushButton *m_abortButton = nullptr;
    QToolButton *m_imageButton = nullptr;
    QToolButton *m_fileButton = nullptr;
    QToolButton *m_pasteButton = nullptr;
    QToolButton *m_clearButton = nullptr;
    QPushButton *m_followUpButton = nullptr;
    QPushButton *m_collapseAllButton = nullptr;
    QPushButton *m_compactButton = nullptr;
    QToolButton *m_findButton = nullptr;
    QToolButton *m_terminalButton = nullptr;
    QWidget *m_queueBar = nullptr;
    QLabel *m_queueLabel = nullptr;
    QPushButton *m_clearQueueButton = nullptr;
    QWidget *m_extensionWidgetBar = nullptr;
    QLabel *m_extensionWidgetLabel = nullptr;
    QWidget *m_findBar = nullptr;
    QLineEdit *m_findEdit = nullptr;
    QLabel *m_findLabel = nullptr;
    QPushButton *m_findPrevButton = nullptr;
    QPushButton *m_findNextButton = nullptr;
    QPushButton *m_findCloseButton = nullptr;
    QComboBox *m_modelCombo = nullptr;
    QComboBox *m_thinkingCombo = nullptr;
    QCheckBox *m_autoCompactCheck = nullptr;
    QCheckBox *m_autoRetryCheck = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_statsLabel = nullptr;
    QLabel *m_extensionStatusLabel = nullptr;
    QToolButton *m_cwdButton = nullptr;
    QLabel *m_modelLabel = nullptr;
    QLabel *m_thinkingLabel = nullptr;

    QVector<ModelItem> m_models;
    QStringList m_thinkingLevels;
    QStringList m_commandNames;
    bool m_populatingControls = false;

    QStringList m_inputHistory;
    int m_historyPos = 0;
    QString m_historyDraft;

    ClipboardHistory *m_clipHistory = nullptr;

    QString m_sessionPath;
    QString m_initialTitle;
    QString m_title;
    QString m_titleOverride;
    QString m_forkSource;
    bool m_deleteForkSource = false;
    std::unique_ptr<HistoryCursor> m_history;
    std::shared_ptr<ChatMessage> m_streamMessage;
    QString m_lastStreamText;
    QString m_lastStreamThinking;
    bool m_loadingOlder = false;
    bool m_loadingHistory = false;
    bool m_historyLoading = false;
    int m_historyLoadItems = 0;
    bool m_stateReady = false;
    bool m_hasPendingRename = false;
    QString m_pendingRename;
    bool m_closing = false;
    bool m_sendPending = false;
    bool m_runningNotified = false;

    QVector<int> m_findMatches;
    int m_findIndex = -1;
    QMap<QString, QString> m_extensionStatuses;
    QMap<QString, QStringList> m_extensionWidgets;
    QVector<QPointer<QDialog>> m_extensionDialogs;
    bool m_waitingForInteraction = false;

    QTimer *m_streamTimer = nullptr;
    bool m_compactPending = false;
    int m_lastContextWarningLevel = 0;
    QString m_foldMode = QStringLiteral("errors");
    QHash<QString, ChatMessagePtr> m_toolCards;
    QHash<QString, qint64> m_toolStartMs;
};

} // namespace ada
