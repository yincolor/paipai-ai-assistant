#pragma once

#include <QString>

namespace ada {

// Returns the log file path. The ADA_LOG_FILE environment variable can
// override the default location (used by tests/diagnostics).
QString appLogPath();

// Installs a Qt message handler and writes startup diagnostics. Safe to call
// more than once; only the first call installs the handler.
void initAppLogging();

void logInfo(const QString &message);
void logWarning(const QString &message);
void logError(const QString &message);

} // namespace ada
