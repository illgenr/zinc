#pragma once

// Static Scheme names for completion and hover before any session exists (plan/language-providers.md,
// milestone 4). Pure; reads only embedded resources.
//
//   Biwa:   the names Biwa's REPL allows, parsed from the runtime's own bootstrap
//           (src/extensions/runtime/zinc_scheme_bootstrap.js, ZINC_CORE_GROUPS, the same table
//           (help) prints), so the list cannot drift from what the REPL accepts. Signatures and
//           descriptions come from assist/scheme_signatures.txt where it has the name.
//   Gambit: assist/gambit_catalogue.txt (generated from Gambit's manual by
//           scripts/gen_gambit_catalogue.py), assist/scheme_signatures.txt for the R7RS names
//           that manual does not document, and Zinc's additions.

#include "extensions/EditorAssist.hpp"

#include <QList>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>

namespace zinc::extensions {

struct CatalogueEntry {
    QString name;
    QString kind;       // "procedure", "syntax" or "variable"
    QString signature;  // "(car pair)"; may be empty
    QString doc;        // one sentence; may be empty
    QString group;      // topic ("Pairs and lists"); may be empty
    bool operator==(const CatalogueEntry&) const = default;
};

enum class SchemeDialect { Biwa, Gambit };

// "kind TAB name TAB signature TAB doc" lines; malformed lines are skipped.
QList<CatalogueEntry> parseCatalogueText(const QString& text);

struct BiwaGroup {
    QString title;
    QStringList names;
};
// The groups of ZINC_CORE_GROUPS in the bootstrap source (string literals joined with +,
// split at whitespace). Empty when the table is not found.
QList<BiwaGroup> parseBiwaCoreGroups(const QString& bootstrapSource);

// Merges the group list with the signature table; names starting with "_" (internal) are left out.
QList<CatalogueEntry> buildBiwaCatalogue(const QList<BiwaGroup>& groups,
                                         const QList<CatalogueEntry>& signatures);
QList<CatalogueEntry> buildGambitCatalogue(const QList<CatalogueEntry>& gambitManual,
                                           const QList<CatalogueEntry>& signatures);

// The embedded catalogue of a dialect, built on first use.
const QList<CatalogueEntry>& schemeCatalogue(SchemeDialect dialect);

// Entries whose name starts with the identifier part before `cursor` (case-sensitive; Scheme is),
// ranges covering the identifier around the cursor. Empty prefix: nothing (a popup on an empty
// position would list the whole language) unless `explicitRequest`.
QList<CompletionItem> catalogueCompletions(const QList<CatalogueEntry>& entries, const QString& text,
                                           int cursor, bool explicitRequest);
// The entry named by the identifier at `offset`, as hover text "(car pair)\nfirst element".
std::optional<HoverInfo> catalogueHover(const QList<CatalogueEntry>& entries, const QString& text,
                                        int offset);

// The catalogue as an AssistSource: priority kAssistPriorityStatic, answers at once, handles the
// provider whose ID it was made for ("biwa" or "gambit").
std::shared_ptr<AssistSource> makeStaticSchemeSource(SchemeDialect dialect);

}  // namespace zinc::extensions
