#pragma once

// Transport limits of the application API (docs/application-api.md section 8).

#include <QJsonObject>
#include <QtGlobal>

namespace zinc::application::limits {

inline constexpr qint64 kMaxFrameBytes = 8 * 1024 * 1024;
inline constexpr qint64 kMaxStringBytes = 4 * 1024 * 1024;
inline constexpr int kMaxIdBytes = 128;
inline constexpr int kMaxTitleBytes = 1024;
inline constexpr int kMaxIdentifierBytes = 128;
inline constexpr int kMaxBlocksPerInsert = 64;
inline constexpr int kMaxBatchSteps = 64;
inline constexpr int kMaxCodeLanguageBytes = 64;
inline constexpr int kMaxTreePages = 100000;
inline constexpr int kMaxInFlightPerConnection = 4;
inline constexpr int kMaxConnections = 16;
inline constexpr int kMaxQueuedMutationsPerDocument = 8;
inline constexpr int kRequestTimeoutMs = 30000;
inline constexpr int kRecentRequestIds = 256;

[[nodiscard]] inline QJsonObject toJson() {
    return QJsonObject{
        {QStringLiteral("maxFrameBytes"), kMaxFrameBytes},
        {QStringLiteral("maxStringBytes"), kMaxStringBytes},
        {QStringLiteral("maxIdBytes"), kMaxIdBytes},
        {QStringLiteral("maxTitleBytes"), kMaxTitleBytes},
        {QStringLiteral("maxIdentifierBytes"), kMaxIdentifierBytes},
        {QStringLiteral("maxBlocksPerInsert"), kMaxBlocksPerInsert},
        {QStringLiteral("maxBatchSteps"), kMaxBatchSteps},
        {QStringLiteral("maxCodeLanguageBytes"), kMaxCodeLanguageBytes},
        {QStringLiteral("maxTreePages"), kMaxTreePages},
        {QStringLiteral("maxInFlightPerConnection"), kMaxInFlightPerConnection},
        {QStringLiteral("maxConnections"), kMaxConnections},
        {QStringLiteral("maxQueuedMutationsPerDocument"), kMaxQueuedMutationsPerDocument},
        {QStringLiteral("requestTimeoutMs"), kRequestTimeoutMs},
    };
}

} // namespace zinc::application::limits
