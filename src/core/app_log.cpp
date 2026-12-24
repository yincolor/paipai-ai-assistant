#include "app_log.h"
#include "config.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QThread>

#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace ada {

namespace {

std::mutex &logMutex()
{
    static std::mutex mutex;
    return mutex;
}

QString resolveLogPath()
{
    const QByteArray overridePath = qgetenv("ADA_LOG_FILE");
    if (!overridePath.trimmed().isEmpty())
        return QDir::cleanPath(QFileInfo(QString::fromLocal8Bit(overridePath)).absoluteFilePath());
    const QString dir = QFileInfo(AppConfig::configPath()).absolutePath();
    return QDir(dir).filePath(QStringLiteral("app.log"));
}

QString levelName(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg:
        return QStringLiteral("DEBUG");
    case QtInfoMsg:
        return QStringLiteral("INFO");
    case QtWarningMsg:
        return QStringLiteral("WARN");
    case QtCriticalMsg:
        return QStringLiteral("CRITICAL");
    case QtFatalMsg:
        return QStringLiteral("FATAL");
    }
    return QStringLiteral("LOG");
}

QString formatLine(const QString &level, const QString &message)
{
    const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    return ts + QStringLiteral(" [") + level + QStringLiteral("] ") + message;
}

void appendLine(const QString &level, const QString &message)
{
    if (message.isEmpty())
        return;
    std::lock_guard<std::mutex> lock(logMutex());
    const QString path = resolveLogPath();
    const QFileInfo info(path);
    QDir().mkpath(info.absolutePath());

    constexpr qint64 kMaxLogSize = 2 * 1024 * 1024;
    if (info.exists() && info.size() > kMaxLogSize) {
        const QString rotated = path + QStringLiteral(".1");
        QFile::remove(rotated);
        QFile::rename(path, rotated);
    }

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        return;
    f.write((formatLine(level, message) + QLatin1Char('\n')).toUtf8());
    f.flush();
}

void qtMessageHandler(QtMsgType type, const QMessageLogContext &context,
                      const QString &message)
{
    const QString level = levelName(type);
    QString detail = message;
    if (context.file && *context.file) {
        detail += QStringLiteral(" (") + QString::fromUtf8(context.file);
        if (context.line > 0)
            detail += QStringLiteral(":") + QString::number(context.line);
        detail += QLatin1Char(')');
    }

    // Preserve terminal/xsession-errors visibility while also recording
    // warnings and errors in the persistent log file.
    const QByteArray line = formatLine(level, detail).toUtf8();
    std::fprintf(stderr, "%s\n", line.constData());
    std::fflush(stderr);
    if (type != QtDebugMsg && type != QtInfoMsg)
        appendLine(level, detail);
    if (type == QtFatalMsg)
        std::abort();
}

} // namespace

QString appLogPath()
{
    return resolveLogPath();
}

void initAppLogging()
{
    static std::once_flag once;
    std::call_once(once, []() {
        qInstallMessageHandler(qtMessageHandler);
        logInfo(QStringLiteral("日志初始化: ") + appLogPath());
    });
}

void logInfo(const QString &message)
{
    appendLine(QStringLiteral("INFO"), message);
}

void logWarning(const QString &message)
{
    appendLine(QStringLiteral("WARN"), message);
    const QByteArray line = formatLine(QStringLiteral("WARN"), message).toUtf8();
    std::fprintf(stderr, "%s\n", line.constData());
    std::fflush(stderr);
}

void logError(const QString &message)
{
    appendLine(QStringLiteral("ERROR"), message);
    const QByteArray line = formatLine(QStringLiteral("ERROR"), message).toUtf8();
    std::fprintf(stderr, "%s\n", line.constData());
    std::fflush(stderr);
}

} // namespace ada
