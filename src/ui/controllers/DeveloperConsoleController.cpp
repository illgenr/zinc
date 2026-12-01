#include "ui/controllers/DeveloperConsoleController.hpp"

#include "ui/DataStore.hpp"
#include "ui/cli/list_tree.hpp"
#include "ui/cli/mutations.hpp"
#include "ui/cli/note.hpp"
#include "ui/logging.hpp"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCoreApplication>
#include <QDebug>
#include <QLoggingCategory>
#include <QProcess>
#include <QStringList>
#include <algorithm>

namespace zinc::ui {
namespace {

struct ParsedCommand {
    QString name;
    QStringList args;
};

struct DebugFlag {
    const char* cliFlag;
    const char* envName;
};

constexpr DebugFlag kDebugFlags[] = {
    {"--debug-attachments", "ZINC_DEBUG_ATTACHMENTS"},
    {"--debug-sync", "ZINC_DEBUG_SYNC"},
    {"--debug-ui", "ZINC_DEBUG_UI"},
    {"--debug-search-ui", "ZINC_DEBUG_SEARCH_UI"},
    {"--debug-sync-ui", "ZINC_DEBUG_SYNC_UI"},
    {"--debug-window-geometry", "ZINC_DEBUG_WINDOW_GEOMETRY"},
    {"--debug-kanban", "ZINC_DEBUG_KANBAN"},
    {"--debug-network-api", "ZINC_DEBUG_NETWORK_API"},
};

[[nodiscard]] const DebugFlag* find_debug_flag(const QString& cliFlag) {
    for (const auto& flag : kDebugFlags) {
        if (cliFlag == QString::fromLatin1(flag.cliFlag)) return &flag;
    }
    return nullptr;
}

[[nodiscard]] bool debug_flag_initially_enabled(const DebugFlag& flag) {
    return QCoreApplication::arguments().contains(QString::fromLatin1(flag.cliFlag))
        || qEnvironmentVariableIsSet(flag.envName);
}

[[nodiscard]] bool debug_flag_enabled_in_arguments(const DebugFlag& flag, const QStringList& arguments) {
    return arguments.contains(QString::fromLatin1(flag.cliFlag)) || qEnvironmentVariableIsSet(flag.envName);
}

void set_debug_env(const DebugFlag& flag, const bool enabled) {
    if (enabled) {
        qputenv(flag.envName, "1");
    } else {
        qunsetenv(flag.envName);
    }

    if (QString::fromLatin1(flag.cliFlag) == QStringLiteral("--debug-attachments")) {
        QLoggingCategory::setFilterRules(QStringLiteral("zinc.attachments.debug=%1\n").arg(enabled ? QStringLiteral("true")
                                                                                                    : QStringLiteral("false")));
    }
}

[[nodiscard]] bool take_flag(QStringList& args, const QString& flag) {
    const auto index = args.indexOf(flag);
    if (index < 0) return false;
    args.removeAt(index);
    return true;
}

[[nodiscard]] QString take_option(QStringList& args, const QString& flag) {
    const auto index = args.indexOf(flag);
    if (index < 0 || index + 1 >= args.size()) return {};
    const auto value = args.at(index + 1);
    args.removeAt(index + 1);
    args.removeAt(index);
    return value;
}

[[nodiscard]] ParsedCommand parse_command_line(const QString& commandText) {
    auto tokens = QProcess::splitCommand(commandText.trimmed());
    if (tokens.isEmpty()) return {};
    if (tokens.first() == QStringLiteral("zinc")) {
        tokens.removeFirst();
    }
    if (tokens.isEmpty()) return {};
    return ParsedCommand{.name = tokens.takeFirst(), .args = tokens};
}

[[nodiscard]] QString json_line(const QJsonObject& obj) {
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)) + QLatin1Char('\n');
}

[[nodiscard]] QString help_text() {
    return QStringLiteral(
        "Commands:\n"
        "  help\n"
        "  list [--ids] [--json]\n"
        "  note --id <pageId> [--html]\n"
        "  note --name <title> [--html]\n"
        "  notebook-create --name <name> [--json]\n"
        "  notebook-delete --id <notebookId> [--delete-pages] [--json]\n"
        "  page-create --title <title> [--notebook <notebookId> | --loose | --parent <pageId>] [--json]\n"
        "  page-delete --id <pageId> [--json]\n");
}

[[nodiscard]] QString tail_lines(const QString& text, const int lineCount) {
    if (lineCount <= 0 || text.isEmpty()) return {};

    auto linesRemaining = lineCount;
    auto index = text.size() - 1;
    if (text.at(index) == QLatin1Char('\n')) {
        --index;
    }

    for (; index >= 0; --index) {
        if (text.at(index) != QLatin1Char('\n')) continue;
        --linesRemaining;
        if (linesRemaining == 0) {
            return text.mid(index + 1);
        }
    }

    return text;
}

[[nodiscard]] bool line_matches_disabled_debug_flag(const QString& line,
                                                    const bool debugAttachments,
                                                    const bool debugSync,
                                                    const bool debugUi,
                                                    const bool debugSearchUi,
                                                    const bool debugSyncUi,
                                                    const bool debugWindowGeometry,
                                                    const bool debugKanban,
                                                    const bool debugNetworkApi) {
    if (!debugAttachments && (line.contains(QStringLiteral("zinc.attachments")) ||
                              line.contains(QStringLiteral("AttachmentAsyncImageProvider:")))) {
        return true;
    }
    if (!debugSync && line.contains(QStringLiteral("[SYNC_PROFILE]"))) {
        return true;
    }
    if (!debugUi && (line.contains(QStringLiteral("DEBUG_UI:")) ||
                     line.contains(QStringLiteral("SIDEBAR_RESIZE:")))) {
        return true;
    }
    if (!debugSearchUi && line.contains(QStringLiteral("SEARCHUI:"))) {
        return true;
    }
    if (!debugSyncUi && (line.contains(QStringLiteral("SYNCUI:")) ||
                         line.contains(QStringLiteral("SYNC_PROFILE:")) ||
                         line.contains(QStringLiteral("[SYNC_PROFILE]")))) {
        return true;
    }
    if (!debugWindowGeometry && line.contains(QStringLiteral("WINDOW_GEOMETRY:"))) {
        return true;
    }
    if (!debugKanban && line.contains(QStringLiteral("KANBAN:"))) {
        return true;
    }
    if (!debugNetworkApi && line.contains(QStringLiteral("zinc.network.api"))) {
        return true;
    }
    return false;
}

[[nodiscard]] QString filtered_log_text(const QString& text,
                                        const bool debugAttachments,
                                        const bool debugSync,
                                        const bool debugUi,
                                        const bool debugSearchUi,
                                        const bool debugSyncUi,
                                        const bool debugWindowGeometry,
                                        const bool debugKanban,
                                        const bool debugNetworkApi) {
    if (text.isEmpty()) return {};

    QString out;
    const auto lines = text.split(QLatin1Char('\n'), Qt::KeepEmptyParts);
    for (auto i = 0; i < lines.size(); ++i) {
        const auto& line = lines.at(i);
        if (!line_matches_disabled_debug_flag(line,
                                              debugAttachments,
                                              debugSync,
                                              debugUi,
                                              debugSearchUi,
                                              debugSyncUi,
                                              debugWindowGeometry,
                                              debugKanban,
                                              debugNetworkApi)) {
            out += line;
            if (i < lines.size() - 1) {
                out += QLatin1Char('\n');
            }
        }
    }
    return out;
}

} // namespace

DeveloperConsoleController::DeveloperConsoleController(QObject* parent)
    : QObject(parent)
    , debugAttachments_(debug_flag_initially_enabled(kDebugFlags[0]))
    , debugSync_(debug_flag_initially_enabled(kDebugFlags[1]))
    , debugUi_(debug_flag_initially_enabled(kDebugFlags[2]))
    , debugSearchUi_(debug_flag_initially_enabled(kDebugFlags[3]))
    , debugSyncUi_(debug_flag_initially_enabled(kDebugFlags[4]))
    , debugWindowGeometry_(debug_flag_initially_enabled(kDebugFlags[5]))
    , debugKanban_(debug_flag_initially_enabled(kDebugFlags[6]))
    , debugNetworkApi_(debug_flag_initially_enabled(kDebugFlags[7])) {}

DataStore* DeveloperConsoleController::dataStore() const {
    return dataStore_;
}

void DeveloperConsoleController::setDataStore(DataStore* store) {
    if (dataStore_ == store) return;
    dataStore_ = store;
    emit dataStoreChanged();
}

QString DeveloperConsoleController::consoleText() const {
    return consoleText_;
}

QString DeveloperConsoleController::logText() const {
    return logText_;
}

bool DeveloperConsoleController::readWholeLogFile() const {
    return readWholeLogFile_;
}

void DeveloperConsoleController::setReadWholeLogFile(bool enabled) {
    if (readWholeLogFile_ == enabled) return;
    readWholeLogFile_ = enabled;
    emit readWholeLogFileChanged();
    refreshLog();
}

int DeveloperConsoleController::logTailLineCount() const {
    return logTailLineCount_;
}

void DeveloperConsoleController::setLogTailLineCount(int lineCount) {
    const auto normalized = std::max(1, lineCount);
    if (logTailLineCount_ == normalized) return;
    logTailLineCount_ = normalized;
    emit logTailLineCountChanged();
    if (!readWholeLogFile_) {
        refreshLog();
    }
}

bool DeveloperConsoleController::debugAttachments() const {
    return debugAttachments_;
}

void DeveloperConsoleController::setDebugAttachments(bool enabled) {
    if (debugAttachments_ == enabled) return;
    debugAttachments_ = enabled;
    setDebugFlag(QStringLiteral("--debug-attachments"), enabled);
    bumpDebugFlagRevision();
    emit debugAttachmentsChanged();
}

bool DeveloperConsoleController::debugSync() const {
    return debugSync_;
}

void DeveloperConsoleController::setDebugSync(bool enabled) {
    if (debugSync_ == enabled) return;
    debugSync_ = enabled;
    setDebugFlag(QStringLiteral("--debug-sync"), enabled);
    bumpDebugFlagRevision();
    emit debugSyncChanged();
}

bool DeveloperConsoleController::debugUi() const {
    return debugUi_;
}

void DeveloperConsoleController::setDebugUi(bool enabled) {
    if (debugUi_ == enabled) return;
    debugUi_ = enabled;
    setDebugFlag(QStringLiteral("--debug-ui"), enabled);
    bumpDebugFlagRevision();
    emit debugUiChanged();
}

bool DeveloperConsoleController::debugSearchUi() const {
    return debugSearchUi_;
}

void DeveloperConsoleController::setDebugSearchUi(bool enabled) {
    if (debugSearchUi_ == enabled) return;
    debugSearchUi_ = enabled;
    setDebugFlag(QStringLiteral("--debug-search-ui"), enabled);
    bumpDebugFlagRevision();
    emit debugSearchUiChanged();
}

bool DeveloperConsoleController::debugSyncUi() const {
    return debugSyncUi_;
}

void DeveloperConsoleController::setDebugSyncUi(bool enabled) {
    if (debugSyncUi_ == enabled) return;
    debugSyncUi_ = enabled;
    setDebugFlag(QStringLiteral("--debug-sync-ui"), enabled);
    bumpDebugFlagRevision();
    emit debugSyncUiChanged();
}

bool DeveloperConsoleController::debugWindowGeometry() const {
    return debugWindowGeometry_;
}

void DeveloperConsoleController::setDebugWindowGeometry(bool enabled) {
    if (debugWindowGeometry_ == enabled) return;
    debugWindowGeometry_ = enabled;
    setDebugFlag(QStringLiteral("--debug-window-geometry"), enabled);
    bumpDebugFlagRevision();
    emit debugWindowGeometryChanged();
}

bool DeveloperConsoleController::debugKanban() const {
    return debugKanban_;
}

void DeveloperConsoleController::setDebugKanban(bool enabled) {
    if (debugKanban_ == enabled) return;
    debugKanban_ = enabled;
    setDebugFlag(QStringLiteral("--debug-kanban"), enabled);
    bumpDebugFlagRevision();
    emit debugKanbanChanged();
}

bool DeveloperConsoleController::debugNetworkApi() const {
    return debugNetworkApi_;
}

void DeveloperConsoleController::setDebugNetworkApi(bool enabled) {
    if (debugNetworkApi_ == enabled) return;
    debugNetworkApi_ = enabled;
    setDebugFlag(QStringLiteral("--debug-network-api"), enabled);
    bumpDebugFlagRevision();
    emit debugNetworkApiChanged();
}

int DeveloperConsoleController::debugFlagRevision() const {
    return debugFlagRevision_;
}

int DeveloperConsoleController::runCommand(const QString& commandText) {
    const auto command = parse_command_line(commandText);
    if (command.name.isEmpty()) return 0;

    QString output = QStringLiteral("> %1\n").arg(commandText.trimmed());
    int exitCode = 0;

    if (!dataStore_) {
        output += QStringLiteral("No datastore is available.\n");
        exitCode = 1;
    } else {
        auto args = command.args;
        const auto json = take_flag(args, QStringLiteral("--json"));
        const auto ids = take_flag(args, QStringLiteral("--ids"));

        if (command.name == QStringLiteral("help") || command.name == QStringLiteral("--help")) {
            output += help_text();
        } else if (command.name == QStringLiteral("list")) {
            const auto opts = ListTreeOptions{.includeIds = ids};
            const auto listed = list_workspace_tree(*dataStore_, opts, json);
            if (listed.is_err()) {
                output += QString::fromStdString(listed.unwrap_err().message) + QLatin1Char('\n');
                exitCode = 1;
            } else {
                output += listed.unwrap();
            }
        } else if (command.name == QStringLiteral("note")) {
            const auto result = render_note(*dataStore_,
                                            NoteOptions{.pageId = take_option(args, QStringLiteral("--id")),
                                                        .name = take_option(args, QStringLiteral("--name")),
                                                        .html = take_flag(args, QStringLiteral("--html"))});
            if (result.is_err()) {
                output += QString::fromStdString(result.unwrap_err().message) + QLatin1Char('\n');
                exitCode = 1;
            } else {
                output += result.unwrap();
            }
        } else if (command.name == QStringLiteral("notebook-create")) {
            const auto result = create_notebook(*dataStore_, CreateNotebookOptions{.name = take_option(args, QStringLiteral("--name"))});
            if (result.is_err()) {
                output += QString::fromStdString(result.unwrap_err().message) + QLatin1Char('\n');
                exitCode = 1;
            } else if (json) {
                output += json_line(QJsonObject{{QStringLiteral("notebookId"), result.unwrap()}});
            } else {
                output += result.unwrap() + QLatin1Char('\n');
            }
        } else if (command.name == QStringLiteral("notebook-delete")) {
            const auto id = take_option(args, QStringLiteral("--id"));
            const auto result = delete_notebook(*dataStore_,
                                                DeleteNotebookOptions{.notebookId = id,
                                                                      .deletePages = take_flag(args, QStringLiteral("--delete-pages"))});
            if (result.is_err()) {
                output += QString::fromStdString(result.unwrap_err().message) + QLatin1Char('\n');
                exitCode = 1;
            } else if (json) {
                output += json_line(QJsonObject{{QStringLiteral("notebookId"), id}, {QStringLiteral("deleted"), true}});
            } else {
                output += id + QLatin1Char('\n');
            }
        } else if (command.name == QStringLiteral("page-create")) {
            const auto result = create_page(*dataStore_,
                                            CreatePageOptions{
                                                .title = take_option(args, QStringLiteral("--title")),
                                                .notebookId = take_option(args, QStringLiteral("--notebook")),
                                                .loose = take_flag(args, QStringLiteral("--loose")),
                                                .parentPageId = take_option(args, QStringLiteral("--parent")),
                                            });
            if (result.is_err()) {
                output += QString::fromStdString(result.unwrap_err().message) + QLatin1Char('\n');
                exitCode = 1;
            } else if (json) {
                output += json_line(QJsonObject{{QStringLiteral("pageId"), result.unwrap()}});
            } else {
                output += result.unwrap() + QLatin1Char('\n');
            }
        } else if (command.name == QStringLiteral("page-delete")) {
            const auto id = take_option(args, QStringLiteral("--id"));
            const auto result = delete_page(*dataStore_, DeletePageOptions{.pageId = id});
            if (result.is_err()) {
                output += QString::fromStdString(result.unwrap_err().message) + QLatin1Char('\n');
                exitCode = 1;
            } else if (json) {
                output += json_line(QJsonObject{{QStringLiteral("pageId"), id}, {QStringLiteral("deleted"), true}});
            } else {
                output += id + QLatin1Char('\n');
            }
        } else {
            output += QStringLiteral("Unknown command: %1\n").arg(command.name);
            exitCode = 1;
        }
    }

    consoleText_ += output;
    emit consoleTextChanged();
    return exitCode;
}

void DeveloperConsoleController::clearConsole() {
    if (consoleText_.isEmpty()) return;
    consoleText_.clear();
    emit consoleTextChanged();
}

void DeveloperConsoleController::refreshLog() {
    const auto path = default_log_file_path();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return;
    }

    auto nextText = QString::fromUtf8(file.readAll());
    if (nextText.isEmpty() && !rawLogText_.isEmpty() && QFileInfo(path).exists()) {
        return;
    }
    if (!readWholeLogFile_) {
        nextText = tail_lines(nextText, logTailLineCount_);
    }
    if (rawLogText_ == nextText) {
        updateLogTextFromRaw();
        return;
    }
    rawLogText_ = nextText;
    updateLogTextFromRaw();
}

bool DeveloperConsoleController::debugFlagEnabled(const QString& cliFlag) const {
    if (cliFlag == QStringLiteral("--debug-attachments")) return debugAttachments_;
    if (cliFlag == QStringLiteral("--debug-sync")) return debugSync_;
    if (cliFlag == QStringLiteral("--debug-ui")) return debugUi_;
    if (cliFlag == QStringLiteral("--debug-search-ui")) return debugSearchUi_;
    if (cliFlag == QStringLiteral("--debug-sync-ui")) return debugSyncUi_;
    if (cliFlag == QStringLiteral("--debug-window-geometry")) return debugWindowGeometry_;
    if (cliFlag == QStringLiteral("--debug-kanban")) return debugKanban_;
    if (cliFlag == QStringLiteral("--debug-network-api")) return debugNetworkApi_;
    return false;
}

void DeveloperConsoleController::setDebugFlagEnabled(const QString& cliFlag, bool enabled) {
    if (cliFlag == QStringLiteral("--debug-attachments")) {
        setDebugAttachments(enabled);
    } else if (cliFlag == QStringLiteral("--debug-sync")) {
        setDebugSync(enabled);
    } else if (cliFlag == QStringLiteral("--debug-ui")) {
        setDebugUi(enabled);
    } else if (cliFlag == QStringLiteral("--debug-search-ui")) {
        setDebugSearchUi(enabled);
    } else if (cliFlag == QStringLiteral("--debug-sync-ui")) {
        setDebugSyncUi(enabled);
    } else if (cliFlag == QStringLiteral("--debug-window-geometry")) {
        setDebugWindowGeometry(enabled);
    } else if (cliFlag == QStringLiteral("--debug-kanban")) {
        setDebugKanban(enabled);
    } else if (cliFlag == QStringLiteral("--debug-network-api")) {
        setDebugNetworkApi(enabled);
    }
}

void DeveloperConsoleController::initializeDebugFlagsFromArguments(const QStringList& arguments) {
    setDebugAttachments(debug_flag_enabled_in_arguments(kDebugFlags[0], arguments));
    setDebugSync(debug_flag_enabled_in_arguments(kDebugFlags[1], arguments));
    setDebugUi(debug_flag_enabled_in_arguments(kDebugFlags[2], arguments));
    setDebugSearchUi(debug_flag_enabled_in_arguments(kDebugFlags[3], arguments));
    setDebugSyncUi(debug_flag_enabled_in_arguments(kDebugFlags[4], arguments));
    setDebugWindowGeometry(debug_flag_enabled_in_arguments(kDebugFlags[5], arguments));
    setDebugKanban(debug_flag_enabled_in_arguments(kDebugFlags[6], arguments));
    setDebugNetworkApi(debug_flag_enabled_in_arguments(kDebugFlags[7], arguments));
}

void DeveloperConsoleController::setDebugFlag(const QString& cliFlag, bool enabled) {
    if (const auto* flag = find_debug_flag(cliFlag)) {
        set_debug_env(*flag, enabled);
        qInfo().noquote() << QStringLiteral("Zinc: %1 %2")
                                 .arg(cliFlag, enabled ? QStringLiteral("enabled") : QStringLiteral("disabled"));
        flush_file_logging();
        refreshLog();
    }
}

void DeveloperConsoleController::bumpDebugFlagRevision() {
    ++debugFlagRevision_;
    emit debugFlagRevisionChanged();
    updateLogTextFromRaw();
}

void DeveloperConsoleController::updateLogTextFromRaw() {
    const auto nextText = filtered_log_text(rawLogText_,
                                            debugAttachments_,
                                            debugSync_,
                                            debugUi_,
                                            debugSearchUi_,
                                            debugSyncUi_,
                                            debugWindowGeometry_,
                                            debugKanban_,
                                            debugNetworkApi_);
    if (logText_ == nextText) return;
    logText_ = nextText;
    emit logTextChanged();
}

} // namespace zinc::ui
