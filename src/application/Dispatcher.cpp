#include "application/Dispatcher.hpp"

#include <QJsonArray>
#include <QJsonDocument>

#include "application/Limits.hpp"
#include "application/Operations.hpp"

namespace zinc::application {

namespace {

ResponseEnvelope failure(const QJsonValue& id, const ExecutionContext& ctx, ApiError error, bool withWorkspace = true) {
    ResponseEnvelope r;
    r.id = id;
    r.ok = false;
    r.error = std::move(error);
    if (withWorkspace && ctx.services.workspace) r.workspace = ctx.services.workspace->token();
    return r;
}

ApiError limitError(const QString& name, qint64 max, qint64 actual, const QString& what) {
    return makeError(ErrorCode::LimitExceeded, what,
                     QJsonObject{{QStringLiteral("limit"), name}, {QStringLiteral("max"), max}, {QStringLiteral("actual"), actual}});
}

// Longest string (UTF-8 bytes) anywhere in the value.
qint64 longestString(const QJsonValue& v) {
    if (v.isString()) return v.toString().toUtf8().size();
    qint64 best = 0;
    if (v.isArray()) {
        for (const auto& item : v.toArray()) best = std::max(best, longestString(item));
    } else if (v.isObject()) {
        const auto obj = v.toObject();
        for (auto it = obj.begin(); it != obj.end(); ++it) best = std::max(best, longestString(it.value()));
    }
    return best;
}

} // namespace

std::optional<QString> RequestLedger::begin(const QString& id) {
    if (inFlight_.contains(id)) return QStringLiteral("in-flight");
    if (completedSet_.contains(id)) return QStringLiteral("completed");
    inFlight_.insert(id);
    return std::nullopt;
}

void RequestLedger::finish(const QString& id) {
    inFlight_.remove(id);
    if (completedSet_.contains(id)) return;
    completed_.push_back(id);
    completedSet_.insert(id);
    while (static_cast<int>(completed_.size()) > limits::kRecentRequestIds) {
        completedSet_.remove(completed_.front());
        completed_.pop_front();
    }
}

Dispatcher::Dispatcher(OperationRegistry registry) : registry_(std::move(registry)) {}

ResponseEnvelope Dispatcher::dispatch(const QByteArray& frame, const ExecutionContext& context, RequestLedger* ledger) const {
    const auto parsed = parseRequest(frame);
    if (!parsed.request) return failure(parsed.id, context, parsed.error, false);
    return dispatch(*parsed.request, context, ledger);
}

ResponseEnvelope Dispatcher::dispatch(const ParsedRequest& request, const ExecutionContext& baseContext, RequestLedger* ledger) const {
    ExecutionContext ctx = baseContext;
    ctx.registry = &registry_;
    const QJsonValue id = request.id;

    if (ledger) {
        if (const auto state = ledger->begin(request.id)) {
            return failure(id, ctx, makeError(ErrorCode::DuplicateRequest, QStringLiteral("Request id is already in use on this connection"),
                                              QJsonObject{{QStringLiteral("state"), *state}}));
        }
    }
    const auto done = [&](ResponseEnvelope r) {
        if (ledger) ledger->finish(request.id);
        return r;
    };

    const bool describe = request.method == QLatin1String("api.describe");
    if (request.apiVersion != kApiVersion && !describe) {
        return done(failure(id, ctx, makeError(ErrorCode::UnsupportedVersion,
                                               QStringLiteral("Unsupported apiVersion %1").arg(request.apiVersion),
                                               QJsonObject{{QStringLiteral("supported"), QJsonArray{kApiVersion}}})));
    }

    const auto* op = registry_.find(request.method);
    if (!op) {
        return done(failure(id, ctx, makeError(ErrorCode::UnsupportedOperation, QStringLiteral("Unknown operation: ") + request.method,
                                               QJsonObject{{QStringLiteral("method"), request.method}})));
    }
    if (const auto denied = requireCapability(ctx, op->capability)) return done(failure(id, ctx, *denied));

    if (request.workspace) {
        if (!ctx.services.workspace) {
            return done(failure(id, ctx, makeError(ErrorCode::WorkspaceUnavailable,
                                                   ctx.services.unavailableMessage.isEmpty() ? QStringLiteral("No workspace is open") : ctx.services.unavailableMessage,
                                                   QJsonObject{{QStringLiteral("reason"), ctx.services.unavailableReason}})));
        }
        if (*request.workspace != ctx.services.workspace->token()) {
            return done(failure(id, ctx, makeError(ErrorCode::WorkspaceUnavailable,
                                                   QStringLiteral("The request names a different workspace than the one this instance has open"),
                                                   QJsonObject{{QStringLiteral("reason"), QStringLiteral("mismatch")}})));
        }
    }
    if (op->requiresWorkspace && !ctx.services.workspace) {
        auto message = ctx.services.unavailableMessage;
        if (message.isEmpty()) message = QStringLiteral("No workspace is open. Open a workspace in Zinc or use --db for compatibility storage.");
        return done(failure(id, ctx, makeError(ErrorCode::WorkspaceUnavailable, message,
                                               QJsonObject{{QStringLiteral("reason"), ctx.services.unavailableReason}})));
    }
    if (op->requiresUi && !ctx.services.hasUi) {
        return done(failure(id, ctx, makeError(ErrorCode::UiRequired, QStringLiteral("This operation needs a running Zinc window"))));
    }
    if (op->requiresOrigin && !ctx.origin) {
        return done(failure(id, ctx, makeError(ErrorCode::PermissionDenied, QStringLiteral("This operation needs an origin the caller does not have"),
                                               QJsonObject{{QStringLiteral("capability"), QStringLiteral("context.read")}})));
    }

    if (!ctx.unbounded) {
        const auto longest = longestString(request.params);
        if (longest > limits::kMaxStringBytes) {
            return done(failure(id, ctx, limitError(QStringLiteral("maxStringBytes"), limits::kMaxStringBytes, longest,
                                                    QStringLiteral("A string in params exceeds the string limit"))));
        }
    }
    if (const auto violation = validateAgainstSchema(request.params, op->params)) {
        // Too many blocks in one batch is a limit, not a malformed request: nothing is truncated.
        if (violation->keyword == QLatin1String("maxItems") && violation->path == QLatin1String("params.blocks")) {
            return done(failure(id, ctx, limitError(QStringLiteral("maxBlocksPerInsert"), limits::kMaxBlocksPerInsert,
                                                    request.params.value(QStringLiteral("blocks")).toArray().size(),
                                                    QStringLiteral("Too many blocks in one insert")))); // i18n-ignore: API protocol text stays English
        }
        if (violation->keyword == QLatin1String("maxItems") && violation->path == QLatin1String("params.operations")) {
            return done(failure(id, ctx, limitError(QStringLiteral("maxOperationsPerBatch"), limits::kMaxBatchSteps,
                                                    request.params.value(QStringLiteral("operations")).toArray().size(),
                                                    QStringLiteral("Too many operations in one batch")))); // i18n-ignore: API protocol text stays English
        }
        QString message = violation->message;
        if (op->rewriteViolation) {
            if (const auto rewritten = op->rewriteViolation(*violation)) message = *rewritten;
        }
        return done(failure(id, ctx, makeError(ErrorCode::InvalidArguments, message,
                                               QJsonObject{{QStringLiteral("path"), violation->path}, {QStringLiteral("reason"), violation->keyword}})));
    }
    if (ctx.cancellation.isCancelled()) {
        return done(failure(id, ctx, makeError(ErrorCode::Cancelled, QStringLiteral("The request was cancelled"))));
    }

    auto result = op->handler(ctx, request.params);
    if (result.is_err()) return done(failure(id, ctx, result.unwrap_err()));

    ResponseEnvelope response;
    response.id = id;
    response.ok = true;
    response.result = result.unwrap();
    if (ctx.services.workspace) response.workspace = ctx.services.workspace->token();

    // A mutation that committed always reports success (its responses are small by construction).
    if (!ctx.unbounded && !op->mutates) {
        const auto longest = longestString(response.result);
        if (longest > limits::kMaxStringBytes) {
            return done(failure(id, ctx, limitError(QStringLiteral("maxStringBytes"), limits::kMaxStringBytes, longest,
                                                    QStringLiteral("The result contains a string larger than the string limit"))));
        }
        const auto frameBytes = serializeResponse(response).size();
        if (frameBytes > limits::kMaxFrameBytes) {
            return done(failure(id, ctx, limitError(QStringLiteral("maxFrameBytes"), limits::kMaxFrameBytes, frameBytes,
                                                    QStringLiteral("The response is larger than the frame limit"))));
        }
    }
    return done(std::move(response));
}

int exitStatus(const ResponseEnvelope& response) {
    if (response.ok) return 0;
    // A code from a newer server (parsed as internal-error with the original text kept) is a generic failure.
    if (response.error.details.contains(QStringLiteral("unknownCode"))) return 1;
    return exitStatusFor(response.error.code);
}

} // namespace zinc::application
