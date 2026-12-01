#pragma once

// The one dispatcher: parses/validates an envelope, checks version, capability, workspace and
// schema, runs the operation and shapes the response (docs/application-api.md sections 2 to 10).

#include <QByteArray>
#include <QSet>
#include <QString>

#include <deque>

#include "application/Envelope.hpp"
#include "application/ExecutionContext.hpp"
#include "application/Operation.hpp"
#include "application/Operations.hpp"

namespace zinc::application {

// Per-connection duplicate detection (section 9): an id in flight, or among the last 256 completed
// ids, is a duplicate. One ledger per connection, evaluation or process.
class RequestLedger {
public:
    // Registers `id` as in flight; returns "in-flight" or "completed" when it is a duplicate.
    [[nodiscard]] std::optional<QString> begin(const QString& id);
    void finish(const QString& id);

private:
    QSet<QString> inFlight_;
    std::deque<QString> completed_;
    QSet<QString> completedSet_;
};

class Dispatcher {
public:
    explicit Dispatcher(OperationRegistry registry = makeStandardRegistry());

    [[nodiscard]] ResponseEnvelope dispatch(const QByteArray& frame, const ExecutionContext& context,
                                            RequestLedger* ledger = nullptr) const;
    [[nodiscard]] ResponseEnvelope dispatch(const ParsedRequest& request, const ExecutionContext& context,
                                            RequestLedger* ledger = nullptr) const;

    [[nodiscard]] const OperationRegistry& registry() const { return registry_; }

private:
    OperationRegistry registry_;
};

// 0 for ok:true, else the `zinc api` exit status of the error code.
[[nodiscard]] int exitStatus(const ResponseEnvelope& response);

} // namespace zinc::application
