#include "session_state.h"

#include "util.h"

#include <QJsonArray>
#include <QJsonValue>

namespace ada {

void SessionState::reset()
{
    status = AgentStatus::Idle;
    aborted = false;
    compacting = false;
    modelId.clear();
    provider.clear();
    sessionFile.clear();
    sessionId.clear();
    sessionName.clear();
    thinkingLevel.clear();
    lastError.clear();
    streamText.clear();
    streamThinking.clear();
    m_blocks.clear();
}

void SessionState::rebuildStream()
{
    QString text;
    QString thinking;
    for (auto it = m_blocks.constBegin(); it != m_blocks.constEnd(); ++it) {
        if (it.value().kind == QLatin1String("text"))
            text += it.value().text;
        else if (it.value().kind == QLatin1String("thinking"))
            thinking += it.value().text;
    }
    streamText = text;
    streamThinking = thinking;
}

void SessionState::updateFromStateData(const QJsonObject &data)
{
    const QJsonObject model = data.value(QStringLiteral("model")).toObject();
    if (!model.isEmpty()) {
        if (model.contains(QStringLiteral("id")))
            modelId = model.value(QStringLiteral("id")).toString();
        if (model.contains(QStringLiteral("provider")))
            provider = model.value(QStringLiteral("provider")).toString();
    }
    if (data.contains(QStringLiteral("modelId")))
        modelId = data.value(QStringLiteral("modelId")).toString();
    if (data.contains(QStringLiteral("provider")))
        provider = data.value(QStringLiteral("provider")).toString();
    if (data.contains(QStringLiteral("thinkingLevel")))
        thinkingLevel = data.value(QStringLiteral("thinkingLevel")).toString();
    if (data.contains(QStringLiteral("sessionFile")))
        sessionFile = data.value(QStringLiteral("sessionFile")).toString();
    if (data.contains(QStringLiteral("sessionId")))
        sessionId = data.value(QStringLiteral("sessionId")).toString();
    if (data.contains(QStringLiteral("sessionName")))
        sessionName = data.value(QStringLiteral("sessionName")).toString();
    if (data.contains(QStringLiteral("isCompacting")))
        compacting = data.value(QStringLiteral("isCompacting")).toBool();
    if (data.value(QStringLiteral("isStreaming")).toBool())
        status = AgentStatus::Running;
    else if (status == AgentStatus::Running)
        status = AgentStatus::Idle;
}

void SessionState::extractMessageContent(const QJsonObject &message,
                                         QString *text, QString *thinking)
{
    QString t;
    QString th;
    const QJsonValue content = message.value(QStringLiteral("content"));
    if (content.isString()) {
        t = content.toString();
    } else if (content.isArray()) {
        const QJsonArray arr = content.toArray();
        for (const QJsonValue &v : arr) {
            if (!v.isObject())
                continue;
            const QJsonObject block = v.toObject();
            const QString type = block.value(QStringLiteral("type")).toString();
            if (type == QLatin1String("text")) {
                t += block.value(QStringLiteral("text")).toString();
            } else if (type == QLatin1String("thinking")) {
                QString chunk = block.value(QStringLiteral("thinking")).toString();
                if (chunk.isEmpty() && block.value(QStringLiteral("text")).isString())
                    chunk = block.value(QStringLiteral("text")).toString();
                th += chunk;
            }
        }
    }
    if (text)
        *text = t;
    if (thinking)
        *thinking = th;
}

void SessionState::handleEvent(const QJsonObject &record)
{
    const QString type = record.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("agent_start")) {
        status = AgentStatus::Running;
        aborted = false;
        streamText.clear();
        streamThinking.clear();
        m_blocks.clear();
    } else if (type == QLatin1String("agent_end")) {
        // Stay RUNNING until agent_settled, matching pi semantics.
    } else if (type == QLatin1String("agent_settled")) {
        status = AgentStatus::Settled;
        aborted = record.value(QStringLiteral("aborted")).toBool();
    } else if (type == QLatin1String("message_start")) {
        const QJsonObject msg = record.value(QStringLiteral("message")).toObject();
        if (msg.value(QStringLiteral("role")).toString() == QLatin1String("assistant")) {
            m_blocks.clear();
            streamText.clear();
            streamThinking.clear();
            status = AgentStatus::Running;
        }
    } else if (type == QLatin1String("message_update")) {
        const QJsonObject ev = record.value(QStringLiteral("assistantMessageEvent")).toObject();
        const QString et = ev.value(QStringLiteral("type")).toString();
        const int idx = ev.contains(QStringLiteral("contentIndex"))
                            ? ev.value(QStringLiteral("contentIndex")).toInt()
                            : 0;
        if (et == QLatin1String("text_start")) {
            Block b;
            b.kind = QStringLiteral("text");
            m_blocks[idx] = b;
        } else if (et == QLatin1String("thinking_start")) {
            Block b;
            b.kind = QStringLiteral("thinking");
            m_blocks[idx] = b;
        } else if (et == QLatin1String("text_delta")) {
            Block &b = m_blocks[idx];
            if (b.kind.isEmpty())
                b.kind = QStringLiteral("text");
            b.text += ev.value(QStringLiteral("delta")).toString();
        } else if (et == QLatin1String("thinking_delta")) {
            Block &b = m_blocks[idx];
            if (b.kind.isEmpty())
                b.kind = QStringLiteral("thinking");
            b.text += ev.value(QStringLiteral("delta")).toString();
        } else if (et == QLatin1String("text_end")) {
            Block &b = m_blocks[idx];
            b.kind = QStringLiteral("text");
            if (ev.value(QStringLiteral("content")).isString())
                b.text = ev.value(QStringLiteral("content")).toString();
        } else if (et == QLatin1String("thinking_end")) {
            Block &b = m_blocks[idx];
            b.kind = QStringLiteral("thinking");
            if (ev.value(QStringLiteral("content")).isString())
                b.text = ev.value(QStringLiteral("content")).toString();
        }
        rebuildStream();
    } else if (type == QLatin1String("message_end")) {
        const QJsonObject msg = record.value(QStringLiteral("message")).toObject();
        if (msg.value(QStringLiteral("role")).toString() == QLatin1String("assistant")) {
            extractMessageContent(msg, &streamText, &streamThinking);
            m_blocks.clear();
        }
    } else if (type == QLatin1String("thinking_level_changed")) {
        const QString lvl = record.value(QStringLiteral("thinkingLevel")).toString();
        if (!lvl.isEmpty())
            thinkingLevel = lvl;
    } else if (type == QLatin1String("model_change") || type == QLatin1String("model_changed")) {
        const QString id = record.value(QStringLiteral("modelId")).toString();
        const QString p = record.value(QStringLiteral("provider")).toString();
        if (!id.isEmpty())
            modelId = id;
        if (!p.isEmpty())
            provider = p;
        const QJsonObject model = record.value(QStringLiteral("model")).toObject();
        if (!model.isEmpty()) {
            if (model.contains(QStringLiteral("id")))
                modelId = model.value(QStringLiteral("id")).toString();
            if (model.contains(QStringLiteral("provider")))
                provider = model.value(QStringLiteral("provider")).toString();
        }
    } else if (type == QLatin1String("extension_error")) {
        lastError = record.value(QStringLiteral("error")).toString();
    }
}

} // namespace ada
