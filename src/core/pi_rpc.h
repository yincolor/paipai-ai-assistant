#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

namespace ada {

class PiRpc : public QObject {
    Q_OBJECT
public:
    struct Response {
        bool success = false;
        QString command;
        QString error;
        QJsonValue data;
    };
    using ResponseCallback = std::function<void(const Response &)>;
    using EventCallback = std::function<void(const QJsonObject &)>;

    explicit PiRpc(QObject *parent = nullptr);
    ~PiRpc() override;

    bool start(const QString &program, const QStringList &args, const QString &cwd,
               QString *errorOut = nullptr);
    void stop(int graceMs = 1200);
    bool isRunning() const;

    void setEventCallback(EventCallback cb) { m_eventCb = std::move(cb); }

    bool request(const QString &type, const QJsonObject &payload, int timeoutMs,
                 ResponseCallback cb, QString *outId = nullptr);
    bool sendRaw(const QString &type, const QString &id, const QJsonObject &payload);
    QString stderrTail() const { return QString::fromUtf8(m_stderr); }

signals:
    void processExited(bool normal, int exitCode);

private slots:
    void onReadyReadStdout();
    void onReadyReadStderr();
    void onProcessFinished(int exitCode, QProcess::ExitStatus status);

private:
    struct Pending {
        QString command;
        ResponseCallback cb;
    };

    void handleLine(const QByteArray &line);
    void failAllPending(const QString &error);
    void appendStderr(const QByteArray &data);
    void disposeProcess(int graceMs);

    std::unique_ptr<QProcess> m_process;
    QByteArray m_stdoutBuf;
    QByteArray m_stderr;
    QHash<QString, std::shared_ptr<Pending>> m_pending;
    quint64 m_nextId = 1;
    EventCallback m_eventCb;
    bool m_stopping = false;
    bool m_starting = false;
};

} // namespace ada
