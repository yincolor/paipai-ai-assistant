#pragma once

#include "chat_model.h"

#include <QByteArray>
#include <QJsonObject>
#include <QFile>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

namespace ada {

enum class HistoryKind { User, Assistant, Tool };
enum class ToolPhase { Run, Result, ResultError };

struct HistoryItem {
    HistoryKind kind = HistoryKind::Assistant;
    QString text;
    QString thinking;
    ToolPhase toolPhase = ToolPhase::Run;
    QString toolTitle;
    QString toolBody;
    QString toolCallId;
    qint64 toolDurationMs = -1;

    // Lazy history loading metadata. When lazy is true, text/thinking/toolBody
    // are intentionally left empty and loaded on demand from entryOffset.
    QString entryId;
    qint64 entryOffset = -1;
    int subIndex = -1;
    bool lazy = false;
    bool hasImage = false;
    int textLength = 0;
    int thinkingLength = 0;
    int toolBodyLength = 0;
};

using HistoryItemPtr = std::shared_ptr<HistoryItem>;

struct BranchInfo {
    QString leafId;
    QString preview;
    int messageCount = 0;
    bool active = false;
};

class SessionHistory {
public:
    static QVector<BranchInfo> branches(const QString &path);
    static QVector<HistoryItemPtr> branchItems(const QString &path,
                                               const QString &leafId);
    static QString activeLeafId(const QString &path);
};

// On-demand hydration for lazily loaded history messages.
void hydrateMessageText(const ChatMessagePtr &msg);
void hydrateMessageThinking(const ChatMessagePtr &msg);
void hydrateToolCall(const ChatMessagePtr &msg);
void hydrateToolResult(const ChatMessagePtr &msg);
void hydrateMessageAll(const ChatMessagePtr &msg);
void releaseLazyThinking(const ChatMessagePtr &msg);
void releaseLazyTool(const ChatMessagePtr &msg);

class HistoryCursor {
public:
    explicit HistoryCursor(const QString &path);
    ~HistoryCursor();

    bool isValid() const { return m_valid; }
    bool atEof() const;
    QVector<HistoryItemPtr> load(int maxItems, bool lazy = false);

private:
    bool readPrevLine(QByteArray *out, qint64 *lineStart = nullptr);
    void processEntryLine(const QJsonObject &root, qint64 lineStart,
                          QVector<HistoryItemPtr> &revItems, bool lazy);
    void appendMessageItems(const QJsonObject &msg, const QString &entryId,
                            qint64 entryOffset, bool lazy,
                            QVector<HistoryItemPtr> &items);

    QString m_path;
    QFile m_file;
    qint64 m_pos = 0;
    bool m_valid = false;
    bool m_initialized = false;
    bool m_eof = false;
    QString m_expectedId;
};

} // namespace ada
