#include "application/Frame.hpp"

namespace zinc::application::frame {

std::optional<QByteArray> encode(const QByteArray& payload, qint64 maxPayload) {
    if (payload.size() > maxPayload) return std::nullopt;
    const auto size = static_cast<quint32>(payload.size());
    QByteArray out;
    out.reserve(kHeaderBytes + payload.size());
    out.append('Z');
    out.append('A');
    out.append(static_cast<char>(kWireVersion));
    out.append(char(0));
    out.append(static_cast<char>((size >> 24) & 0xff));
    out.append(static_cast<char>((size >> 16) & 0xff));
    out.append(static_cast<char>((size >> 8) & 0xff));
    out.append(static_cast<char>(size & 0xff));
    out.append(payload);
    return out;
}

QString describe(const DecodeError& error) {
    switch (error.kind) {
    case DecodeError::Kind::BadMagic: return QStringLiteral("Not an application API frame");
    case DecodeError::Kind::UnsupportedVersion: return QStringLiteral("Unsupported wire version %1").arg(error.version);
    case DecodeError::Kind::BadFlags: return QStringLiteral("Reserved frame flags are set");
    case DecodeError::Kind::TooLarge: return QStringLiteral("Frame of %1 bytes exceeds the frame limit").arg(error.declared);
    }
    return {};
}

Decoder::Next Decoder::next() {
    Next out;
    if (failed_) {
        out.state = Next::State::Error;
        return out;
    }
    if (buffer_.size() < kHeaderBytes) return out;
    const auto* h = reinterpret_cast<const quint8*>(buffer_.constData());
    const auto fail = [&](DecodeError e) {
        failed_ = true;
        buffer_.clear();
        out.state = Next::State::Error;
        out.error = e;
        return out;
    };
    if (h[0] != 'Z' || h[1] != 'A') return fail({DecodeError::Kind::BadMagic, 0, 0});
    if (h[2] != kWireVersion) return fail({DecodeError::Kind::UnsupportedVersion, h[2], 0});
    if (h[3] != 0) return fail({DecodeError::Kind::BadFlags, h[2], 0});
    const quint32 size = (quint32(h[4]) << 24) | (quint32(h[5]) << 16) | (quint32(h[6]) << 8) | quint32(h[7]);
    if (qint64(size) > maxPayload_) return fail({DecodeError::Kind::TooLarge, h[2], size});
    if (buffer_.size() < kHeaderBytes + qint64(size)) return out;
    out.state = Next::State::Frame;
    out.payload = buffer_.mid(kHeaderBytes, size);
    buffer_.remove(0, kHeaderBytes + size);
    return out;
}

} // namespace zinc::application::frame
