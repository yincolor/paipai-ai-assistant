#pragma once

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

// Validation, runtime environment construction, and the startup pi/node check
// live in pi_runtime.h.

} // namespace ada
