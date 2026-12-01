#pragma once

#include <QJsonObject>
#include <QString>

#include <functional>
#include <optional>
#include <vector>

#include "application/ApiError.hpp"
#include "application/ExecutionContext.hpp"
#include "application/Schema.hpp"

namespace zinc::application {

// JSON-in/JSON-out entry of an operation; it runs after envelope, capability, workspace and schema
// checks and is a thin decoder over the typed function in Operations.hpp.
using OperationHandler = std::function<ApiResult<QJsonObject>(const ExecutionContext&, const QJsonObject& params)>;

struct OperationDescriptor {
    QString name;
    int since = 1;
    QString summary;
    QString capability;            // empty: none (api.describe only)
    bool mutates = false;
    bool requiresUi = false;
    bool requiresOrigin = false;
    bool requiresWorkspace = true;
    QJsonObject params;            // JSON Schema (subset); the same schema validates requests
    QJsonObject result;
    // Lets an operation keep its historical message for a schema violation (legacy CLI texts).
    std::function<std::optional<QString>(const SchemaViolation&)> rewriteViolation;
    OperationHandler handler;
};

class OperationRegistry {
public:
    void add(OperationDescriptor descriptor);
    [[nodiscard]] const OperationDescriptor* find(const QString& name) const;
    [[nodiscard]] const std::vector<OperationDescriptor>& all() const { return operations_; }

private:
    std::vector<OperationDescriptor> operations_;
};

} // namespace zinc::application
