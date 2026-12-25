#include "pi_runtime.h"

#include "core/i18n.h"
#include "core/pi_locator.h"
#include "core/util.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>

namespace ada {
namespace {

QStringList &shellPathCache()
{
    static QStringList cache;
    return cache;
}

bool &shellPathCacheLoaded()
{
    static bool loaded = false;
    return loaded;
}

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

QProcessEnvironment buildEnvironment(const QString &program,
                                     const QProcessEnvironment &base,
                                     const QStringList &shellDirs)
{
    QProcessEnvironment env = base;
    if (!program.contains(QLatin1Char('/')) && shellDirs.isEmpty())
        return env;

    QStringList pathDirs;
    if (program.contains(QLatin1Char('/'))) {
        const QString dir = QDir::cleanPath(QFileInfo(program).absolutePath());
        if (!dir.isEmpty())
            pathDirs.append(dir);
    }
    for (const QString &dir : shellDirs) {
        if (!dir.trimmed().isEmpty())
            pathDirs.append(QDir::cleanPath(dir));
    }
    pathDirs.append(splitPathEntries(env.value(QStringLiteral("PATH"))));

    QStringList unique;
    QSet<QString> seen;
    unique.reserve(pathDirs.size());
    for (const QString &dir : pathDirs) {
        if (seen.contains(dir))
            continue;
        seen.insert(dir);
        unique.append(dir);
    }
    if (!unique.isEmpty())
        env.insert(QStringLiteral("PATH"), unique.join(QLatin1Char(':')));
    return env;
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

struct ValidationAttempt {
    bool ok = false;
    bool normalExit = false;
    int exitCode = -1;
    QString error;
};

ValidationAttempt runValidation(const QString &program, const QStringList &args,
                                const QProcessEnvironment &env, int timeoutMs)
{
    ValidationAttempt attempt;
    QProcess proc;
    proc.setProgram(program);
    QStringList procArgs = args;
    procArgs << QStringLiteral("--version");
    proc.setArguments(procArgs);
    proc.setProcessEnvironment(env);
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start();
    if (!proc.waitForStarted(2000)) {
        attempt.error = T("无法启动命令: ", "Unable to start command: ") +
                        proc.errorString();
        return attempt;
    }
    if (!proc.waitForFinished(qBound(200, timeoutMs, 60000))) {
        proc.kill();
        proc.waitForFinished(500);
        attempt.error = T("验证 pi 命令超时", "Timed out while validating pi command");
        return attempt;
    }
    const QString output = sanitizeTerminalText(
                               QString::fromUtf8(proc.readAllStandardOutput()))
                               .trimmed();
    attempt.normalExit = proc.exitStatus() == QProcess::NormalExit;
    attempt.exitCode = proc.exitCode();
    if (!attempt.normalExit || attempt.exitCode != 0) {
        QString detail = output;
        if (detail.size() > 300)
            detail = detail.left(300) + QStringLiteral("…");
        attempt.error = T("pi 命令验证失败（退出码 %1）",
                          "pi command validation failed (exit code %1)")
                            .arg(attempt.exitCode);
        if (!detail.isEmpty())
            attempt.error += QStringLiteral(": ") + detail;
        return attempt;
    }
    attempt.ok = true;
    return attempt;
}

bool validateResolvedCommand(const QString &program, const QStringList &args,
                             QString *errorOut, int timeoutMs)
{
    const QProcessEnvironment base = QProcessEnvironment::systemEnvironment();
    const QProcessEnvironment firstEnv = piEnvironmentForProgram(program, base);
    const ValidationAttempt first = runValidation(program, args, firstEnv, timeoutMs);
    if (first.ok)
        return true;

    // A script with `#!/usr/bin/env node` exits 127 when the interpreter is
    // missing. Retry once with the interactive shell PATH from ~/.bashrc, which
    // is where custom node installations usually add their bin directory.
    if (first.normalExit && first.exitCode == 127 && !shellPathCacheLoaded()) {
        const QStringList shellDirs = piRuntimeShellPathDirs();
        const QProcessEnvironment retryEnv = buildEnvironment(program, base, shellDirs);
        if (retryEnv.value(QStringLiteral("PATH")) != firstEnv.value(QStringLiteral("PATH"))) {
            const ValidationAttempt retry = runValidation(program, args, retryEnv, timeoutMs);
            if (retry.ok)
                return true;
            if (errorOut)
                *errorOut = retry.error;
            return false;
        }
    }

    if (errorOut)
        *errorOut = first.error;
    return false;
}

} // namespace

QStringList piRuntimeShellPathDirs(bool refresh, int timeoutMs)
{
    if (refresh || !shellPathCacheLoaded()) {
        shellPathCache() = piShellPathDirs(timeoutMs);
        shellPathCacheLoaded() = true;
    }
    return shellPathCache();
}

void piClearRuntimeShellPathCache()
{
    shellPathCache().clear();
    shellPathCacheLoaded() = false;
}

QProcessEnvironment piEnvironmentForProgram(const QString &program,
                                            const QProcessEnvironment &base)
{
    const QStringList shellDirs = shellPathCacheLoaded() ? shellPathCache()
                                                         : QStringList();
    return buildEnvironment(program, base, shellDirs);
}

bool piValidateCommand(const QString &command, QString *errorOut, int timeoutMs)
{
    if (errorOut)
        errorOut->clear();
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
    if (errorOut)
        errorOut->clear();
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

PiRuntimeCheckResult checkPiRuntime(const QString &configuredCommand, int timeoutMs)
{
    PiRuntimeCheckResult result;
    if (piResolveConfiguredCommand(configuredCommand, &result.command,
                                   &result.error, timeoutMs)) {
        result.ok = true;
        result.error.clear();
        return result;
    }

    // The configured command failed. Load the shell PATH once so candidate
    // discovery and later PiSetupDialog validation use the same environment.
    const QStringList shellDirs = piRuntimeShellPathDirs();
    QStringList dirs = piCommonSearchDirs();
    dirs.append(shellDirs);
    result.candidates = piFindCandidatesInDirs(QStringLiteral("pi"), dirs);
    return result;
}

} // namespace ada
