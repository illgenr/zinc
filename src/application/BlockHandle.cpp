#include "application/BlockHandle.hpp"

namespace zinc::application {

namespace {

bool parseUInt(const QString& s, quint64& out) {
    if (s.isEmpty() || s.size() > 20) return false;
    bool ok = false;
    out = s.toULongLong(&ok);
    for (const auto c : s) {
        if (c < QLatin1Char('0') || c > QLatin1Char('9')) return false;
    }
    return ok;
}

bool isIdentifier(const QString& s) {
    if (s.isEmpty()) return false;
    for (const auto ch : s) {
        const auto u = ch.unicode();
        const bool ok = (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') || u == '_' || u == '~' || u == '-';
        if (!ok) return false;
    }
    return true;
}

} // namespace

QString encodeBlockHandle(const BlockHandle& h) {
    switch (h.kind) {
    case BlockHandle::Kind::Block:
        return QStringLiteral("bh1.%1.%2.%3").arg(h.registrationId).arg(h.epoch).arg(h.blockId);
    case BlockHandle::Kind::Text:
        return QStringLiteral("bh1.%1.%2.t%3.%4").arg(h.registrationId).arg(h.epoch).arg(h.textSeq).arg(h.ordinal);
    case BlockHandle::Kind::Headless:
        return QStringLiteral("bh1.h.%1.%2").arg(h.revision).arg(h.ordinal);
    }
    return {};
}

std::optional<BlockHandle> decodeBlockHandle(const QString& text) {
    if (!text.startsWith(QStringLiteral("bh1.")) || text.size() > 128) return std::nullopt;
    const auto rest = text.mid(4);
    const auto firstDot = rest.indexOf(QLatin1Char('.'));
    if (firstDot <= 0) return std::nullopt;
    const auto registration = rest.left(firstDot);
    const auto afterRegistration = rest.mid(firstDot + 1);

    BlockHandle h;
    if (registration == QLatin1String("h")) {
        const auto dot = afterRegistration.lastIndexOf(QLatin1Char('.'));
        if (dot <= 0) return std::nullopt;
        quint64 ordinal = 0;
        if (!parseUInt(afterRegistration.mid(dot + 1), ordinal) || ordinal > 1000000) return std::nullopt;
        h.kind = BlockHandle::Kind::Headless;
        h.revision = afterRegistration.left(dot);
        h.ordinal = static_cast<int>(ordinal);
        if (!h.revision.startsWith(QStringLiteral("r1-")) || h.revision.contains(QLatin1Char('/'))) return std::nullopt;
        return h;
    }
    if (!isIdentifier(registration)) return std::nullopt;

    const auto epochDot = afterRegistration.indexOf(QLatin1Char('.'));
    if (epochDot <= 0) return std::nullopt;
    if (!parseUInt(afterRegistration.left(epochDot), h.epoch)) return std::nullopt;
    const auto tail = afterRegistration.mid(epochDot + 1);
    if (tail.isEmpty()) return std::nullopt;
    h.registrationId = registration;

    if (tail.startsWith(QLatin1Char('t'))) {
        const auto parts = tail.mid(1).split(QLatin1Char('.'));
        quint64 seq = 0;
        quint64 ordinal = 0;
        if (parts.size() == 2 && parseUInt(parts.at(0), seq) && parseUInt(parts.at(1), ordinal) && ordinal <= 1000000) {
            h.kind = BlockHandle::Kind::Text;
            h.textSeq = seq;
            h.ordinal = static_cast<int>(ordinal);
            return h;
        }
    }
    h.kind = BlockHandle::Kind::Block;
    h.blockId = tail;
    return h;
}

std::optional<QString> staleReason(const BlockHandle& handle, const HandleTarget& target) {
    if (handle.kind == BlockHandle::Kind::Headless || handle.registrationId != target.registrationId) {
        return QStringLiteral("page-closed");
    }
    const bool kindMatches = (handle.kind == BlockHandle::Kind::Block) == (target.kind == EndpointKind::Block);
    if (!kindMatches || handle.epoch != target.epoch) return QStringLiteral("handle-expired");
    if (handle.kind == BlockHandle::Kind::Block) {
        if (!target.hasBlock || !target.hasBlock(handle.blockId)) return QStringLiteral("block-deleted");
    } else if (handle.textSeq != target.textSeq) {
        return QStringLiteral("revision-changed");
    }
    return std::nullopt;
}

} // namespace zinc::application
