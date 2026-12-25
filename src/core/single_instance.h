#pragma once

#include <QObject>
#include <QString>

#include <memory>

class QLockFile;
class QLocalServer;

namespace ada {

// Ensures only one instance of the application runs per user and forwards
// activation requests from secondary launches to the primary instance.
class SingleInstance : public QObject {
    Q_OBJECT
public:
    explicit SingleInstance(QObject *parent = nullptr);
    SingleInstance(const QString &lockPath, const QString &serverName,
                   QObject *parent = nullptr);
    ~SingleInstance() override;

    // Acquires the user lock and starts the local activation server.
    // Returns false when another instance already holds the lock.
    bool tryAcquire();

    // Connects to the primary instance and asks it to bring its window forward.
    bool notifyPrimary(int timeoutMs = 400, int attempts = 3);

    bool isPrimary() const { return m_primary; }
    bool takeActivationPending();
    QString lockPath() const { return m_lockPath; }
    QString serverName() const { return m_serverName; }

signals:
    void activationRequested();

private slots:
    void onNewConnection();

private:
    void initDefaultPaths();

    std::unique_ptr<QLockFile> m_lock;
    QLocalServer *m_server = nullptr;
    QString m_lockPath;
    QString m_serverName;
    bool m_primary = false;
    bool m_activationPending = false;
};

} // namespace ada
