#include "single_instance.h"

#include "core/app_log.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QThread>

namespace ada {

SingleInstance::SingleInstance(QObject *parent)
    : QObject(parent)
{
    initDefaultPaths();
    m_lock = std::make_unique<QLockFile>(m_lockPath);
}

SingleInstance::SingleInstance(const QString &lockPath, const QString &serverName,
                               QObject *parent)
    : QObject(parent)
    , m_lockPath(QDir::cleanPath(lockPath))
    , m_serverName(serverName)
{
    QDir().mkpath(QFileInfo(m_lockPath).absolutePath());
    m_lock = std::make_unique<QLockFile>(m_lockPath);
}

SingleInstance::~SingleInstance()
{
    if (m_server) {
        m_server->close();
        if (m_primary)
            QLocalServer::removeServer(m_serverName);
    }
    if (m_lock && m_lock->isLocked())
        m_lock->unlock();
}

void SingleInstance::initDefaultPaths()
{
    QString runtimeDir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtimeDir.isEmpty() || !QDir().mkpath(runtimeDir))
        runtimeDir = QDir::tempPath();

    QString suffix;
    if (runtimeDir == QDir::tempPath()) {
        // The temp directory may be shared between users on some systems.
        QCryptographicHash hash(QCryptographicHash::Sha1);
        hash.addData(QDir::homePath().toUtf8());
        suffix = QStringLiteral("-") + QString::fromLatin1(hash.result().toHex().left(8));
    }
    const QString base = QStringLiteral("paipai-ai-assistant") + suffix;
    m_lockPath = QDir(runtimeDir).filePath(base + QStringLiteral(".lock"));
    m_serverName = base;
}

bool SingleInstance::tryAcquire()
{
    if (m_primary)
        return true;
    if (!m_lock || !m_lock->tryLock(0))
        return false;

    m_primary = true;
    if (!m_server) {
        m_server = new QLocalServer(this);
        m_server->setSocketOptions(QLocalServer::UserAccessOption);
        connect(m_server, &QLocalServer::newConnection,
                this, &SingleInstance::onNewConnection);
    }
    QLocalServer::removeServer(m_serverName);
    if (!m_server->listen(m_serverName)) {
        logWarning(QStringLiteral("单实例本地 socket 监听失败: ") + m_server->errorString());
    }
    return true;
}

bool SingleInstance::notifyPrimary(int timeoutMs, int attempts)
{
    if (attempts < 1)
        attempts = 1;
    for (int attempt = 0; attempt < attempts; ++attempt) {
        QLocalSocket socket;
        socket.connectToServer(m_serverName, QIODevice::WriteOnly);
        if (socket.waitForConnected(timeoutMs)) {
            socket.write("activate\n");
            socket.flush();
            socket.waitForBytesWritten(timeoutMs);
            socket.disconnectFromServer();
            return true;
        }
        if (attempt + 1 < attempts)
            QThread::msleep(150);
    }
    return false;
}

bool SingleInstance::takeActivationPending()
{
    const bool pending = m_activationPending;
    m_activationPending = false;
    return pending;
}

void SingleInstance::onNewConnection()
{
    if (!m_server)
        return;
    while (QLocalSocket *socket = m_server->nextPendingConnection()) {
        socket->readAll();
        socket->disconnectFromServer();
        socket->deleteLater();
        m_activationPending = true;
        emit activationRequested();
    }
}

} // namespace ada
