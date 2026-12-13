#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>
#include <QThread>

#include <algorithm>
#include <cstdio>
#include <utility>

#include "application/Dispatcher.hpp"
#include "application/Endpoint.hpp"
#include "application/Envelope.hpp"
#include "application/Limits.hpp"
#include "daemon/DaemonConfig.hpp"
#include "daemon/DaemonControlClient.hpp"
#include "daemon/DaemonControlProtocol.hpp"
#include "ui/application/ApiClient.hpp"
#include "ui/process_signals.hpp"

#ifndef ZINC_APP_VERSION
#define ZINC_APP_VERSION "0.0.0"
#endif

namespace {

struct CliOptions {
    QString workspace;
    QString runtimeDir;
    int timeoutMs = -1;
    bool pretty = false;
    bool json = false;
    bool showHelp = false;
    bool showVersion = false;

    bool wait = false;
    QString host;
    int port = -1;
    QString id;
    QString fingerprint;
    bool block = false;
    QString reason;
    QString resolution;

    QString notebook;
    QString directory;
    QString format;
    bool includeAttachments = false;
    int debounceMs = -1;
    bool noExportOnStart = false;

    QString contact;
    QString page;
    QString mode;
    bool includeChildren = false;

    QStringList positional;

    [[nodiscard]] bool hasShareOptions() const {
        return !contact.isEmpty() || !page.isEmpty() || !mode.isEmpty() || includeChildren;
    }
    [[nodiscard]] bool hasExportOptions() const {
        return !notebook.isEmpty() || !directory.isEmpty() || !format.isEmpty()
            || includeAttachments || debounceMs != -1 || noExportOnStart;
    }
};

QString usageText() {
    return QStringLiteral(
        "Usage: zincctl [options] <command> [args]\n"
        "\n"
        "Global options:\n"
        "  --workspace <path>      Workspace directory (or ZINC_WORKSPACE_PATH;\n"
        "                          default: $XDG_DATA_HOME/zincd/workspace or\n"
        "                          $HOME/.local/share/zincd/workspace)\n"
        "  --runtime-dir <path>    Base runtime directory for local sockets\n"
        "  --timeout-ms <ms>       Request timeout (default: 35000 for api, 10000 for control)\n"
        "  --pretty                Indent JSON output\n"
        "  --json                  Output JSON responses (including errors)\n"
        "  -h, --help              Show this help message\n"
        "  -v, --version           Show version information\n"
        "\n"
        "Commands:\n"
        "  help                                Show this help message\n"
        "  api                                 Read one API JSON request from stdin and write response\n"
        "  status                              Show daemon status\n"
        "  stop [--wait]                       Stop the running daemon\n"
        "  sync status                         Show detailed sync status\n"
        "  sync identity                       Show local sync device identity\n"
        "  sync now                            Trigger immediate sync with paired peers\n"
        "  sync pair request --host <h> --port <p> [--id <uuid>]\n"
        "  sync pair list                      List pending pairing/approval requests\n"
        "  sync pair approve --id <uuid> [--fingerprint <fp>]\n"
        "  sync pair reject --id <uuid> [--block] [--reason <r>]\n"
        "  sync unpair --id <uuid>             Unpair and block a device\n"
        "  sync unblock --id <uuid>            Remove a device from the blocklist\n"
        "  conflicts list                      List unresolved page conflicts\n"
        "  conflicts show --id <pageId>        Show conflict details and merge preview\n"
        "  conflicts resolve --id <pageId> --resolution <local|remote|merge>\n"
        "  export list                         List configured and dynamic auto-export rules\n"
        "  export add --id <id> --notebook <name-or-id> --dir <path>\n"
        "             [--format <html|markdown>] [--include-attachments]\n"
        "             [--debounce-ms <ms>] [--no-export-on-start]\n"
        "  export remove --id <id>             Remove a dynamic auto-export rule\n"
        "  export run [--id <id>]              Run one or all enabled auto-export rules now\n"
        "  share contacts                      List shared contacts (other users) and share requests\n"
        "  share request --host <h> --port <p> [--id <uuid>]\n"
        "                                      Ask another user's device to become a shared contact\n"
        "  share grant --contact <id> (--notebook <name-or-id> | --page <id> [--include-children])\n"
        "              [--mode <view|edit>]    Share a notebook or page with a contact (default: view)\n"
        "  share revoke --contact <id> (--notebook <name-or-id> | --page <id>)\n"
        "  share grants [--contact <id>]       List what is shared, optionally for one contact\n"
        "  share remove --contact <id>         Remove a contact and revoke everything shared with it\n"
        "\n"
        "Incoming share requests appear in 'sync pair list' (kind \"direct-share\") when\n"
        "[sync] incomingDirectShares=queue; accept them with 'sync pair approve'.\n");
}

bool readValue(const QStringList& args, int& index, const QString& flag, QString* value, QString* error) {
    if (index + 1 >= args.size()) {
        *error = QStringLiteral("Option '%1' requires a value").arg(flag);
        return false;
    }
    const QString next = args.at(++index);
    if (next.trimmed().isEmpty()) {
        *error = QStringLiteral("Option '%1' requires a non-empty value").arg(flag);
        return false;
    }
    *value = next;
    return true;
}

bool matchEquals(const QString& arg, const QString& prefix, QString* value, QString* error) {
    if (!arg.startsWith(prefix)) {
        return false;
    }
    const QString raw = arg.mid(prefix.size());
    if (raw.trimmed().isEmpty()) {
        *error = QStringLiteral("Option '%1' requires a non-empty value").arg(prefix.chopped(1));
        return true;
    }
    *value = raw;
    return true;
}

bool parsePositiveInt(const QString& raw, const QString& flag, int* out, QString* error) {
    bool ok = false;
    const int val = raw.trimmed().toInt(&ok, 10);
    if (!ok || val <= 0) {
        *error = QStringLiteral("Option '%1' requires a positive integer (got '%2')").arg(flag, raw);
        return false;
    }
    *out = val;
    return true;
}

bool parseNonNegativeInt(const QString& raw, const QString& flag, int* out, QString* error) {
    bool ok = false;
    const int val = raw.trimmed().toInt(&ok, 10);
    if (!ok || val < 0) {
        *error = QStringLiteral("Option '%1' requires a non-negative integer (got '%2')").arg(flag, raw);
        return false;
    }
    *out = val;
    return true;
}

bool parseArguments(const QStringList& args, CliOptions* opts, QString* error) {
    for (int i = 0; i < args.size(); ++i) {
        const QString& arg = args.at(i);
        QString val;

        if (arg == QLatin1String("-h") || arg == QLatin1String("--help")) {
            opts->showHelp = true;
            continue;
        }
        if (arg == QLatin1String("-v") || arg == QLatin1String("--version")) {
            opts->showVersion = true;
            continue;
        }
        if (arg == QLatin1String("--pretty")) {
            opts->pretty = true;
            continue;
        }
        if (arg == QLatin1String("--json")) {
            opts->json = true;
            continue;
        }
        if (arg == QLatin1String("--wait")) {
            opts->wait = true;
            continue;
        }
        if (arg == QLatin1String("--block")) {
            opts->block = true;
            continue;
        }
        if (arg == QLatin1String("--include-attachments")) {
            opts->includeAttachments = true;
            continue;
        }
        if (arg == QLatin1String("--no-export-on-start")) {
            opts->noExportOnStart = true;
            continue;
        }
        if (arg == QLatin1String("--include-children")) {
            opts->includeChildren = true;
            continue;
        }

        const auto stringOption = [&](const char* name, QString* target) -> int {
            const QString flag = QLatin1String(name);
            if (arg == flag) {
                return readValue(args, i, arg, target, error) ? 1 : -1;
            }
            QString value;
            if (matchEquals(arg, flag + QLatin1Char('='), &value, error)) {
                if (!error->isEmpty()) return -1;
                *target = value;
                return 1;
            }
            return 0;
        };
        bool handled = false;
        for (const auto& [name, target] : {std::pair<const char*, QString*>{"--contact", &opts->contact},
                                           {"--page", &opts->page},
                                           {"--mode", &opts->mode}}) {
            const int res = stringOption(name, target);
            if (res < 0) return false;
            if (res > 0) {
                handled = true;
                break;
            }
        }
        if (handled) {
            continue;
        }

        if (arg == QLatin1String("--workspace")) {
            if (!readValue(args, i, arg, &val, error)) return false;
            opts->workspace = val;
            continue;
        }
        if (matchEquals(arg, QStringLiteral("--workspace="), &val, error)) {
            if (!error->isEmpty()) return false;
            opts->workspace = val;
            continue;
        }

        if (arg == QLatin1String("--runtime-dir")) {
            if (!readValue(args, i, arg, &val, error)) return false;
            opts->runtimeDir = val;
            continue;
        }
        if (matchEquals(arg, QStringLiteral("--runtime-dir="), &val, error)) {
            if (!error->isEmpty()) return false;
            opts->runtimeDir = val;
            continue;
        }

        if (arg == QLatin1String("--timeout-ms")) {
            if (!readValue(args, i, arg, &val, error)) return false;
            if (!parsePositiveInt(val, arg, &opts->timeoutMs, error)) return false;
            continue;
        }
        if (matchEquals(arg, QStringLiteral("--timeout-ms="), &val, error)) {
            if (!error->isEmpty()) return false;
            if (!parsePositiveInt(val, QStringLiteral("--timeout-ms"), &opts->timeoutMs, error)) return false;
            continue;
        }

        if (arg == QLatin1String("--host")) {
            if (!readValue(args, i, arg, &val, error)) return false;
            opts->host = val;
            continue;
        }
        if (matchEquals(arg, QStringLiteral("--host="), &val, error)) {
            if (!error->isEmpty()) return false;
            opts->host = val;
            continue;
        }

        if (arg == QLatin1String("--port")) {
            if (!readValue(args, i, arg, &val, error)) return false;
            if (!parsePositiveInt(val, arg, &opts->port, error)) return false;
            continue;
        }
        if (matchEquals(arg, QStringLiteral("--port="), &val, error)) {
            if (!error->isEmpty()) return false;
            if (!parsePositiveInt(val, QStringLiteral("--port"), &opts->port, error)) return false;
            continue;
        }

        if (arg == QLatin1String("--id")) {
            if (!readValue(args, i, arg, &val, error)) return false;
            opts->id = val;
            continue;
        }
        if (matchEquals(arg, QStringLiteral("--id="), &val, error)) {
            if (!error->isEmpty()) return false;
            opts->id = val;
            continue;
        }

        if (arg == QLatin1String("--fingerprint")) {
            if (!readValue(args, i, arg, &val, error)) return false;
            opts->fingerprint = val;
            continue;
        }
        if (matchEquals(arg, QStringLiteral("--fingerprint="), &val, error)) {
            if (!error->isEmpty()) return false;
            opts->fingerprint = val;
            continue;
        }

        if (arg == QLatin1String("--reason")) {
            if (!readValue(args, i, arg, &val, error)) return false;
            opts->reason = val;
            continue;
        }
        if (matchEquals(arg, QStringLiteral("--reason="), &val, error)) {
            if (!error->isEmpty()) return false;
            opts->reason = val;
            continue;
        }

        if (arg == QLatin1String("--resolution")) {
            if (!readValue(args, i, arg, &val, error)) return false;
            opts->resolution = val;
            continue;
        }
        if (matchEquals(arg, QStringLiteral("--resolution="), &val, error)) {
            if (!error->isEmpty()) return false;
            opts->resolution = val;
            continue;
        }

        if (arg == QLatin1String("--notebook")) {
            if (!readValue(args, i, arg, &val, error)) return false;
            opts->notebook = val;
            continue;
        }
        if (matchEquals(arg, QStringLiteral("--notebook="), &val, error)) {
            if (!error->isEmpty()) return false;
            opts->notebook = val;
            continue;
        }

        if (arg == QLatin1String("--dir") || arg == QLatin1String("--directory")) {
            if (!readValue(args, i, arg, &val, error)) return false;
            opts->directory = val;
            continue;
        }
        if (matchEquals(arg, QStringLiteral("--dir="), &val, error)
            || matchEquals(arg, QStringLiteral("--directory="), &val, error)) {
            if (!error->isEmpty()) return false;
            opts->directory = val;
            continue;
        }

        if (arg == QLatin1String("--format")) {
            if (!readValue(args, i, arg, &val, error)) return false;
            opts->format = val;
            continue;
        }
        if (matchEquals(arg, QStringLiteral("--format="), &val, error)) {
            if (!error->isEmpty()) return false;
            opts->format = val;
            continue;
        }

        if (arg == QLatin1String("--debounce-ms")) {
            if (!readValue(args, i, arg, &val, error)) return false;
            if (!parseNonNegativeInt(val, arg, &opts->debounceMs, error)) return false;
            continue;
        }
        if (matchEquals(arg, QStringLiteral("--debounce-ms="), &val, error)) {
            if (!error->isEmpty()) return false;
            if (!parseNonNegativeInt(val, QStringLiteral("--debounce-ms"), &opts->debounceMs, error)) return false;
            continue;
        }

        if (arg.startsWith(QLatin1Char('-'))) {
            *error = QStringLiteral("Unknown option: '%1'").arg(arg);
            return false;
        }

        opts->positional.append(arg);
    }
    return true;
}

QByteArray readStdinFrame() {
    QFile file;
    if (!file.open(stdin, QIODevice::ReadOnly)) {
        return {};
    }
    QByteArray data;
    const qint64 cap = zinc::application::limits::kMaxFrameBytes + 1;
    while (data.size() < cap) {
        const auto chunk = file.read(std::min<qint64>(65536, cap - data.size()));
        if (chunk.isEmpty()) {
            break;
        }
        data.append(chunk);
    }
    return data;
}

bool writeStdoutBytes(const QByteArray& bytes, QTextStream& err) {
    QFile out;
    if (!out.open(stdout, QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.flush()) {
        err << QStringLiteral("zincctl: could not write response to stdout") << Qt::endl;
        return false;
    }
    return true;
}

int runApiSubcommand(const CliOptions& opts, const QString& apiSocketPath, QTextStream& err) {
    namespace app = zinc::application;
    const int timeoutMs = opts.timeoutMs > 0 ? opts.timeoutMs : 35000;

    const QByteArray frame = readStdinFrame();
    const auto parsed = app::parseRequest(frame);
    app::ResponseEnvelope response;

    if (!parsed.request) {
        response.id = parsed.id;
        response.ok = false;
        response.error = parsed.error;
    } else {
        const QByteArray requestBytes = app::serializeRequest(*parsed.request);
        const auto outcome = zinc::ui::callOwner(apiSocketPath, requestBytes, timeoutMs);
        switch (outcome.kind) {
        case zinc::ui::ClientOutcome::Kind::NoOwner:
            response.id = parsed.request->id;
            response.ok = false;
            response.error = app::makeError(
                app::ErrorCode::WorkspaceUnavailable,
                QStringLiteral("No running Zinc daemon owns this workspace"),
                QJsonObject{{QStringLiteral("reason"), QStringLiteral("no-owner")}});
            break;
        case zinc::ui::ClientOutcome::Kind::Unavailable:
            response.id = parsed.request->id;
            response.ok = false;
            response.error = app::makeError(
                app::ErrorCode::WorkspaceUnavailable,
                outcome.detail.isEmpty()
                    ? QStringLiteral("The running Zinc daemon did not complete the request (%1)").arg(outcome.reason)
                    : outcome.detail,
                QJsonObject{
                    {QStringLiteral("reason"), outcome.reason},
                    {QStringLiteral("detail"), outcome.detail},
                    {QStringLiteral("outcome"), outcome.requestSent ? QStringLiteral("unknown") : QStringLiteral("none")},
                });
            break;
        case zinc::ui::ClientOutcome::Kind::Response:
            response = *outcome.response;
            break;
        }
    }

    QByteArray outBytes = app::serializeResponse(response, opts.pretty);
    outBytes.append('\n');
    if (!writeStdoutBytes(outBytes, err)) {
        return zinc::daemon::kExitRuntimeError;
    }
    return app::exitStatus(response);
}

void printControlError(const CliOptions& opts,
                       const QString& code,
                       const QString& message,
                       QTextStream& err) {
    if (opts.json) {
        zinc::daemon::ControlResponse r;
        r.version = zinc::daemon::kControlProtocolVersion;
        r.ok = false;
        r.errorCode = code;
        r.errorMessage = message;
        QByteArray bytes = zinc::daemon::serializeControlResponse(r, opts.pretty);
        bytes.append('\n');
        writeStdoutBytes(bytes, err);
    } else {
        err << message << Qt::endl;
    }
}

bool buildShareRequest(const CliOptions& opts,
                       const QString& joined,
                       zinc::daemon::ControlRequest* req,
                       QString* error) {
    if (opts.wait || !opts.fingerprint.isEmpty() || opts.block || !opts.reason.isEmpty()
        || !opts.resolution.isEmpty() || !opts.directory.isEmpty() || !opts.format.isEmpty()
        || opts.includeAttachments || opts.debounceMs != -1 || opts.noExportOnStart) {
        *error = QStringLiteral("Option not supported for '%1'").arg(joined);
        return false;
    }
    const bool isRequest = joined == QLatin1String("share request");
    const bool isGrant = joined == QLatin1String("share grant");
    const bool isRevoke = joined == QLatin1String("share revoke");
    if (!isRequest && (!opts.host.isEmpty() || opts.port != -1 || !opts.id.isEmpty())) {
        *error = QStringLiteral("Options '--host', '--port' and '--id' are only supported for 'share request'");
        return false;
    }
    if (!isGrant && !isRevoke && (!opts.notebook.isEmpty() || !opts.page.isEmpty())) {
        *error = QStringLiteral("Options '--notebook' and '--page' are only supported for 'share grant' and 'share revoke'");
        return false;
    }
    if (!isGrant && (!opts.mode.isEmpty() || opts.includeChildren)) {
        *error = QStringLiteral("Options '--mode' and '--include-children' are only supported for 'share grant'");
        return false;
    }
    const QString contact = opts.contact.trimmed();
    if ((isRequest || joined == QLatin1String("share contacts")) && !contact.isEmpty()) {
        *error = QStringLiteral("Option '--contact' is not supported for '%1'").arg(joined);
        return false;
    }

    if (joined == QLatin1String("share contacts")) {
        req->command = QStringLiteral("share.contacts");
        return true;
    }
    if (isRequest) {
        if (opts.host.trimmed().isEmpty() || opts.port <= 0 || opts.port > 65535) {
            *error = QStringLiteral("share request requires --host <host> and --port <1..65535>");
            return false;
        }
        req->command = QStringLiteral("share.request");
        req->params.insert(QStringLiteral("host"), opts.host.trimmed());
        req->params.insert(QStringLiteral("port"), opts.port);
        if (!opts.id.trimmed().isEmpty()) {
            req->params.insert(QStringLiteral("deviceId"), opts.id.trimmed());
        }
        return true;
    }
    if (joined == QLatin1String("share grants")) {
        req->command = QStringLiteral("share.grants");
        if (!contact.isEmpty()) {
            req->params.insert(QStringLiteral("contactId"), contact);
        }
        return true;
    }
    if (contact.isEmpty()) {
        *error = QStringLiteral("%1 requires --contact <id>").arg(joined);
        return false;
    }
    req->params.insert(QStringLiteral("contactId"), contact);
    if (joined == QLatin1String("share remove")) {
        req->command = QStringLiteral("share.remove");
        return true;
    }
    if (!isGrant && !isRevoke) {
        *error = QStringLiteral("Unknown command: '%1'").arg(joined);
        return false;
    }
    const QString notebook = opts.notebook.trimmed();
    const QString page = opts.page.trimmed();
    if (notebook.isEmpty() == page.isEmpty()) {
        *error = QStringLiteral("%1 requires exactly one of --notebook <name-or-id> or --page <id>").arg(joined);
        return false;
    }
    if (!notebook.isEmpty()) {
        req->params.insert(QStringLiteral("notebook"), notebook);
    } else {
        req->params.insert(QStringLiteral("pageId"), page);
    }
    if (isRevoke) {
        req->command = QStringLiteral("share.revoke");
        return true;
    }
    if (opts.includeChildren && page.isEmpty()) {
        *error = QStringLiteral("Option '--include-children' requires --page");
        return false;
    }
    const QString mode = opts.mode.trimmed().toLower();
    if (!mode.isEmpty() && mode != QLatin1String("view") && mode != QLatin1String("edit")) {
        *error = QStringLiteral("share grant --mode must be 'view' or 'edit'");
        return false;
    }
    req->command = QStringLiteral("share.grant");
    req->params.insert(QStringLiteral("mode"), mode.isEmpty() ? QStringLiteral("view") : mode);
    if (opts.includeChildren) {
        req->params.insert(QStringLiteral("includeChildPages"), true);
    }
    return true;
}

bool buildControlRequest(const CliOptions& opts, zinc::daemon::ControlRequest* req, QString* error) {
    const QString joined = opts.positional.join(QLatin1Char(' '));
    req->version = zinc::daemon::kControlProtocolVersion;
    req->params = QJsonObject{};

    if (opts.positional.value(0) == QLatin1String("share")) {
        return buildShareRequest(opts, joined, req, error);
    }
    if (opts.hasShareOptions()) {
        *error = QStringLiteral("Options '--contact', '--page', '--mode' and '--include-children' are only supported for 'share' commands");
        return false;
    }

    const auto rejectExtraFlags = [&](bool allowWait,
                                      bool allowHostPort,
                                      bool allowId,
                                      bool allowFingerprint,
                                      bool allowReject,
                                      bool allowResolution,
                                      bool allowExportAdd = false) -> bool {
        if (!allowWait && opts.wait) {
            *error = QStringLiteral("Option '--wait' is only supported for 'stop'");
            return false;
        }
        if (!allowHostPort && (!opts.host.isEmpty() || opts.port != -1)) {
            *error = QStringLiteral("Options '--host' and '--port' are only supported for 'sync pair request' and 'share request'");
            return false;
        }
        if (!allowId && !opts.id.isEmpty()) {
            *error = QStringLiteral("Option '--id' is not supported for '%1'").arg(joined);
            return false;
        }
        if (!allowFingerprint && !opts.fingerprint.isEmpty()) {
            *error = QStringLiteral("Option '--fingerprint' is only supported for 'sync pair approve'");
            return false;
        }
        if (!allowReject && (opts.block || !opts.reason.isEmpty())) {
            *error = QStringLiteral("Options '--block' and '--reason' are only supported for 'sync pair reject'");
            return false;
        }
        if (!allowResolution && !opts.resolution.isEmpty()) {
            *error = QStringLiteral("Option '--resolution' is only supported for 'conflicts resolve'");
            return false;
        }
        if (!allowExportAdd && opts.hasExportOptions()) {
            *error = QStringLiteral("Export rule options are only supported for 'export add'");
            return false;
        }
        return true;
    };

    if (joined == QLatin1String("status")) {
        if (!rejectExtraFlags(false, false, false, false, false, false)) return false;
        req->command = QStringLiteral("status");
        return true;
    }
    if (joined == QLatin1String("stop")) {
        if (!rejectExtraFlags(true, false, false, false, false, false)) return false;
        req->command = QStringLiteral("stop");
        return true;
    }
    if (joined == QLatin1String("sync status")) {
        if (!rejectExtraFlags(false, false, false, false, false, false)) return false;
        req->command = QStringLiteral("sync.status");
        return true;
    }
    if (joined == QLatin1String("sync identity")) {
        if (!rejectExtraFlags(false, false, false, false, false, false)) return false;
        req->command = QStringLiteral("sync.identity");
        return true;
    }
    if (joined == QLatin1String("sync now")) {
        if (!rejectExtraFlags(false, false, false, false, false, false)) return false;
        req->command = QStringLiteral("sync.now");
        return true;
    }
    if (joined == QLatin1String("sync pair request")) {
        if (!rejectExtraFlags(false, true, true, false, false, false)) return false;
        if (opts.host.trimmed().isEmpty() || opts.port <= 0 || opts.port > 65535) {
            *error = QStringLiteral("sync pair request requires --host <host> and --port <1..65535>");
            return false;
        }
        req->command = QStringLiteral("sync.pair.request");
        req->params.insert(QStringLiteral("host"), opts.host.trimmed());
        req->params.insert(QStringLiteral("port"), opts.port);
        if (!opts.id.trimmed().isEmpty()) {
            req->params.insert(QStringLiteral("deviceId"), opts.id.trimmed());
        }
        return true;
    }
    if (joined == QLatin1String("sync pair list")) {
        if (!rejectExtraFlags(false, false, false, false, false, false)) return false;
        req->command = QStringLiteral("sync.pair.list");
        return true;
    }
    if (joined == QLatin1String("sync pair approve")) {
        if (!rejectExtraFlags(false, false, true, true, false, false)) return false;
        if (opts.id.trimmed().isEmpty()) {
            *error = QStringLiteral("sync pair approve requires --id <uuid>");
            return false;
        }
        req->command = QStringLiteral("sync.pair.approve");
        req->params.insert(QStringLiteral("deviceId"), opts.id.trimmed());
        if (!opts.fingerprint.trimmed().isEmpty()) {
            req->params.insert(QStringLiteral("fingerprint"), opts.fingerprint.trimmed());
        }
        return true;
    }
    if (joined == QLatin1String("sync pair reject")) {
        if (!rejectExtraFlags(false, false, true, false, true, false)) return false;
        if (opts.id.trimmed().isEmpty()) {
            *error = QStringLiteral("sync pair reject requires --id <uuid>");
            return false;
        }
        req->command = QStringLiteral("sync.pair.reject");
        req->params.insert(QStringLiteral("deviceId"), opts.id.trimmed());
        req->params.insert(QStringLiteral("block"), opts.block);
        if (!opts.reason.trimmed().isEmpty()) {
            req->params.insert(QStringLiteral("reason"), opts.reason.trimmed());
        }
        return true;
    }
    if (joined == QLatin1String("sync unpair")) {
        if (!rejectExtraFlags(false, false, true, false, false, false)) return false;
        if (opts.id.trimmed().isEmpty()) {
            *error = QStringLiteral("sync unpair requires --id <uuid>");
            return false;
        }
        req->command = QStringLiteral("sync.unpair");
        req->params.insert(QStringLiteral("deviceId"), opts.id.trimmed());
        return true;
    }
    if (joined == QLatin1String("sync unblock")) {
        if (!rejectExtraFlags(false, false, true, false, false, false)) return false;
        if (opts.id.trimmed().isEmpty()) {
            *error = QStringLiteral("sync unblock requires --id <uuid>");
            return false;
        }
        req->command = QStringLiteral("sync.unblock");
        req->params.insert(QStringLiteral("deviceId"), opts.id.trimmed());
        return true;
    }
    if (joined == QLatin1String("conflicts list")) {
        if (!rejectExtraFlags(false, false, false, false, false, false)) return false;
        req->command = QStringLiteral("conflicts.list");
        return true;
    }
    if (joined == QLatin1String("conflicts show")) {
        if (!rejectExtraFlags(false, false, true, false, false, false)) return false;
        if (opts.id.trimmed().isEmpty()) {
            *error = QStringLiteral("conflicts show requires --id <pageId>");
            return false;
        }
        req->command = QStringLiteral("conflicts.show");
        req->params.insert(QStringLiteral("pageId"), opts.id.trimmed());
        return true;
    }
    if (joined == QLatin1String("conflicts resolve")) {
        if (!rejectExtraFlags(false, false, true, false, false, true)) return false;
        const QString res = opts.resolution.trimmed();
        if (opts.id.trimmed().isEmpty()
            || (res != QLatin1String("local") && res != QLatin1String("remote") && res != QLatin1String("merge"))) {
            *error = QStringLiteral("conflicts resolve requires --id <pageId> and --resolution <local|remote|merge>");
            return false;
        }
        req->command = QStringLiteral("conflicts.resolve");
        req->params.insert(QStringLiteral("pageId"), opts.id.trimmed());
        req->params.insert(QStringLiteral("resolution"), res);
        return true;
    }
    if (joined == QLatin1String("export list")) {
        if (!rejectExtraFlags(false, false, false, false, false, false)) return false;
        req->command = QStringLiteral("export.list");
        return true;
    }
    if (joined == QLatin1String("export add")) {
        if (!rejectExtraFlags(false, false, true, false, false, false, true)) return false;
        if (opts.id.trimmed().isEmpty() || opts.notebook.trimmed().isEmpty() || opts.directory.trimmed().isEmpty()) {
            *error = QStringLiteral("export add requires --id <id>, --notebook <name-or-id>, and --dir <path>");
            return false;
        }
        req->command = QStringLiteral("export.add");
        req->params.insert(QStringLiteral("id"), opts.id.trimmed());
        req->params.insert(QStringLiteral("notebook"), opts.notebook.trimmed());
        req->params.insert(QStringLiteral("directory"), opts.directory.trimmed());
        if (!opts.format.trimmed().isEmpty()) {
            req->params.insert(QStringLiteral("format"), opts.format.trimmed());
        }
        req->params.insert(QStringLiteral("includeAttachments"), opts.includeAttachments);
        if (opts.debounceMs != -1) {
            req->params.insert(QStringLiteral("debounceMs"), opts.debounceMs);
        }
        req->params.insert(QStringLiteral("exportOnStart"), !opts.noExportOnStart);
        return true;
    }
    if (joined == QLatin1String("export remove")) {
        if (!rejectExtraFlags(false, false, true, false, false, false)) return false;
        if (opts.id.trimmed().isEmpty()) {
            *error = QStringLiteral("export remove requires --id <id>");
            return false;
        }
        req->command = QStringLiteral("export.remove");
        req->params.insert(QStringLiteral("id"), opts.id.trimmed());
        return true;
    }
    if (joined == QLatin1String("export run")) {
        if (!rejectExtraFlags(false, false, true, false, false, false)) return false;
        req->command = QStringLiteral("export.run");
        if (!opts.id.trimmed().isEmpty()) {
            req->params.insert(QStringLiteral("id"), opts.id.trimmed());
        }
        return true;
    }

    *error = QStringLiteral("Unknown command: '%1'").arg(joined);
    return false;
}

} // namespace

int main(int argc, char* argv[]) {
    zinc::ui::install_process_signal_handlers();

    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("Zinc"));
    QCoreApplication::setApplicationVersion(QStringLiteral(ZINC_APP_VERSION));
    QCoreApplication::setOrganizationName(QStringLiteral("Zinc"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("zinc.local"));

    QTextStream out(stdout);
    QTextStream err(stderr);

    CliOptions opts;
    QString parseError;
    if (!parseArguments(app.arguments().mid(1), &opts, &parseError)) {
        err << parseError << Qt::endl;
        return zinc::daemon::kExitConfigError;
    }

    if (opts.showHelp || (!opts.positional.isEmpty() && opts.positional.first() == QLatin1String("help"))) {
        out << usageText();
        out.flush();
        return zinc::daemon::kExitOk;
    }
    if (opts.showVersion) {
        out << QStringLiteral("zincctl %1").arg(QStringLiteral(ZINC_APP_VERSION)) << Qt::endl;
        return zinc::daemon::kExitOk;
    }

    if (!qEnvironmentVariable("ZINC_DB_PATH").trimmed().isEmpty()
        || !qEnvironmentVariable("ZINC_ATTACHMENTS_DIR").trimmed().isEmpty()) {
        err << QStringLiteral("zincctl cannot be used with ZINC_DB_PATH or ZINC_ATTACHMENTS_DIR") << Qt::endl;
        return zinc::daemon::kExitConfigError;
    }

    if (opts.positional.isEmpty()) {
        err << QStringLiteral("Missing command (run 'zincctl --help' for usage)") << Qt::endl;
        return zinc::daemon::kExitConfigError;
    }

    QString workspace = opts.workspace.trimmed();
    if (workspace.isEmpty()) {
        workspace = qEnvironmentVariable("ZINC_WORKSPACE_PATH").trimmed();
    }
    if (workspace.isEmpty()) {
        QString wsErr;
        workspace = zinc::daemon::resolveDefaultWorkspacePath(&wsErr);
        if (workspace.isEmpty()) {
            err << wsErr << Qt::endl;
            return zinc::daemon::kExitConfigError;
        }
    }

    namespace ep = zinc::application::endpoint;
    const QString canonicalWorkspace = ep::canonicalWorkspacePath(workspace);
    const auto cur = ep::currentScopeInputs();
    ep::ScopeInputs scopeIn;
    scopeIn.user = cur.user;
    scopeIn.workspacePath = canonicalWorkspace;
    const QString scopeKey = ep::scopeKey(scopeIn);
    const QString runtimeDir = zinc::daemon::resolveRuntimeDirectory(opts.runtimeDir);
    const auto apiPaths = ep::pathsFor(runtimeDir, scopeKey);
    const auto controlPaths = ep::controlPathsFor(runtimeDir, scopeKey);

    if (opts.positional.size() == 1 && opts.positional.first() == QLatin1String("api")) {
        if (opts.wait || !opts.host.isEmpty() || opts.port != -1 || !opts.id.isEmpty()
            || !opts.fingerprint.isEmpty() || opts.block || !opts.reason.isEmpty()
            || !opts.resolution.isEmpty() || !opts.notebook.isEmpty()
            || !opts.directory.isEmpty() || !opts.format.isEmpty()
            || opts.includeAttachments || opts.debounceMs != -1 || opts.noExportOnStart
            || opts.hasShareOptions()) {
            err << QStringLiteral("Control-specific options cannot be combined with 'api'") << Qt::endl;
            return zinc::daemon::kExitConfigError;
        }
        return runApiSubcommand(opts, apiPaths.socket, err);
    }

    zinc::daemon::ControlRequest req;
    QString cmdError;
    if (!buildControlRequest(opts, &req, &cmdError)) {
        err << cmdError << Qt::endl;
        return zinc::daemon::kExitConfigError;
    }

    const int timeoutMs = opts.timeoutMs > 0 ? opts.timeoutMs : 10000;
    const auto outcome = zinc::daemon::callControl(controlPaths.socket, req, timeoutMs);

    switch (outcome.kind) {
    case zinc::daemon::ControlCallOutcome::Kind::NoOwner:
        printControlError(opts,
                          QStringLiteral("no-owner"),
                          QStringLiteral("No running Zinc daemon owns this workspace"),
                          err);
        return zinc::daemon::kExitStartupError;
    case zinc::daemon::ControlCallOutcome::Kind::Unavailable:
        printControlError(opts,
                          outcome.reason.isEmpty() ? QStringLiteral("unavailable") : outcome.reason,
                          outcome.error.isEmpty()
                              ? QStringLiteral("Zinc daemon control endpoint is unavailable")
                              : outcome.error,
                          err);
        return zinc::daemon::kExitStartupError;
    case zinc::daemon::ControlCallOutcome::Kind::Response:
        break;
    }

    if (!outcome.response.ok) {
        printControlError(opts,
                          outcome.response.errorCode,
                          outcome.response.errorMessage.isEmpty()
                              ? outcome.response.errorCode
                              : outcome.response.errorMessage,
                          err);
        return 1;
    }

    if (req.command == QLatin1String("stop") && opts.wait) {
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < timeoutMs) {
            if (!zinc::ui::ownerAnswers(controlPaths.socket, 100)
                && !zinc::ui::ownerAnswers(apiPaths.socket, 100)) {
                break;
            }
            QThread::msleep(50);
        }
        if (zinc::ui::ownerAnswers(controlPaths.socket, 100)
            || zinc::ui::ownerAnswers(apiPaths.socket, 100)) {
            printControlError(opts,
                              QStringLiteral("timeout"),
                              QStringLiteral("Timed out waiting for daemon to stop"),
                              err);
            return zinc::daemon::kExitRuntimeError;
        }
    }

    QByteArray outBytes = QJsonDocument(outcome.response.result).toJson(
        opts.pretty ? QJsonDocument::Indented : QJsonDocument::Compact);
    outBytes.append('\n');
    if (!writeStdoutBytes(outBytes, err)) {
        return zinc::daemon::kExitRuntimeError;
    }
    return zinc::daemon::kExitOk;
}
