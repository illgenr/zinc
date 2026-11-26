#pragma once

// Runs one extension command in a fresh QJSEngine hosting the embedded Scheme interpreter.
// Used by the helper process only: the app never evaluates extension code in its own process.

#include "extensions/ExtensionProtocol.hpp"
#include "extensions/ReplProtocol.hpp"

#include <QByteArray>
#include <QJSValue>

#include <memory>

class QJSEngine;

namespace zinc::extensions {

struct SchemeRunStats {
    qint64 bootstrapMs = 0;  // evaluating the interpreter and bootstrap JavaScript
    qint64 runMs = 0;        // loading the extension source and running the command
    bool timedOut = false;
};

// Returns the response JSON (the payload of the helper's response frame). Never throws;
// every failure becomes an error response.
QByteArray runSchemeRequest(const RunRequest& request, SchemeRunStats* stats = nullptr);

// One REPL session: a QJSEngine hosting the interpreter, kept alive across evaluations so
// definitions persist (plan/scheme-repl.md). Same sandbox and allowlist as runSchemeRequest,
// without the extension command library. A timeout leaves the engine interrupted, so the
// session is over afterwards: every later evaluate() fails with kTimeout.
class SchemeRepl {
public:
    SchemeRepl();
    ~SchemeRepl();
    SchemeRepl(const SchemeRepl&) = delete;
    SchemeRepl& operator=(const SchemeRepl&) = delete;

    // False when the embedded runtime failed to start; startError() says why.
    bool isReady() const { return evaluate_.isCallable(); }
    QString startError() const { return startError_; }
    bool isEnded() const { return ended_; }

    // The reply carries request.id. Never throws; failures are error replies.
    ReplReply evaluate(const ReplRequest& request, SchemeRunStats* stats = nullptr);

private:
    std::unique_ptr<QJSEngine> engine_;
    QJSValue evaluate_;
    QString startError_;
    bool ended_ = false;
};

// Interpreter identification recorded in diagnostics and the feasibility notes.
QString schemeRuntimeDescription();

}  // namespace zinc::extensions
