#include "ui/application/ScriptApi.hpp"

#include "application/ApiError.hpp"
#include "application/Dispatcher.hpp"

namespace zinc::ui {

namespace {

ScriptApi::ContextProvider& provider() {
    static ScriptApi::ContextProvider p;
    return p;
}

const application::Dispatcher& dispatcher() {
    static const application::Dispatcher d;
    return d;
}

application::ResponseEnvelope failure(const QString& id, application::ApiError error) {
    application::ResponseEnvelope r;
    r.id = id;
    r.ok = false;
    r.error = std::move(error);
    return r;
}

} // namespace

void ScriptApi::setContextProvider(ContextProvider p) {
    provider() = std::move(p);
}

bool ScriptApi::available() {
    return static_cast<bool>(provider());
}

QString ScriptApi::workspaceToken() {
    if (!provider()) return {};
    const auto ctx = provider()();
    return ctx.services.workspace ? ctx.services.workspace->token() : QString();
}

QSet<QString> ScriptApi::gambitCellCapabilities() {
    namespace cap = application::capability;
    return {cap::kWorkspaceRead, cap::kDocumentRead, cap::kDocumentWrite, cap::kContextRead};
}

QSet<QString> ScriptApi::biwaCellCapabilities() {
    namespace cap = application::capability;
    return {cap::kWorkspaceRead, cap::kDocumentRead, cap::kDocumentWrite, cap::kContextRead};
}

QSet<QString> ScriptApi::extensionCapabilitiesFor(const QStringList& declaredCapabilities) {
    namespace cap = application::capability;
    static const QSet<QString> known{
        cap::kWorkspaceRead, cap::kWorkspaceWrite, cap::kDocumentRead,
        cap::kDocumentWrite, cap::kContextRead,    cap::kUiNavigate,
    };
    QSet<QString> granted;
    for (const QString& c : declaredCapabilities) {
        if (known.contains(c)) {
            granted.insert(c);
        }
    }
    return granted;
}

application::ResponseEnvelope ScriptApi::call(const ScriptOrigin& origin, application::RequestLedger& ledger,
                                              quint64 evalId, quint64 callId, const QString& method,
                                              const QJsonObject& params, bool cancelled,
                                              const QSet<QString>& capabilities,
                                              const QString& caller) {
    using application::ErrorCode;
    const QString id = QStringLiteral("e%1-a%2").arg(evalId).arg(callId);
    if (cancelled) {
        return failure(id, application::makeError(ErrorCode::Cancelled, QStringLiteral("The evaluation was stopped"))); // i18n-ignore: API protocol text
    }
    if (!provider()) {
        return failure(id, application::makeError(ErrorCode::WorkspaceUnavailable, QStringLiteral("The application API is not available"), // i18n-ignore: API protocol text
                                                  QJsonObject{{QStringLiteral("reason"), QStringLiteral("none-open")}}));
    }
    application::ExecutionContext ctx = provider()();
    const QString current = ctx.services.workspace ? ctx.services.workspace->token() : QString();
    if (current.isEmpty() || current != origin.workspace) {
        // The workspace the cell started in is gone: never answer from another one.
        return failure(id, application::makeError(
                               ErrorCode::StaleTarget, QStringLiteral("The workspace changed since this cell started running"), // i18n-ignore: API protocol text
                               QJsonObject{{QStringLiteral("reason"), QStringLiteral("workspace-changed")}}));
    }
    ctx.capabilities = capabilities;
    ctx.caller = caller;
    ctx.unbounded = false;
    if (!origin.blockHandle.isEmpty() || origin.selection.has_value()) {
        application::Origin o;
        o.pageId = origin.pageId;
        o.blockHandle = origin.blockHandle;
        o.epoch = origin.epoch;
        o.generation = origin.generation;
        o.selection = origin.selection;
        ctx.origin = o;
    }
    application::ParsedRequest request;
    request.apiVersion = application::kApiVersion;
    request.id = id;
    request.method = method;
    request.workspace = origin.workspace;
    request.params = params;
    return dispatcher().dispatch(request, ctx, &ledger);
}

} // namespace zinc::ui
