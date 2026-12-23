#pragma once

#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>

namespace ada {

enum class AgentStatus { Idle, Running, Settled };

class SessionState {
public:
    AgentStatus status = AgentStatus::Idle;
    bool aborted = false;
    bool compacting = false;
    bool autoCompaction = true;
    bool autoRetry = true;
    QString modelId;
    QString provider;
    QString sessionFile;
    QString sessionId;
    QString sessionName;
    QString thinkingLevel;
    QString lastError;
    QString streamText;
    QString streamThinking;
    QStringList steeringQueue;
    QStringList followUpQueue;

    void reset();
    void updateFromStateData(const QJsonObject &data);
    void handleEvent(const QJsonObject &record);

    bool isRunning() const { return status == AgentStatus::Running; }
    bool isSettled() const { return status == AgentStatus::Settled; }

    static void extractMessageContent(const QJsonObject &message,
                                      QString *text, QString *thinking);

private:
    struct Block {
        QString kind;
        QString text;
    };
    QMap<int, Block> m_blocks;
    void rebuildStream();
};

} // namespace ada
