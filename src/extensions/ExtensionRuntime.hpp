#pragma once

// Which Scheme runtime an extension package or REPL cell targets. Pure helpers; the ids are
// stable (stored in manifests).

#include <QString>

#include <optional>

namespace zinc::extensions {

enum class SchemeRuntimeKind { Biwa, Gambit };

// Exact, lowercase ids only: "biwa", "gambit".
std::optional<SchemeRuntimeKind> parseSchemeRuntimeId(const QString& id);
QString schemeRuntimeId(SchemeRuntimeKind kind);

// "zinc-extension-host" / "zinc-extension-host-gambit" (".exe" on Windows).
QString helperFileName(SchemeRuntimeKind kind);

// "ZINC_EXTENSION_HOST" / "ZINC_EXTENSION_HOST_GAMBIT": overrides the helper path.
QString helperOverrideEnvVar(SchemeRuntimeKind kind);

// Reserved code-block languages of Scheme REPL cells. "zinc-repl" always means Biwa (legacy
// fences); "zinc-repl-gambit" is a Gambit cell. Other languages are not REPL cells.
std::optional<SchemeRuntimeKind> replRuntimeForLanguage(const QString& language);
QString replLanguageFor(SchemeRuntimeKind kind);

}  // namespace zinc::extensions
