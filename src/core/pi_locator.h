#pragma once

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

namespace ada {

// Directories checked when the configured/default command cannot be found in
// the process PATH (for example when launched from a desktop entry).
QStringList piCommonSearchDirs(const QString &homeDir = QString());

// PATH entries reported by the user's interactive shell. A login/non-interactive
// shell can miss PATH additions made in ~/.bashrc, so this uses an interactive
// shell with a timeout and marker-based stdout parsing.
QStringList piShellPathDirs(int timeoutMs = 2000);

// Search the given directories for executable files named program.
QStringList piFindCandidatesInDirs(const QString &program,
                                   const QStringList &dirs);

// Common user directories followed by the interactive shell PATH.
QStringList piDiscoverCandidates(const QString &program = QStringLiteral("pi"));

bool piValidateCommand(const QString &command, QString *errorOut = nullptr,
                       int timeoutMs = 5000);

// Validate the configured command and return an absolute executable path when
// the configured command is a bare executable name without extra arguments.
bool piResolveConfiguredCommand(const QString &command, QString *resolvedOut = nullptr,
                                QString *errorOut = nullptr,
                                int timeoutMs = 5000);

// Child process environment with the executable's directory prepended to PATH,
// so scripts like `#!/usr/bin/env node` can find their interpreter next to pi.
QProcessEnvironment piEnvironmentForProgram(
    const QString &program,
    const QProcessEnvironment &base = QProcessEnvironment::systemEnvironment());

} // namespace ada
