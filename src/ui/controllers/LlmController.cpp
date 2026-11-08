#include "ui/controllers/LlmController.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcessEnvironment>
#include <QUrl>
#include <QUuid>

namespace zinc::ui {

Q_LOGGING_CATEGORY(networkApiLog, "zinc.network.api")

namespace {

bool debugNetworkApiEnabled() {
    return qEnvironmentVariableIsSet("ZINC_DEBUG_NETWORK_API");
}

QString compactForLog(const QByteArray& bytes, qsizetype maxBytes = 4000) {
    auto text = QString::fromUtf8(bytes);
    if (text.size() <= maxBytes) return text;
    return text.left(maxBytes) + QStringLiteral("...<truncated>");
}

// Servers name the reasoning field differently: llama.cpp, vLLM and DeepSeek use
// reasoning_content; MLX, Ollama and OpenRouter use reasoning.
QString reasoningOf(const QJsonObject& part) {
    const auto content = part.value(QStringLiteral("reasoning_content")).toString();
    return content.isEmpty() ? part.value(QStringLiteral("reasoning")).toString() : content;
}

// Streamed chunks carry `delta`; a whole (non-streamed) reply carries `message`.
QString firstNonEmpty(const QString& a, const QString& b) {
    return a.isEmpty() ? b : a;
}

} // namespace

LlmController::LlmController(QObject* parent)
    : QObject(parent)
    , manager_(new QNetworkAccessManager(this)) {
}

LlmController::~LlmController() = default;

QJsonObject LlmController::buildChatCompletionRequest(const QString& model,
                                                      const QString& pageContext,
                                                      const QString& prompt,
                                                      int maxTokens) {
    // Sent to the model, not shown; stays English.
    const auto systemContent = QStringLiteral(
        "You are assisting with the current note page. Use the page context when it is relevant.\n\n" // i18n-ignore
        "Current page:\n%1") // i18n-ignore
                                   .arg(pageContext);

    QJsonObject request{
        {QStringLiteral("model"), model.trimmed()},
        {QStringLiteral("stream"), true},
        {QStringLiteral("messages"),
         QJsonArray{
             QJsonObject{{QStringLiteral("role"), QStringLiteral("system")},
                         {QStringLiteral("content"), systemContent}},
             QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                         {QStringLiteral("content"), prompt}},
         }},
    };
    if (maxTokens > 0) request.insert(QStringLiteral("max_tokens"), maxTokens);
    return request;
}

LlmController::StreamDelta LlmController::parseStreamDelta(const QByteArray& payload) {
    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(payload.trimmed(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return {};

    const auto choices = doc.object().value(QStringLiteral("choices")).toArray();
    if (choices.isEmpty()) return {};
    const auto choice = choices.first().toObject();
    const auto delta = choice.value(QStringLiteral("delta")).toObject();
    const auto message = choice.value(QStringLiteral("message")).toObject();
    return StreamDelta{
        firstNonEmpty(delta.value(QStringLiteral("content")).toString(),
                      message.value(QStringLiteral("content")).toString()),
        firstNonEmpty(reasoningOf(delta), reasoningOf(message)),
        choice.value(QStringLiteral("finish_reason")).toString(),
    };
}

QStringList LlmController::extractContentChunks(const QByteArray& payload) {
    const auto content = parseStreamDelta(payload).content;
    return content.isEmpty() ? QStringList{} : QStringList{content};
}

QString LlmController::formatHttpError(int statusCode,
                                       const QString& reason,
                                       const QByteArray& body,
                                       const QString& fallback) {
    QStringList parts;
    if (statusCode > 0) {
        const auto trimmedReason = reason.trimmed();
        parts << (trimmedReason.isEmpty()
                      ? QStringLiteral("HTTP %1").arg(statusCode)
                      : QStringLiteral("HTTP %1 %2").arg(statusCode).arg(trimmedReason));
    } else if (!fallback.trimmed().isEmpty()) {
        parts << fallback.trimmed();
    }

    const auto bodyText = QString::fromUtf8(body).trimmed();
    if (!bodyText.isEmpty()) {
        parts << bodyText;
    }

    if (parts.isEmpty()) {
        return QString(QT_TRANSLATE_NOOP("LlmController", "Network request failed."));
    }
    return parts.join(QStringLiteral("\n"));
}

QString LlmController::normalizeChatCompletionsUrl(const QString& apiUrl) {
    auto url = apiUrl.trimmed();
    while (url.endsWith('/')) {
        url.chop(1);
    }
    if (url.endsWith(QStringLiteral("/chat/completions"))) {
        return url;
    }
    return url + QStringLiteral("/chat/completions");
}

QString LlmController::sendChat(const QString& apiUrl,
                                const QString& model,
                                const QString& pageContext,
                                const QString& prompt,
                                int maxTokens) {
    const auto trimmedUrl = normalizeChatCompletionsUrl(apiUrl);
    const auto trimmedModel = model.trimmed();
    const auto trimmedPrompt = prompt.trimmed();
    const auto requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);

    if (trimmedUrl.isEmpty()) {
        // ChatBlock saves the failure in the block and translates it for display (decision 25).
        emit requestFailed(requestId, QString(QT_TRANSLATE_NOOP("LlmController", "LLM API URL is not configured.")));
        return requestId;
    }
    if (trimmedModel.isEmpty()) {
        emit requestFailed(requestId, QString(QT_TRANSLATE_NOOP("LlmController", "LLM model is not configured.")));
        return requestId;
    }
    if (trimmedPrompt.isEmpty()) {
        emit requestFailed(requestId, QString(QT_TRANSLATE_NOOP("LlmController", "Prompt is empty.")));
        return requestId;
    }

    QNetworkRequest request{QUrl(trimmedUrl)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Accept", "text/event-stream, application/json");

    const auto body = QJsonDocument(buildChatCompletionRequest(trimmedModel, pageContext, trimmedPrompt, maxTokens))
                          .toJson(QJsonDocument::Compact);
    if (debugNetworkApiEnabled()) {
        qCInfo(networkApiLog).noquote()
            << "LLM request"
            << "id=" << requestId
            << "url=" << trimmedUrl
            << "model=" << trimmedModel
            << "promptChars=" << trimmedPrompt.size()
            << "contextChars=" << pageContext.size()
            << "body=" << compactForLog(body);
    }
    auto* reply = manager_->post(request, body);
    streams_.insert(reply, StreamState{requestId});

    connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
        consumeReadyRead(reply);
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        finishReply(reply);
    });

    return requestId;
}

void LlmController::cancel(const QString& requestId) {
    for (auto it = streams_.begin(); it != streams_.end(); ++it) {
        if (it.value().requestId == requestId) {
            it.value().finished = true;
            it.key()->abort();
            return;
        }
    }
}

void LlmController::consumeReadyRead(QNetworkReply* reply) {
    auto it = streams_.find(reply);
    if (it == streams_.end()) return;

    auto& state = it.value();
    const auto bytes = reply->readAll();
    state.raw += bytes;
    state.lineBuffer += bytes;

    while (true) {
        const auto newline = state.lineBuffer.indexOf('\n');
        if (newline < 0) break;

        const auto line = state.lineBuffer.left(newline).trimmed();
        state.lineBuffer.remove(0, newline + 1);
        if (line.isEmpty()) continue;

        QByteArray payload = line;
        if (payload.startsWith("data:")) {
            payload = payload.mid(5).trimmed();
        } else if (!payload.startsWith('{') && payload != "[DONE]") {
            continue;
        }

        if (payload == "[DONE]") {
            state.finished = true;
            if (debugNetworkApiEnabled()) {
                qCInfo(networkApiLog) << "LLM stream done" << "id=" << state.requestId;
            }
            emit requestFinished(state.requestId, state.finishReason);
            continue;
        }

        if (debugNetworkApiEnabled()) {
            qCInfo(networkApiLog).noquote()
                << "LLM stream payload"
                << "id=" << state.requestId
                << compactForLog(payload);
        }
        emitPayloadChunks(&state, payload);
    }
}

void LlmController::finishReply(QNetworkReply* reply) {
    auto state = streams_.take(reply);
    const auto unread = reply->readAll();
    if (!unread.isEmpty()) {
        state.raw += unread;
        state.lineBuffer += unread;
    }
    const auto error = reply->error();
    const auto statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto reason = reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString();
    const auto errorText = formatHttpError(statusCode, reason, state.raw, reply->errorString());
    reply->deleteLater();

    if (state.finished) return;
    if (error != QNetworkReply::NoError) {
        if (debugNetworkApiEnabled()) {
            qCWarning(networkApiLog).noquote()
                << "LLM request failed"
                << "id=" << state.requestId
                << "status=" << statusCode
                << "reason=" << reason
                << "body=" << compactForLog(state.raw)
                << "error=" << errorText;
        }
        emit requestFailed(state.requestId, errorText);
        return;
    }

    const auto tail = state.lineBuffer.trimmed();
    if (!tail.isEmpty() && tail != "[DONE]") {
        QByteArray payload = tail;
        if (payload.startsWith("data:")) payload = payload.mid(5).trimmed();
        emitPayloadChunks(&state, payload);
    }
    if (!state.emittedChunk) {
        emitPayloadChunks(&state, state.raw);
    }
    if (debugNetworkApiEnabled()) {
        qCInfo(networkApiLog)
            << "LLM request finished"
            << "id=" << state.requestId
            << "status=" << statusCode
            << "emittedChunk=" << state.emittedChunk;
    }
    emit requestFinished(state.requestId, state.finishReason);
}

void LlmController::emitPayloadChunks(StreamState* state, const QByteArray& payload) {
    const auto delta = parseStreamDelta(payload);
    if (!delta.finishReason.isEmpty()) state->finishReason = delta.finishReason;
    if (!delta.reasoning.isEmpty()) {
        state->emittedChunk = true;
        emit reasoningReceived(state->requestId, delta.reasoning);
    }
    if (!delta.content.isEmpty()) {
        state->emittedChunk = true;
        emit chunkReceived(state->requestId, delta.content);
    }
}

} // namespace zinc::ui
