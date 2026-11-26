#pragma once

// Runs one extension command in a fresh QJSEngine hosting the embedded Scheme interpreter.
// Used by the helper process only: the app never evaluates extension code in its own process.

#include "extensions/ExtensionProtocol.hpp"

#include <QByteArray>

namespace zinc::extensions {

struct SchemeRunStats {
    qint64 bootstrapMs = 0;  // evaluating the interpreter and bootstrap JavaScript
    qint64 runMs = 0;        // loading the extension source and running the command
    bool timedOut = false;
};

// Returns the response JSON (the payload of the helper's response frame). Never throws;
// every failure becomes an error response.
QByteArray runSchemeRequest(const RunRequest& request, SchemeRunStats* stats = nullptr);

// Interpreter identification recorded in diagnostics and the feasibility notes.
QString schemeRuntimeDescription();

}  // namespace zinc::extensions
