#include "application/ApiError.hpp"

#include <array>

namespace zinc::application {

namespace {
struct Entry {
    ErrorCode code;
    const char* text;
    int exitStatus;
};
constexpr std::array<Entry, 16> kEntries{{
    {ErrorCode::InvalidRequest, "invalid-request", 2},
    {ErrorCode::InvalidArguments, "invalid-arguments", 2},
    {ErrorCode::UnsupportedVersion, "unsupported-version", 2},
    {ErrorCode::UnsupportedOperation, "unsupported-operation", 2},
    {ErrorCode::NotFound, "not-found", 1},
    {ErrorCode::PermissionDenied, "permission-denied", 1},
    {ErrorCode::ReadOnly, "read-only", 1},
    {ErrorCode::StaleTarget, "stale-target", 1},
    {ErrorCode::DocumentBusy, "document-busy", 1},
    {ErrorCode::UiRequired, "ui-required", 3},
    {ErrorCode::WorkspaceUnavailable, "workspace-unavailable", 3},
    {ErrorCode::LimitExceeded, "limit-exceeded", 2},
    {ErrorCode::DuplicateRequest, "duplicate-request", 1},
    {ErrorCode::Cancelled, "cancelled", 1},
    {ErrorCode::SaveFailed, "save-failed", 1},
    {ErrorCode::InternalError, "internal-error", 4},
}};
} // namespace

QString codeString(ErrorCode code) {
    for (const auto& e : kEntries) {
        if (e.code == code) return QString::fromLatin1(e.text);
    }
    return QStringLiteral("internal-error");
}

std::optional<ErrorCode> parseCode(const QString& text) {
    for (const auto& e : kEntries) {
        if (text == QLatin1String(e.text)) return e.code;
    }
    return std::nullopt;
}

int exitStatusFor(ErrorCode code) {
    for (const auto& e : kEntries) {
        if (e.code == code) return e.exitStatus;
    }
    return 4;
}

} // namespace zinc::application
