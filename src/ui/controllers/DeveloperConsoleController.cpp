#include "ui/controllers/DeveloperConsoleController.hpp"

#include "ui/DataStore.hpp"
#include "ui/cli/list_tree.hpp"
#include "ui/cli/mutations.hpp"
#include "ui/cli/note.hpp"
#include "ui/logging.hpp"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStringList>
#include <algorithm>

namespace zinc::ui {
namespace {

struct ParsedCommand {
    QString name;
    QStringList args;
};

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

} // namespace

DeveloperConsoleController::DeveloperConsoleController(QObject* parent) : QObject(parent) {}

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
            output += json
                ? format_notebook_page_tree_json(dataStore_->getAllNotebooks(), dataStore_->getAllPages(), opts)
                : format_notebook_page_tree(dataStore_->getAllNotebooks(), dataStore_->getAllPages(), opts);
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
    QFile file(default_log_file_path());
    auto nextText = file.open(QIODevice::ReadOnly | QIODevice::Text)
        ? QString::fromUtf8(file.readAll())
        : QString{};
    if (!readWholeLogFile_) {
        nextText = tail_lines(nextText, logTailLineCount_);
    }
    if (logText_ == nextText) return;
    logText_ = nextText;
    emit logTextChanged();
}

} // namespace zinc::ui
