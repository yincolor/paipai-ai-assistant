#include "pi_locator.h"

#include "core/i18n.h"
#include "core/util.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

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

QStringList splitCommandChecked(const QString &command, QString *errorOut)
{
    const QString trimmed = command.trimmed();
    if (trimmed.isEmpty()) {
        if (errorOut)
            *errorOut = T("pi 命令为空", "pi command is empty");
        return {};
    }
    const QStringList parts = QProcess::splitCommand(trimmed);
    if (parts.isEmpty()) {
        if (errorOut)
            *errorOut = T("无法解析 pi 命令", "Unable to parse pi command");
    }
    return parts;
}

QString resolveProgram(const QString &program, QString *errorOut)
{
    if (program.isEmpty()) {
        if (errorOut)
            *errorOut = T("pi 命令为空", "pi command is empty");
        return {};
    }

    QString candidate;
    if (program.contains(QLatin1Char('/'))) {
        candidate = QFileInfo(program).absoluteFilePath();
    } else {
        candidate = QStandardPaths::findExecutable(program);
        if (candidate.isEmpty()) {
            if (errorOut) {
                *errorOut = T("未在默认环境中找到命令: ", "Command not found in default environment: ") +
                            program;
            }
            return {};
        }
    }

    const QFileInfo fi(candidate);
    if (!fi.exists()) {
        if (errorOut)
            *errorOut = T("命令不存在: ", "Command does not exist: ") + candidate;
        return {};
    }
    if (!fi.isFile()) {
        if (errorOut)
            *errorOut = T("命令不是文件: ", "Command is not a file: ") + candidate;
        return {};
    }
    if (!fi.isExecutable()) {
        if (errorOut)
            *errorOut = T("命令没有可执行权限: ", "Command is not executable: ") + candidate;
        return {};
    }
    return QDir::cleanPath(fi.absoluteFilePath());
}

QString quoteCommandArg(const QString &arg)
{
    bool simple = !arg.isEmpty();
    for (const QChar ch : arg) {
        if (ch.isSpace() || ch == QLatin1Char('"') || ch == QLatin1Char('\\') ||
            ch == QLatin1Char('\'') || ch == QLatin1Char('$') ||
            ch == QLatin1Char('`')) {
            simple = false;
            break;
        }
    }
    if (simple)
        return arg;
    QString escaped = arg;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + escaped + QLatin1Char('"');
}

bool validateResolvedCommand(const QString &program, const QStringList &args,
                             QString *errorOut, int timeoutMs)
{
    QProcess proc;
    proc.setProgram(program);
    QStringList procArgs = args;
    procArgs << QStringLiteral("--version");
    proc.setArguments(procArgs);
    proc.setProcessEnvironment(piEnvironmentForProgram(program));
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start();
    if (!proc.waitForStarted(2000)) {
        if (errorOut) {
            *errorOut = T("无法启动命令: ", "Unable to start command: ") +
                        proc.errorString();
        }
        return false;
    }
    if (!proc.waitForFinished(qBound(200, timeoutMs, 60000))) {
        proc.kill();
        proc.waitForFinished(500);
        if (errorOut)
            *errorOut = T("验证 pi 命令超时", "Timed out while validating pi command");
        return false;
    }
    const QString output = sanitizeTerminalText(
                               QString::fromUtf8(proc.readAllStandardOutput()))
                               .trimmed();
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        if (errorOut) {
            QString detail = output;
            if (detail.size() > 300)
                detail = detail.left(300) + QStringLiteral("…");
            *errorOut = T("pi 命令验证失败（退出码 %1）",
                          "pi command validation failed (exit code %1)")
                            .arg(proc.exitCode());
            if (!detail.isEmpty())
                *errorOut += QStringLiteral(": ") + detail;
        }
        return false;
    }
    return true;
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

bool piValidateCommand(const QString &command, QString *errorOut, int timeoutMs)
{
    QString parseError;
    const QStringList parts = splitCommandChecked(command, &parseError);
    if (parts.isEmpty()) {
        if (errorOut)
            *errorOut = parseError;
        return false;
    }
    QStringList args = parts.mid(1);
    QString resolveError;
    const QString program = resolveProgram(parts.first(), &resolveError);
    if (program.isEmpty()) {
        if (errorOut)
            *errorOut = resolveError;
        return false;
    }
    return validateResolvedCommand(program, args, errorOut, timeoutMs);
}

bool piResolveConfiguredCommand(const QString &command, QString *resolvedOut,
                                QString *errorOut, int timeoutMs)
{
    QString parseError;
    const QStringList parts = splitCommandChecked(command, &parseError);
    if (parts.isEmpty()) {
        if (errorOut)
            *errorOut = parseError;
        return false;
    }
    const QStringList args = parts.mid(1);
    QString resolveError;
    const QString program = resolveProgram(parts.first(), &resolveError);
    if (program.isEmpty()) {
        if (errorOut)
            *errorOut = resolveError;
        return false;
    }
    if (!validateResolvedCommand(program, args, errorOut, timeoutMs))
        return false;
    if (resolvedOut) {
        QString out = quoteCommandArg(program);
        for (const QString &arg : args)
            out += QLatin1Char(' ') + quoteCommandArg(arg);
        *resolvedOut = out;
    }
    return true;
}

QProcessEnvironment piEnvironmentForProgram(const QString &program,
                                            const QProcessEnvironment &base)
{
    QProcessEnvironment env = base;
    if (!program.contains(QLatin1Char('/')))
        return env;
    const QString dir = QFileInfo(program).absolutePath();
    if (dir.isEmpty())
        return env;
    const QString oldPath = env.value(QStringLiteral("PATH"));
    env.insert(QStringLiteral("PATH"), oldPath.isEmpty() ? dir
                                                         : dir + QLatin1Char(':') + oldPath);
    return env;
}

} // namespace ada
