#pragma once

#include <QString>

namespace zinc::application {

// Revision token of one page's content (docs/application-api-ownership.md section 4):
// "r1-" + hex(SHA-256("zinc-rev1\0" + pageId + "\0" + utf8(markdown))[0..16]).
// Pure; equal text of the same page gives an equal token, a different page never does.
[[nodiscard]] QString revisionFor(const QString& pageId, const QString& markdown);

// True for a plausible token (1 to 128 characters of [A-Za-z0-9._~-]).
[[nodiscard]] bool isWellFormedRevision(const QString& revision);

} // namespace zinc::application
