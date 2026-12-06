#pragma once

#include <QString>
#include <QVariant>
#include <QVariantMap>

namespace zinc::ui {

// Largest script a REPL cell loads from a file.
constexpr qint64 kMaxReplScriptBytes = 1024 * 1024;

// A local path or a file:// URL (string or QUrl) as a local file path; empty when it is neither.
QString replScriptLocalPath(const QVariant& pathOrUrl);

// Writes `text` as UTF-8, atomically. {ok, path, error}.
QVariantMap saveReplScript(const QVariant& pathOrUrl, const QString& text);

// Reads a regular UTF-8 file of at most kMaxReplScriptBytes, CRLF and CR normalised to LF.
// {ok, path, text, error}.
QVariantMap loadReplScript(const QVariant& pathOrUrl);

// File suffix for a language: "scm", "py" or "txt".
QString replScriptSuffixForLanguage(const QString& fence, const QString& highlighter);

}  // namespace zinc::ui
