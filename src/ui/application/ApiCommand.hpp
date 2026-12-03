#pragma once

// `zinc api [--db <path> | --workspace <path>] [--pretty]` (docs/application-api.md section 11): one JSON
// request on stdin, one JSON response on stdout, diagnostics on stderr. Runs with a QCoreApplication
// (no GUI platform plugin).

#include <QString>
#include <QStringList>

namespace zinc::ui {

struct ApiCommandArguments {
    QString dbPath;
    QString workspacePath;
    bool pretty = false;
    QString error;  // non-empty: the command line is invalid (exit 2)
};

// True when the first positional argument (skipping options and the value of --db / --workspace) is "api".
// Pure; looks only at the raw argument vector so main() can choose the application class first.
[[nodiscard]] bool is_api_invocation(const QStringList& arguments);

// `arguments` excludes the program name.
[[nodiscard]] ApiCommandArguments parse_api_arguments(const QStringList& arguments);

// Reads stdin, writes the response to stdout, returns the process exit status (0 to 4).
[[nodiscard]] int run_api_command(const QStringList& arguments);

} // namespace zinc::ui
