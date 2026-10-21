#pragma once

#include <QtTypes>
#include <QString>

namespace zinc::ui {

// Installs a Qt message handler that logs to a file. On Windows GUI builds,
// stdout/stderr are often not visible, so this makes crash repros actionable.
void install_file_logging();

// Returns whether file logging is enabled by user preferences.
bool file_logging_enabled();

// Returns the configured log file size cap in bytes.
qint64 max_log_file_size_bytes();

// Returns the default log file path (may be empty if unavailable).
QString default_log_file_path();

// Flushes the current log file handle when file logging is installed.
void flush_file_logging();

} // namespace zinc::ui
