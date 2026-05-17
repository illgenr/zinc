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

    Q_INVOKABLE QString sendChat(const QString& apiUrl,
                                 const QString& model,
                                 const QString& pageContext,
                                 const QString& prompt);
    Q_INVOKABLE void cancel(const QString& requestId);

    static QJsonObject buildChatCompletionRequest(const QString& model,
                                                  const QString& pageContext,
                                                  const QString& prompt);
    static QStringList extractContentChunks(const QByteArray& payload);
    static QString normalizeChatCompletionsUrl(const QString& apiUrl);
    static QString formatHttpError(int statusCode,
                                   const QString& reason,
                                   const QByteArray& body,
                                   const QString& fallback);

signals:
    void chunkReceived(const QString& requestId, const QString& text);
    void requestFinished(const QString& requestId);
    void requestFailed(const QString& requestId, const QString& error);

private:
    struct StreamState {
        QString requestId;
        QByteArray lineBuffer;
        QByteArray raw;
        bool emittedChunk = false;
        bool finished = false;
    };

    void consumeReadyRead(QNetworkReply* reply);
    void finishReply(QNetworkReply* reply);
    void emitPayloadChunks(const QString& requestId, const QByteArray& payload, bool* emittedChunk);

    QNetworkAccessManager* manager_;
    QHash<QNetworkReply*, StreamState> streams_;
};

} // namespace zinc::ui
