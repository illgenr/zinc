#pragma once

#include <QJsonObject>
#include <QString>

#include <optional>

namespace zinc::mcp {

struct MappedToolCall {
    QString toolName;
    QString zincMethod;
    QJsonObject zincParams;
};

struct ToolCallMapping {
    std::optional<MappedToolCall> call;
    QString errorMessage;
};

[[nodiscard]] QJsonObject listToolsResult(bool readOnly = false);

[[nodiscard]] ToolCallMapping validateAndMapToolCall(
    const QString& toolName,
    const QJsonObject& arguments,
    bool readOnly = false);

[[nodiscard]] QJsonObject formatToolSuccess(const QString& toolName, const QJsonObject& zincResult);

[[nodiscard]] QJsonObject formatToolError(
    const QString& code,
    const QString& message,
    const QJsonObject& details = {});

} // namespace zinc::mcp
