#pragma once

// Wire framing of the local IPC transport (docs/application-api.md section 8a). Pure: Qt Core only.
//
// A frame is an 8 byte header followed by a UTF-8 JSON payload:
//   byte 0-1  magic "ZA"
//   byte 2    wire version (1)
//   byte 3    flags (reserved, must be 0)
//   byte 4-7  payload length, unsigned, big endian
// The length is checked against the limit as soon as the header is complete, so an oversized or
// hostile frame is rejected without buffering its body.

#include <QByteArray>
#include <QString>
#include <QtGlobal>

#include <optional>

#include "application/Limits.hpp"

namespace zinc::application::frame {

inline constexpr quint8 kWireVersion = 1;
inline constexpr int kHeaderBytes = 8;

// Header + payload; nullopt when the payload is larger than `maxPayload`.
[[nodiscard]] std::optional<QByteArray> encode(const QByteArray& payload, qint64 maxPayload = limits::kMaxFrameBytes);

struct DecodeError {
    enum class Kind { BadMagic, UnsupportedVersion, BadFlags, TooLarge };
    Kind kind = Kind::BadMagic;
    quint8 version = 0;       // UnsupportedVersion: the version the peer sent
    quint32 declared = 0;     // TooLarge: the declared payload size
};

[[nodiscard]] QString describe(const DecodeError& error);

// Incremental decoder: feed bytes as they arrive, take frames until it needs more. After an error the
// stream cannot be resynchronised; the owner must close the connection.
class Decoder {
public:
    explicit Decoder(qint64 maxPayload = limits::kMaxFrameBytes) : maxPayload_(maxPayload) {}

    void append(const QByteArray& bytes) { buffer_.append(bytes); }

    struct Next {
        enum class State { NeedMore, Frame, Error };
        State state = State::NeedMore;
        QByteArray payload;
        DecodeError error;
    };
    [[nodiscard]] Next next();

    // True when no partial frame is buffered. At end of input anything else is a truncated frame.
    [[nodiscard]] bool atBoundary() const { return buffer_.isEmpty(); }
    [[nodiscard]] qint64 buffered() const { return buffer_.size(); }

private:
    QByteArray buffer_;
    qint64 maxPayload_;
    bool failed_ = false;
};

} // namespace zinc::application::frame
