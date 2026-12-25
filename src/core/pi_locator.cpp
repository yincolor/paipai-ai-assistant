#include "pi_locator.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>

namespace ada {

namespace {

QStringList splitPathEntries(const QString &value)
{
    QStringList out;
    const QStringList parts = value.split(QLatin1Char(':'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const QString trimmed = part.trimmed();
        if (trimmed.isEmpty())
            continue;
        out.append(QDir::cleanPath(trimmed));
    }
    return out;
}

QString shellPathScript(const QString &shellName)
{
    static const QString begin = QStringLiteral("__ADA_PI_PATH_BEGIN__");
    static const QString end = QStringLiteral("__ADA_PI_PATH_END__");
    if (shellName == QLatin1String("fish")) {
        return QStringLiteral("printf '") + begin + QStringLiteral("%s") + end +
               QStringLiteral("' (string join : $PATH)");
    }
    return QStringLiteral("printf '") + begin + QStringLiteral("%s") + end +
           QStringLiteral("' \"$PATH\"");
}

} // namespace

QStringList piCommonSearchDirs(const QString &homeDir)
{
    const QString home = homeDir.trimmed().isEmpty() ? QDir::homePath() : homeDir;
    QStringList dirs;
    for (const QString &name : {QStringLiteral("bin"), QStringLiteral(".bin"),
                                QStringLiteral(".local/bin")}) {
        dirs.append(QDir::cleanPath(QDir(home).filePath(name)));
    }
    return dirs;
}

QStringList piShellPathDirs(int timeoutMs)
{
    QString shell = qEnvironmentVariable("SHELL").trimmed();
    if (shell.isEmpty() || !QFileInfo(shell).isExecutable()) {
        shell.clear();
        for (const QString &fallback : {QStringLiteral("/bin/bash"),
                                        QStringLiteral("/bin/sh")}) {
            if (QFileInfo(fallback).isExecutable()) {
                shell = fallback;
                break;
            }
        }
    }
    if (shell.isEmpty())
        return {};

    const QFileInfo shellInfo(shell);
    QProcess proc;
    proc.setProcessChannelMode(QProcess::SeparateChannels);
    proc.start(shell, {QStringLiteral("-i"), QStringLiteral("-c"),
                       shellPathScript(shellInfo.fileName())});
    if (!proc.waitForStarted(1000))
        return {};
    if (!proc.waitForFinished(qBound(500, timeoutMs, 10000))) {
        proc.kill();
        proc.waitForFinished(500);
        return {};
    }

    const QString output = QString::fromUtf8(proc.readAllStandardOutput());
    const QString begin = QStringLiteral("__ADA_PI_PATH_BEGIN__");
    const QString end = QStringLiteral("__ADA_PI_PATH_END__");
    const int start = output.indexOf(begin);
    if (start < 0)
        return {};
    const int valueStart = start + begin.size();
    const int finish = output.indexOf(end, valueStart);
    if (finish < 0)
        return {};
    return splitPathEntries(output.mid(valueStart, finish - valueStart));
}

QStringList piFindCandidatesInDirs(const QString &program,
                                   const QStringList &dirs)
{
    const QString name = program.trimmed();
    if (name.isEmpty() || name.contains(QLatin1Char('/')))
        return {};
    QStringList out;
    QStringList seen;
    for (const QString &dir : dirs) {
        if (dir.trimmed().isEmpty())
            continue;
        const QFileInfo fi(QDir(dir).filePath(name));
        if (!fi.exists() || !fi.isFile() || !fi.isExecutable())
            continue;
        const QString path = QDir::cleanPath(fi.absoluteFilePath());
        if (seen.contains(path))
            continue;
        seen.append(path);
        out.append(path);
    }
    return out;
}

QStringList piDiscoverCandidates(const QString &program)
{
    QStringList dirs = piCommonSearchDirs();
    dirs.append(piShellPathDirs());
    return piFindCandidatesInDirs(program, dirs);
}

} // namespace ada
