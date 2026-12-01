#pragma once

// Runs one extension command in an embedded Scheme interpreter. Used by the helper process
// only: the app never evaluates extension code in its own process. The header is
// runtime-neutral; exactly one implementation is linked into a helper:
//   SchemeRuntime.cpp        BiwaScheme on QJSEngine (default)
//   SchemeRuntimeGambit.cpp  Gambit (experimental, ZINC_GAMBIT_HELPER)

#include "extensions/ExtensionProtocol.hpp"
#include "extensions/ReplProtocol.hpp"

#include <QByteArray>
#include <QString>

#include <memory>

namespace zinc::extensions {

struct SchemeRunStats {
    qint64 bootstrapMs = 0;  // evaluating the interpreter and bootstrap JavaScript
    qint64 runMs = 0;        // loading the extension source and running the command
    bool timedOut = false;
};

// Returns the response JSON (the payload of the helper's response frame). Never throws;
// every failure becomes an error response.
QByteArray runSchemeRequest(const RunRequest& request, SchemeRunStats* stats = nullptr);

// Loads the init file at `path` (ReplProtocol.hpp, "Init") into the process's runtime, for a
// one-shot run's init step. Gambit helper only; the Biwa helper returns an "unsupported" error.
// The reply's id is 0. Never throws.
ReplInitReply runSchemeInit(const QString& path, SchemeRunStats* stats = nullptr);

// The helper's end of the application API bridge (ReplProtocol.hpp, "Application API calls"). The
// host (host_main.cpp) owns the private frame channels and installs these; a runtime that can make
// calls (Gambit) uses them from its evaluation thread, never from user code directly. `wait`
// returns 1 when a frame can be read, 0 when none arrived within `timeoutMs`, -1 when the channel
// is closed; `receive` then reads exactly one frame (it may block until the frame is complete).
struct HostApiHooks {
    bool (*send)(const QByteArray& payload) = nullptr;  // one frame, framing added by the hook
    int (*wait)(int timeoutMs) = nullptr;
    bool (*receive)(QByteArray* payload) = nullptr;

    bool complete() const { return send && wait && receive; }
};
void setHostApiHooks(const HostApiHooks& hooks);

// Empty when the process's runtime is available, else why not. Starts the runtime where it is
// process-wide (Gambit), so the helper can say "ready" or fail before reading a request.
QString schemeRuntimeStartError();

// One REPL session: an interpreter kept alive across evaluations so definitions persist
// (plan/scheme-repl.md). Same sandbox and allowlist as runSchemeRequest, without the
// extension command library. A timeout leaves the interpreter interrupted, so the session is
// over afterwards: every later evaluate() fails with kTimeout. The interpreter state lives
// behind a pimpl so this header names no engine type.
class SchemeRepl {
public:
    SchemeRepl();
    ~SchemeRepl();
    SchemeRepl(const SchemeRepl&) = delete;
    SchemeRepl& operator=(const SchemeRepl&) = delete;

    // False when the embedded runtime failed to start; startError() says why.
    bool isReady() const;
    QString startError() const;
    bool isEnded() const;

    // The reply carries request.id. Never throws; failures are error replies.
    ReplReply evaluate(const ReplRequest& request, SchemeRunStats* stats = nullptr);

    // Loads the init file into the session (Gambit; Biwa: "unsupported"). Never throws.
    ReplInitReply init(const ReplInitRequest& request, SchemeRunStats* stats = nullptr);

    // Editor assistance (ReplProtocol.hpp, "Assist"): the names the session itself has defined
    // that start with the identifier before the cursor (complete), or what one name is (hover).
    // It enumerates the interpreter's top-level environment and looks at kinds only: no procedure
    // is called, no value printed, nothing evaluated. Failures are error replies.
    ReplAssistReply assist(const ReplAssistRequest& request);
    // The ops this runtime serves, for the ready frame.
    static QStringList assistOps();
    // The application API bridge version this runtime offers (limits::kReplApiVersion), or 0:
    // Biwa has none, and the Gambit helper only once the host installed complete hooks.
    static int applicationApi();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Interpreter identification recorded in diagnostics and the feasibility notes.
QString schemeRuntimeDescription();

}  // namespace zinc::extensions
