#pragma once

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

namespace ada {

// Result of checking the configured pi command at startup.
struct PiRuntimeCheckResult {
    bool ok = false;
    QString command;        // validated command path (optionally with arguments)
    QString error;          // error to display when !ok
    QStringList candidates; // candidate paths discovered when !ok
};

// Interactive shell PATH directories, captured once per process. This recovers
// PATH additions from ~/.bashrc when the app is launched from a desktop entry.
QStringList piRuntimeShellPathDirs(bool refresh = false, int timeoutMs = 2000);
void piClearRuntimeShellPathCache();

// Child-process environment with the executable's directory and the cached
// interactive-shell PATH prepended to the base PATH (deduplicated). This makes
// scripts using `#!/usr/bin/env node` find node installed in a custom directory.
QProcessEnvironment piEnvironmentForProgram(
    const QString &program,
    const QProcessEnvironment &base = QProcessEnvironment::systemEnvironment());

bool piValidateCommand(const QString &command, QString *errorOut = nullptr,
                       int timeoutMs = 5000);

// Validate the configured command and return it when it is a valid executable
// command (or executable name with arguments) whose runtime works.
bool piResolveConfiguredCommand(const QString &command, QString *resolvedOut = nullptr,
                                QString *errorOut = nullptr,
                                int timeoutMs = 5000);

// Startup flow: validate the configured command (including runtime tools such
// as node), and on failure discover candidate pi paths using the interactive
// shell PATH.
PiRuntimeCheckResult checkPiRuntime(const QString &configuredCommand,
                                    int timeoutMs = 5000);

} // namespace ada
