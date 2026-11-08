#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>

class QNetworkAccessManager;
class QNetworkReply;

namespace zinc::ui {

class LlmController : public QObject {
    Q_OBJECT

public:
    explicit LlmController(QObject* parent = nullptr);
    ~LlmController() override;

    // One parsed stream line: answer text, reasoning text, and the finish reason of the
    // last chunk ("stop", "length", ...), each empty when the line carries none.
    struct StreamDelta {
        QString content;
        QString reasoning;
        QString finishReason;
    };

    // maxTokens <= 0 leaves the limit to the server.
    Q_INVOKABLE QString sendChat(const QString& apiUrl,
                                 const QString& model,
                                 const QString& pageContext,
                                 const QString& prompt,
                                 int maxTokens = 0);
    Q_INVOKABLE void cancel(const QString& requestId);

    static QJsonObject buildChatCompletionRequest(const QString& model,
                                                  const QString& pageContext,
                                                  const QString& prompt,
                                                  int maxTokens = 0);
    static StreamDelta parseStreamDelta(const QByteArray& payload);
    static QStringList extractContentChunks(const QByteArray& payload);
    static QString normalizeChatCompletionsUrl(const QString& apiUrl);
    static QString formatHttpError(int statusCode,
                                   const QString& reason,
                                   const QByteArray& body,
                                   const QString& fallback);

signals:
    void chunkReceived(const QString& requestId, const QString& text);
    void reasoningReceived(const QString& requestId, const QString& text);
    // finishReason is the server's last finish_reason, empty when it sent none.
    void requestFinished(const QString& requestId, const QString& finishReason);
    void requestFailed(const QString& requestId, const QString& error);

private:
    struct StreamState {
        QString requestId;
        QByteArray lineBuffer;
        QByteArray raw;
        QString finishReason;
        bool emittedChunk = false;
        bool finished = false;
    };

    void consumeReadyRead(QNetworkReply* reply);
    void finishReply(QNetworkReply* reply);
    void emitPayloadChunks(StreamState* state, const QByteArray& payload);

    QNetworkAccessManager* manager_;
    QHash<QNetworkReply*, StreamState> streams_;
};

} // namespace zinc::ui
