#include "pi_rpc.h"
#include "app_log.h"
#include "pi_locator.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QProcessEnvironment>
#include <QPointer>
#include <QTimer>

namespace ada {

PiRpc::PiRpc(QObject *parent)
    : QObject(parent)
{
}

PiRpc::~PiRpc()
{
    m_stopping = true;
    // Pending callbacks capture their owner (e.g. ChatTab). Do not invoke them
    // while the owner is being torn down and QProcess drains buffered output.
    m_pending.clear();
    disposeProcess(500);
}

void PiRpc::disposeProcess(int graceMs)
{
    if (!m_process)
        return;
    m_process->disconnect(this);
    if (m_process->state() != QProcess::NotRunning) {
        m_process->terminate();
        if (!m_process->waitForFinished(graceMs))
            m_process->kill();
        m_process->waitForFinished(500);
    }
    m_process.reset();
}

bool PiRpc::start(const QString &program, const QStringList &args, const QString &cwd,
                  QString *errorOut)
{
    if (m_process) {
        m_stopping = true;
        disposeProcess(400);
    }
    m_stopping = false;
    m_stdoutBuf.clear();
    m_stderr.clear();
    m_pending.clear();

    m_process = std::make_unique<QProcess>();
    m_process->setProcessChannelMode(QProcess::SeparateChannels);
    m_process->setProgram(program);
    m_process->setArguments(args);
    if (!cwd.isEmpty() && QDir(cwd).exists())
        m_process->setWorkingDirectory(cwd);

    m_process->setProcessEnvironment(piEnvironmentForProgram(program));

    connect(m_process.get(), &QProcess::readyReadStandardOutput, this, &PiRpc::onReadyReadStdout);
    connect(m_process.get(), &QProcess::readyReadStandardError, this, &PiRpc::onReadyReadStderr);
    connect(m_process.get(), &QProcess::finished, this, &PiRpc::onProcessFinished);
    connect(m_process.get(), &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err == QProcess::FailedToStart) {
            const QString msg = m_process ? m_process->errorString() : QStringLiteral("failed to start");
            logError(QStringLiteral("pi 进程启动错误: ") + msg);
            failAllPending(QStringLiteral("pi start failed: ") + msg);
            // During start() failure the caller (ChatTab::startPi) reports the
            // single startup error; emitting processExited here would duplicate
            // it and race with the failed-start cleanup.
            if (!m_starting)
                emit processExited(false, -1);
        }
    });

    m_starting = true;
    m_process->start();
    if (!m_process->waitForStarted(3000)) {
        const QString msg = m_process->errorString();
        logError(QStringLiteral("启动 pi 失败: program=%1 args=%2 cwd=%3 error=%4")
                     .arg(program, args.join(QLatin1Char(' ')), cwd, msg));
        if (errorOut)
            *errorOut = msg;
        m_starting = false;
        m_stopping = true;
        disposeProcess(100);
        m_stopping = false;
        return false;
    }
    m_starting = false;
    return true;
}

void PiRpc::stop(int graceMs)
{
    if (!m_process || m_stopping)
        return;
    m_stopping = true;
    if (m_process->state() == QProcess::NotRunning)
        return;
    m_process->terminate();
    QPointer<QProcess> proc(m_process.get());
    QTimer::singleShot(graceMs, this, [proc]() {
        if (proc && proc->state() != QProcess::NotRunning)
            proc->kill();
    });
}

bool PiRpc::isRunning() const
{
    return m_process && m_process->state() != QProcess::NotRunning;
}

bool PiRpc::request(const QString &type, const QJsonObject &payload, int timeoutMs,
                    ResponseCallback cb, QString *outId)
{
    if (!isRunning())
        return false;
    const QString id = QStringLiteral("req-%1").arg(m_nextId++);
    QJsonObject obj = payload;
    obj.insert(QStringLiteral("id"), id);
    obj.insert(QStringLiteral("type"), type);
    const QByteArray line = QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n';
    if (m_process->write(line) < 0)
        return false;
    auto pending = std::make_shared<Pending>();
    pending->command = type;
    pending->cb = std::move(cb);
    m_pending.insert(id, pending);
    if (outId)
        *outId = id;
    if (timeoutMs > 0) {
        QTimer::singleShot(timeoutMs, this, [this, id]() {
            auto it = m_pending.find(id);
            if (it == m_pending.end())
                return;
            std::shared_ptr<Pending> p = it.value();
            m_pending.erase(it);
            logWarning(QStringLiteral("pi RPC 请求超时: command=%1 id=%2").arg(p->command, id));
            if (p->cb) {
                Response r;
                r.success = false;
                r.command = p->command;
                r.error = QStringLiteral("command timed out");
                p->cb(r);
            }
        });
    }
    return true;
}

bool PiRpc::sendRaw(const QString &type, const QString &id, const QJsonObject &payload)
{
    if (!isRunning())
        return false;
    QJsonObject obj = payload;
    obj.insert(QStringLiteral("id"), id);
    obj.insert(QStringLiteral("type"), type);
    const QByteArray line = QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n';
    return m_process->write(line) >= 0;
}

void PiRpc::onReadyReadStdout()
{
    if (!m_process)
        return;
    m_stdoutBuf += m_process->readAllStandardOutput();
    while (true) {
        int idx = m_stdoutBuf.indexOf('\n');
        if (idx < 0) {
            if (m_stdoutBuf.size() > 64 * 1024 * 1024)
                m_stdoutBuf.clear();
            break;
        }
        QByteArray line = m_stdoutBuf.left(idx);
        m_stdoutBuf.remove(0, idx + 1);
        if (line.endsWith('\r'))
            line.chop(1);
        if (!line.trimmed().isEmpty())
            handleLine(line);
    }
}

void PiRpc::onReadyReadStderr()
{
    if (!m_process)
        return;
    appendStderr(m_process->readAllStandardError());
}

void PiRpc::appendStderr(const QByteArray &data)
{
    m_stderr += data;
    if (m_stderr.size() > 64 * 1024)
        m_stderr.remove(0, m_stderr.size() - 64 * 1024);
}

void PiRpc::handleLine(const QByteArray &line)
{
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        logWarning(QStringLiteral("pi RPC JSON 解析失败: error=%1 line=%2")
                       .arg(err.errorString(), QString::fromUtf8(line.left(200))));
        return;
    }
    const QJsonObject obj = doc.object();
    const QString type = obj.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("response")) {
        const QString id = obj.value(QStringLiteral("id")).toString();
        auto it = m_pending.find(id);
        if (it == m_pending.end())
            return;
        std::shared_ptr<Pending> p = it.value();
        m_pending.erase(it);
        if (!p->cb)
            return;
        Response r;
        r.success = obj.value(QStringLiteral("success")).toBool();
        r.command = obj.value(QStringLiteral("command")).toString();
        if (r.command.isEmpty())
            r.command = p->command;
        if (obj.contains(QStringLiteral("error")))
            r.error = obj.value(QStringLiteral("error")).toString();
        if (obj.contains(QStringLiteral("data")))
            r.data = obj.value(QStringLiteral("data"));
        p->cb(r);
        return;
    }
    if (m_eventCb)
        m_eventCb(obj);
}

void PiRpc::failAllPending(const QString &error)
{
    const auto pending = m_pending;
    m_pending.clear();
    for (const auto &p : pending) {
        if (!p->cb)
            continue;
        Response r;
        r.success = false;
        r.command = p->command;
        r.error = error;
        p->cb(r);
    }
}

void PiRpc::onProcessFinished(int exitCode, QProcess::ExitStatus status)
{
    if (m_process)
        appendStderr(m_process->readAllStandardError());
    if (!m_stopping) {
        logWarning(QStringLiteral("pi 进程退出: normal=%1 exitCode=%2 stderr=%3")
                       .arg(status == QProcess::NormalExit ? QStringLiteral("true") : QStringLiteral("false"))
                       .arg(exitCode)
                       .arg(QString::fromLocal8Bit(m_stderr).trimmed()));
    }
    failAllPending(QStringLiteral("pi process exited"));
    if (!m_stopping)
        emit processExited(status == QProcess::NormalExit, exitCode);
}

} // namespace ada
