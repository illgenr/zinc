#include "ui/application/ApiCommand.hpp"

#include <QByteArray>
#include <QFile>
#include <QObject>
#include <QTextStream>

#include <cstdio>

#include "application/Dispatcher.hpp"
#include "application/Limits.hpp"
#include "ui/DataStore.hpp"
#include "ui/application/ApiRouting.hpp"
#include "ui/application/DataStoreServices.hpp"

namespace zinc::ui {

bool is_api_invocation(const QStringList& arguments) {
    for (int i = 0; i < arguments.size(); ++i) {
        const auto& arg = arguments.at(i);
        if (arg.startsWith(QLatin1Char('-'))) {
            // --db is the only option that may precede the command with a separate value.
            if (arg == QStringLiteral("--db") || arg == QStringLiteral("-db")) ++i;
            continue;
        }
        return arg == QStringLiteral("api");
    }
    return false;
}

ApiCommandArguments parse_api_arguments(const QStringList& arguments) {
    ApiCommandArguments out;
    bool sawCommand = false;
    for (int i = 0; i < arguments.size(); ++i) {
        const auto& arg = arguments.at(i);
        if (arg == QStringLiteral("--pretty")) {
            out.pretty = true;
        } else if (arg == QStringLiteral("--db") || arg == QStringLiteral("-db")) {
            if (i + 1 >= arguments.size()) {
                out.error = QStringLiteral("zinc api: option '%1' needs a value").arg(arg);
                return out;
            }
            out.dbPath = arguments.at(++i);
        } else if (arg.startsWith(QStringLiteral("--db="))) {
            out.dbPath = arg.mid(5);
        } else if (!arg.startsWith(QLatin1Char('-')) && !sawCommand && arg == QStringLiteral("api")) {
            sawCommand = true;
        } else {
            out.error = QStringLiteral("zinc api: unexpected argument '%1' (usage: zinc api [--db <path>] [--pretty])").arg(arg);
            return out;
        }
    }
    return out;
}

namespace {

QByteArray read_frame(FILE* in) {
    QFile file;
    if (!file.open(in, QIODevice::ReadOnly)) return {};
    QByteArray data;
    const qint64 cap = application::limits::kMaxFrameBytes + 1;
    while (data.size() < cap) {
        const auto chunk = file.read(std::min<qint64>(65536, cap - data.size()));
        if (chunk.isEmpty()) break;
        data.append(chunk);
    }
    return data;
}

} // namespace

int run_api_command(const QStringList& arguments) {
    QTextStream err(stderr);
    const auto parsed = parse_api_arguments(arguments);
    if (!parsed.error.isEmpty()) {
        err << parsed.error << Qt::endl;
        return 2;
    }
    if (!parsed.dbPath.isEmpty()) qputenv("ZINC_DB_PATH", parsed.dbPath.toUtf8());

    const auto frame = read_frame(stdin);
    const auto request = application::parseRequest(frame);

    application::ResponseEnvelope response;
    if (!request.request) {
        response.id = request.id;
        response.ok = false;
        response.error = request.error;
    } else {
        // The owning GUI instance executes it when there is one (live documents included); otherwise this
        // process does, headlessly, holding the ownership claim until it is done. An owner that does not
        // answer is workspace-unavailable: this process never opens a second writer.
        auto routed = routeRequest(*request.request, routingOptionsFromEnvironment());
        if (routed.kind != RoutedOutcome::Kind::Headless) {
            response = routed.response;
        } else {
            DataStore store;
            QString storeErrors;
            QObject::connect(&store, &DataStore::error, &store, [&](const QString& message) {
                err << message << Qt::endl;
                storeErrors += message + QLatin1Char('\n');
            });
            const bool opened = store.restoreWorkspaceSelection() && store.isReady();
            const application::Dispatcher dispatcher;
            application::RequestLedger ledger;
            if (opened) {
                const DataStoreServices services(store);
                response = dispatcher.dispatch(*request.request, services.context(false), &ledger);
            } else {
                const auto locked = storeErrors.contains(QStringLiteral("lock"), Qt::CaseInsensitive);
                response = dispatcher.dispatch(
                    *request.request,
                    unavailableContext(locked ? QStringLiteral("locked") : QStringLiteral("none-open"),
                                       locked ? QStringLiteral("The workspace is open in another Zinc process") // i18n-ignore: API protocol text stays English
                                              : QStringLiteral("No workspace is open. Open a workspace in Zinc or use --db for compatibility storage.")), // i18n-ignore: API protocol text stays English
                    &ledger);
            }
        }
    }

    auto bytes = application::serializeResponse(response, parsed.pretty);
    bytes.append('\n');
    QFile out;
    if (!out.open(stdout, QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.flush()) {
        err << "zinc api: could not write the response to stdout" << Qt::endl;
        return 4;
    }
    return application::exitStatus(response);
}

} // namespace zinc::ui
