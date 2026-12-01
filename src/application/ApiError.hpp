#pragma once

// Structured errors of the application API (docs/application-api.md section 3).
// Pure: depends on Qt Core only.

#include <QJsonObject>
#include <QString>

#include <optional>

#include "core/result.hpp"

namespace zinc::application {

enum class ErrorCode {
    InvalidRequest,
    InvalidArguments,
    UnsupportedVersion,
    UnsupportedOperation,
    NotFound,
    PermissionDenied,
    ReadOnly,
    StaleTarget,
    DocumentBusy,
    UiRequired,
    WorkspaceUnavailable,
    LimitExceeded,
    DuplicateRequest,
    Cancelled,
    SaveFailed,
    InternalError,
};

// Stable machine string, e.g. "invalid-arguments".
[[nodiscard]] QString codeString(ErrorCode code);
[[nodiscard]] std::optional<ErrorCode> parseCode(const QString& text);

// `zinc api` process exit status for an error response (section 11): 1 operation failed, 2 request
// rejected, 3 environment, 4 internal.
[[nodiscard]] int exitStatusFor(ErrorCode code);

struct ApiError {
    ErrorCode code = ErrorCode::InternalError;
    QString message;
    QJsonObject details;
};

template <typename T>
using ApiResult = zinc::Result<T, ApiError>;

[[nodiscard]] inline ApiError makeError(ErrorCode code, QString message, QJsonObject details = {}) {
    return ApiError{code, std::move(message), std::move(details)};
}

template <typename T>
[[nodiscard]] ApiResult<T> fail(ErrorCode code, QString message, QJsonObject details = {}) {
    return ApiResult<T>::err(makeError(code, std::move(message), std::move(details)));
}

} // namespace zinc::application
