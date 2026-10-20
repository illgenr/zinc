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

QString contentFromChoice(const QJsonObject& choice) {
    const auto delta = choice.value(QStringLiteral("delta")).toObject();
    const auto deltaContent = delta.value(QStringLiteral("content")).toString();
    if (!deltaContent.isEmpty()) return deltaContent;

    const auto message = choice.value(QStringLiteral("message")).toObject();
    return message.value(QStringLiteral("content")).toString();
}

QString firstContentChunk(const QJsonObject& obj) {
    const auto choices = obj.value(QStringLiteral("choices")).toArray();
    if (choices.isEmpty()) return {};
    return contentFromChoice(choices.first().toObject());
}

} // namespace

LlmController::LlmController(QObject* parent)
    : QObject(parent)
    , manager_(new QNetworkAccessManager(this)) {
}

LlmController::~LlmController() = default;

QJsonObject LlmController::buildChatCompletionRequest(const QString& model,
                                                      const QString& pageContext,
                                                      const QString& prompt) {
    // Sent to the model, not shown; stays English.
    const auto systemContent = QStringLiteral(
        "You are assisting with the current note page. Use the page context when it is relevant.\n\n" // i18n-ignore
        "Current page:\n%1") // i18n-ignore
                                   .arg(pageContext);

    return QJsonObject{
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
}

QStringList LlmController::extractContentChunks(const QByteArray& payload) {
    QStringList chunks;
    const auto trimmed = QString::fromUtf8(payload).trimmed();
    if (trimmed.isEmpty() || trimmed == QStringLiteral("[DONE]")) return chunks;

    QJsonParseError err{};
    const auto doc = QJsonDocument::fromJson(payload.trimmed(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return chunks;

    const auto chunk = firstContentChunk(doc.object());
    if (!chunk.isEmpty()) chunks << chunk;
    return chunks;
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
                                const QString& prompt) {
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

    const auto body = QJsonDocument(buildChatCompletionRequest(trimmedModel, pageContext, trimmedPrompt))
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
            emit requestFinished(state.requestId);
            continue;
        }

        if (debugNetworkApiEnabled()) {
            qCInfo(networkApiLog).noquote()
                << "LLM stream payload"
                << "id=" << state.requestId
                << compactForLog(payload);
        }
        emitPayloadChunks(state.requestId, payload, &state.emittedChunk);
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
        emitPayloadChunks(state.requestId, payload, &state.emittedChunk);
    }
    if (!state.emittedChunk) {
        emitPayloadChunks(state.requestId, state.raw, &state.emittedChunk);
    }
    if (debugNetworkApiEnabled()) {
        qCInfo(networkApiLog)
            << "LLM request finished"
            << "id=" << state.requestId
            << "status=" << statusCode
            << "emittedChunk=" << state.emittedChunk;
    }
    emit requestFinished(state.requestId);
}

void LlmController::emitPayloadChunks(const QString& requestId,
                                      const QByteArray& payload,
                                      bool* emittedChunk) {
    const auto chunks = extractContentChunks(payload);
    for (const auto& chunk : chunks) {
        *emittedChunk = true;
        emit chunkReceived(requestId, chunk);
    }
}

} // namespace zinc::ui
