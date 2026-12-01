#include "extensions/ExtensionProtocol.hpp"

#include "extensions/UiSchema.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>
#include <QtEndian>

#include <algorithm>

namespace zinc::extensions {

namespace {

qsizetype utf8Size(const QString& text) {
    return text.toUtf8().size();
}

bool hasOnlyKeys(const QJsonObject& object, const QSet<QString>& allowed) {
    const QStringList keys = object.keys();
    return std::all_of(keys.cbegin(), keys.cend(),
                       [&](const QString& key) { return allowed.contains(key); });
}

std::optional<QStringList> stringList(const QJsonValue& value) {
    if (!value.isArray()) {
        return std::nullopt;
    }
    QStringList out;
    for (const QJsonValue& item : value.toArray()) {
        if (!item.isString()) {
            return std::nullopt;
        }
        out.append(item.toString());
    }
    return out;
}

bool isProtocolVersion(const QJsonValue& value) {
    return value.isDouble() && value.toDouble() == kProtocolVersion;
}

ExtensionError badRequest(const QString& message) {
    return ExtensionError{codes::kBadRequest, message, {}, 0};
}

const QRegularExpression& errorCodePattern() {
    static const QRegularExpression pattern(QStringLiteral("^[a-z][a-z-]{0,63}$"));
    return pattern;
}

std::optional<ResultKind> parseResultKind(const QString& kind) {
    if (kind == QLatin1String("message")) {  // i18n-ignore: protocol text
        return ResultKind::Message;
    }
    if (kind == QLatin1String("replaceSelection")) {  // i18n-ignore: protocol text
        return ResultKind::ReplaceSelection;
    }
    if (kind == QLatin1String("showDialog")) {  // i18n-ignore: protocol text
        return ResultKind::ShowDialog;
    }
    if (kind == QLatin1String("updatePanel")) {  // i18n-ignore: protocol text
        return ResultKind::UpdatePanel;
    }
    if (kind == QLatin1String("setStatus")) {  // i18n-ignore: protocol text
        return ResultKind::SetStatus;
    }
    if (kind == QLatin1String("effects")) {  // i18n-ignore: protocol text
        return ResultKind::Effects;
    }
    return std::nullopt;
}

std::optional<QString> requiredCapability(ResultKind kind) {
    switch (kind) {
    case ResultKind::Message:
    case ResultKind::Effects:  // each part is checked on its own
        return std::nullopt;
    case ResultKind::ReplaceSelection:
        return kCapSelectionReplace;
    case ResultKind::ShowDialog:
        return kCapUiDialog;
    case ResultKind::UpdatePanel:
        return kCapUiPanel;
    case ResultKind::SetStatus:
        return kCapUiStatusBar;
    }
    return std::nullopt;
}

qsizetype maxTextBytes(ResultKind kind) {
    return kind == ResultKind::Message ? limits::kMaxMessageBytes : limits::kMaxResultTextBytes;
}

RunOutcome malformed(const QString& message) {
    return failure(codes::kMalformedResult, message);
}

using Parsed = Result<CommandResult, ExtensionError>;

Parsed parsedError(const QString& code, const QString& message) {
    return Parsed::err(ExtensionError{code, message, {}, 0});
}

// A result that already passed validation, as a CommandResult.
CommandResult makeResult(ResultKind kind, const QJsonObject& object) {
    CommandResult result;
    result.kind = kind;
    if (kind == ResultKind::Message || kind == ResultKind::ReplaceSelection) {
        result.text = object.value(QStringLiteral("text")).toString();
    } else {
        result.payload = object;
    }
    return result;
}

std::optional<QString> validateUiKind(ResultKind kind, const QJsonObject& object) {
    switch (kind) {
    case ResultKind::ShowDialog:
        return validateShowDialog(object);
    case ResultKind::UpdatePanel:
        return validateUpdatePanel(object);
    case ResultKind::SetStatus:
        return validateSetStatus(object);
    default:
        return std::nullopt;
    }
}

Parsed parseResultObject(const QJsonObject& result, const QStringList& granted, bool nested) {
    const auto kind = result.value(QStringLiteral("kind")).isString()
        ? parseResultKind(result.value(QStringLiteral("kind")).toString())
        : std::nullopt;
    if (!kind) {
        return parsedError(codes::kMalformedResult, QStringLiteral("unknown result kind"));
    }
    if (*kind == ResultKind::Effects) {
        if (nested) {
            return parsedError(codes::kMalformedResult, QStringLiteral("effects cannot be nested"));
        }
        const QJsonValue list = result.value(QStringLiteral("effects"));
        if (!hasOnlyKeys(result, {QStringLiteral("kind"), QStringLiteral("effects")}) || !list.isArray()
            || list.toArray().isEmpty() || list.toArray().size() > limits::kMaxEffects) {
            return parsedError(codes::kMalformedResult,
                               QStringLiteral("effects must be a list of 1 to %1 results").arg(limits::kMaxEffects));
        }
        QSet<ResultKind> singles;
        for (const QJsonValue& item : list.toArray()) {
            if (!item.isObject()) {
                return parsedError(codes::kMalformedResult, QStringLiteral("every effect must be an object"));
            }
            auto part = parseResultObject(item.toObject(), granted, true);
            if (part.is_err()) {
                return part;
            }
            const ResultKind partKind = part.unwrap().kind;
            if (partKind == ResultKind::ShowDialog) {
                return parsedError(codes::kMalformedResult, QStringLiteral("a dialog cannot be one of several effects"));
            }
            if ((partKind == ResultKind::Message || partKind == ResultKind::ReplaceSelection)
                && singles.contains(partKind)) {
                return parsedError(codes::kMalformedResult, QStringLiteral("at most one message and one replacement"));
            }
            singles.insert(partKind);
        }
        CommandResult out;
        out.kind = ResultKind::Effects;
        out.payload = result;
        return Parsed::ok(out);
    }
    if (*kind == ResultKind::Message || *kind == ResultKind::ReplaceSelection) {
        if (!hasOnlyKeys(result, {QStringLiteral("kind"), QStringLiteral("text")})
            || !result.value(QStringLiteral("text")).isString()) {
            return parsedError(codes::kMalformedResult,
                               QStringLiteral("result must be {kind, text} with string values"));
        }
        if (utf8Size(result.value(QStringLiteral("text")).toString()) > maxTextBytes(*kind)) {
            return parsedError(codes::kMalformedResult, QStringLiteral("result text exceeds the size limit"));
        }
    } else if (const auto problem = validateUiKind(*kind, result)) {
        return parsedError(codes::kMalformedResult, *problem);
    }
    if (const auto needed = requiredCapability(*kind); needed && !granted.contains(*needed)) {
        return parsedError(codes::kUnauthorizedResult,
                           QStringLiteral("result needs the %1 capability").arg(*needed));
    }
    return Parsed::ok(makeResult(*kind, result));
}

RunOutcome parseSuccess(const QJsonObject& root, const QStringList& granted, const QString& log) {
    const QJsonValue resultValue = root.value(QStringLiteral("result"));
    if (!resultValue.isObject() || root.contains(QStringLiteral("error"))) {
        return malformed(QStringLiteral("successful response needs exactly one result object"));
    }
    auto parsed = parseResultObject(resultValue.toObject(), granted, false);
    if (parsed.is_err()) {
        const ExtensionError& error = parsed.unwrap_err();
        return failure(error.code, error.message);
    }
    RunOutcome outcome;
    outcome.result = parsed.unwrap();
    outcome.log = log;
    return outcome;
}

RunOutcome parseFailure(const QJsonObject& root, const QString& log) {
    const QJsonValue errorValue = root.value(QStringLiteral("error"));
    if (!errorValue.isObject() || root.contains(QStringLiteral("result"))) {
        return malformed(QStringLiteral("failed response needs exactly one error object"));
    }
    const QJsonObject error = errorValue.toObject();
    const QJsonValue code = error.value(QStringLiteral("code"));
    const QJsonValue message = error.value(QStringLiteral("message"));
    const QJsonValue file = error.value(QStringLiteral("file"));
    const QJsonValue line = error.value(QStringLiteral("line"));
    const bool shapeOk =
        hasOnlyKeys(error, {QStringLiteral("code"), QStringLiteral("message"),
                            QStringLiteral("file"), QStringLiteral("line")})
        && code.isString() && errorCodePattern().match(code.toString()).hasMatch()
        && message.isString() && utf8Size(message.toString()) <= limits::kMaxErrorMessageBytes
        && (file.isUndefined() || (file.isString() && file.toString().size() <= 255))
        && (line.isUndefined()
            || (line.isDouble() && line.toDouble() >= 0 && line.toDouble() == line.toInt()));
    if (!shapeOk) {
        return malformed(QStringLiteral("error must be {code, message, file?, line?}"));
    }
    RunOutcome outcome;
    outcome.error = ExtensionError{code.toString(), message.toString(), file.toString(),
                                   line.toInt()};
    outcome.log = log;
    return outcome;
}

}  // namespace

QByteArray encodeFrame(const QByteArray& payload) {
    QByteArray frame(4, Qt::Uninitialized);
    qToBigEndian(static_cast<quint32>(payload.size()), frame.data());
    frame.append(payload);
    return frame;
}

FrameRead decodeFrame(const QByteArray& buffer, qsizetype maxPayloadBytes) {
    if (buffer.size() < 4) {
        return {};
    }
    const auto length = static_cast<qsizetype>(qFromBigEndian<quint32>(buffer.constData()));
    if (length > maxPayloadBytes) {
        return {FrameStatus::TooLarge, {}, 0};
    }
    if (buffer.size() < 4 + length) {
        return {};
    }
    return {FrameStatus::Complete, buffer.mid(4, length), 4 + length};
}

QJsonObject buildCommandInput(const QString& command, const QStringList& capabilities,
                              const QString& selection, const QJsonObject& dialog) {
    QJsonObject input{{QStringLiteral("command"), command}};
    if (capabilities.contains(kCapSelectionRead)) {
        input.insert(QStringLiteral("selection"), selection);
    }
    if (!dialog.isEmpty()) {
        input.insert(QStringLiteral("dialog"), dialog);
    }
    return input;
}

QJsonObject requestToJson(const RunRequest& request) {
    QJsonObject object{
        {QStringLiteral("protocol"), kProtocolVersion},
        {QStringLiteral("type"), QStringLiteral("run")},
        {QStringLiteral("apiVersion"), kApiVersion},
        {QStringLiteral("package"), request.packageId},
        {QStringLiteral("entry"), request.entry},
        {QStringLiteral("source"), request.source},
        {QStringLiteral("command"), request.command},
        {QStringLiteral("capabilities"), QJsonArray::fromStringList(request.capabilities)},
        {QStringLiteral("input"), request.input},
        {QStringLiteral("timeoutMs"), request.timeoutMs},
    };
    if (!request.initPath.isEmpty()) {
        object.insert(QStringLiteral("init"),
                      QJsonObject{{QStringLiteral("path"), request.initPath}});
    }
    return object;
}

QByteArray serializeRequest(const RunRequest& request) {
    return QJsonDocument(requestToJson(request)).toJson(QJsonDocument::Compact);
}

Result<RunRequest, ExtensionError> parseRequest(const QByteArray& json) {
    using R = Result<RunRequest, ExtensionError>;
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return R::err(badRequest(QStringLiteral("request is not a JSON object")));
    }
    const QJsonObject root = doc.object();
    if (!isProtocolVersion(root.value(QStringLiteral("protocol")))) {
        return R::err(badRequest(QStringLiteral("unsupported protocol version")));
    }
    if (root.value(QStringLiteral("type")).toString() != QLatin1String("run")) {
        return R::err(badRequest(QStringLiteral("unknown request type")));
    }
    if (root.value(QStringLiteral("apiVersion")).toInt(-1) != kApiVersion) {
        return R::err(ExtensionError{codes::kUnsupportedApi,
                                     QStringLiteral("unsupported extension API version"), {}, 0});
    }
    const auto capabilities = stringList(root.value(QStringLiteral("capabilities")));
    const QJsonValue input = root.value(QStringLiteral("input"));
    const QJsonValue source = root.value(QStringLiteral("source"));
    const QJsonValue timeout = root.value(QStringLiteral("timeoutMs"));
    if (!capabilities || !input.isObject() || !source.isString()
        || !root.value(QStringLiteral("command")).isString()
        || !root.value(QStringLiteral("package")).isString()
        || !root.value(QStringLiteral("entry")).isString() || !timeout.isDouble()) {
        return R::err(badRequest(QStringLiteral("request fields are missing or mistyped")));
    }
    if (utf8Size(source.toString()) > limits::kMaxSourceBytes
        || utf8Size(input.toObject().value(QStringLiteral("selection")).toString())
               > limits::kMaxSelectionBytes) {
        return R::err(badRequest(QStringLiteral("request exceeds the size limits")));
    }
    QString initPath;
    if (const QJsonValue init = root.value(QStringLiteral("init")); !init.isUndefined()) {
        const QJsonValue path = init.isObject() ? init.toObject().value(QStringLiteral("path"))
                                                 : QJsonValue();
        if (!path.isString() || path.toString().isEmpty()
            || utf8Size(path.toString()) > limits::kMaxInitPathBytes
            || init.toObject().size() != 1) {
            return R::err(badRequest(QStringLiteral("init must be {path}")));
        }
        initPath = path.toString();
    }
    RunRequest request;
    request.initPath = initPath;
    request.packageId = root.value(QStringLiteral("package")).toString();
    request.entry = root.value(QStringLiteral("entry")).toString();
    request.source = source.toString();
    request.command = root.value(QStringLiteral("command")).toString();
    request.capabilities = *capabilities;
    request.input = input.toObject();
    request.timeoutMs = std::clamp(timeout.toInt(), 1, limits::kMaxTimeoutMs);
    return R::ok(std::move(request));
}

RunOutcome failure(const QString& code, const QString& message) {
    RunOutcome outcome;
    outcome.error = ExtensionError{code, message, {}, 0};
    return outcome;
}

RunOutcome parseResponse(const QByteArray& json, const QStringList& grantedCapabilities) {
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return malformed(QStringLiteral("response is not a JSON object"));
    }
    const QJsonObject root = doc.object();
    if (!hasOnlyKeys(root, {QStringLiteral("protocol"), QStringLiteral("ok"),
                            QStringLiteral("result"), QStringLiteral("error"),
                            QStringLiteral("log")})) {
        return malformed(QStringLiteral("response has unexpected fields"));
    }
    if (!isProtocolVersion(root.value(QStringLiteral("protocol")))) {
        return failure(codes::kProtocolError, QStringLiteral("unsupported protocol version"));
    }
    const QJsonValue ok = root.value(QStringLiteral("ok"));
    const QJsonValue logValue = root.value(QStringLiteral("log"));
    if (!ok.isBool() || !(logValue.isUndefined() || logValue.isString())
        || utf8Size(logValue.toString()) > limits::kMaxLogBytes) {
        return malformed(QStringLiteral("response envelope is malformed"));
    }
    return ok.toBool() ? parseSuccess(root, grantedCapabilities, logValue.toString())
                       : parseFailure(root, logValue.toString());
}

QString resultKindName(ResultKind kind) {
    switch (kind) {
    case ResultKind::Message: return QStringLiteral("message");
    case ResultKind::ReplaceSelection: return QStringLiteral("replaceSelection");
    case ResultKind::ShowDialog: return QStringLiteral("showDialog");
    case ResultKind::UpdatePanel: return QStringLiteral("updatePanel");
    case ResultKind::SetStatus: return QStringLiteral("setStatus");
    case ResultKind::Effects: return QStringLiteral("effects");
    }
    return QStringLiteral("message");
}

QList<CommandResult> resultParts(const CommandResult& result) {
    if (result.kind != ResultKind::Effects) {
        return {result};
    }
    QList<CommandResult> parts;
    for (const QJsonValue& item : result.payload.value(QStringLiteral("effects")).toArray()) {
        const QJsonObject object = item.toObject();
        const auto kind = parseResultKind(object.value(QStringLiteral("kind")).toString());
        if (kind) {
            parts.append(makeResult(*kind, object));
        }
    }
    return parts;
}

QByteArray serializeReadyFrame(const QStringList& assist, int api) {
    QJsonObject object{{QStringLiteral("protocol"), kProtocolVersion},
                       {QStringLiteral("op"), QStringLiteral("ready")}};
    if (!assist.isEmpty()) {
        object.insert(QStringLiteral("assist"), QJsonArray::fromStringList(assist));
    }
    if (api > 0) {
        object.insert(QStringLiteral("api"), api);
    }
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray serializeInitDoneFrame(bool ok) {
    return QJsonDocument(QJsonObject{{QStringLiteral("protocol"), kProtocolVersion},
                                     {QStringLiteral("op"), QStringLiteral("initDone")},
                                     {QStringLiteral("ok"), ok}})
        .toJson(QJsonDocument::Compact);
}

std::optional<HelperControlFrame> parseHelperControlFrame(const QByteArray& json) {
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::nullopt;
    }
    const QJsonObject root = doc.object();
    if (!isProtocolVersion(root.value(QStringLiteral("protocol")))) {
        return std::nullopt;
    }
    const QString op = root.value(QStringLiteral("op")).toString();
    if (op == QLatin1String("ready")) {
        if (!hasOnlyKeys(root, {QStringLiteral("protocol"), QStringLiteral("op"),
                                QStringLiteral("assist"), QStringLiteral("api")})) {
            return std::nullopt;
        }
        HelperControlFrame frame{HelperControlKind::Ready, true, {}, 0};
        const QJsonValue api = root.value(QStringLiteral("api"));
        if (!api.isUndefined()) {
            if (!api.isDouble() || api.toDouble() < 1 || api.toDouble() > 1000
                || api.toDouble() != static_cast<int>(api.toDouble())) {
                return std::nullopt;
            }
            frame.api = static_cast<int>(api.toDouble());
        }
        const QJsonValue assist = root.value(QStringLiteral("assist"));
        if (!assist.isUndefined()) {
            if (!assist.isArray() || assist.toArray().size() > 8) {
                return std::nullopt;
            }
            for (const QJsonValue& op : assist.toArray()) {
                if (!op.isString() || op.toString().isEmpty() || op.toString().size() > 32) {
                    return std::nullopt;
                }
                frame.assist.append(op.toString());
            }
        }
        return frame;
    }
    if (op == QLatin1String("initDone")) {
        const QJsonValue ok = root.value(QStringLiteral("ok"));
        if (!ok.isBool()
            || !hasOnlyKeys(root, {QStringLiteral("protocol"), QStringLiteral("op"),
                                   QStringLiteral("ok")})) {
            return std::nullopt;
        }
        return HelperControlFrame{HelperControlKind::InitDone, ok.toBool(), {}};
    }
    return std::nullopt;
}

}  // namespace zinc::extensions
