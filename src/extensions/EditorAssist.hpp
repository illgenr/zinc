#pragma once

// Editor-facing assist types (plan/language-providers.md, milestone 4): what a code cell's
// completion popup and hover tooltip show, whatever produced it (the static catalogue, a live
// session, an adapter, and later a language service). Pure: no I/O, no Qt GUI.
//
// Positions are UTF-16 offsets (QString indexes) into the exact text snapshot the query was made
// for. An offset never splits a surrogate pair. A reply names the ticket of its query; the editor
// applies it only when the ticket still describes the editor's state (ticketMatches), so a late
// reply for an edited cell, another cell, or a restarted session is dropped.
//
// Sources (AssistSource) are the seam for more producers: the controller asks each source that
// handles the cell's language, and merges whatever comes back (mergeCompletions: the same label
// from several sources keeps the highest priority's item).

#include <QJsonArray>
#include <QJsonValue>
#include <QList>
#include <QString>

#include <functional>
#include <optional>

namespace zinc::extensions {

namespace limits {
inline constexpr int kMaxCompletionItems = 200;     // items kept per reply, and after merging
inline constexpr int kMaxAssistLabelChars = 128;
inline constexpr int kMaxAssistInsertChars = 1024;
inline constexpr int kMaxAssistDetailChars = 200;
inline constexpr int kMaxAssistDocChars = 2000;     // documentation and hover contents
inline constexpr int kMaxLiveNames = 1000;          // names a live session enumerates per query
}  // namespace limits

struct CompletionItem {
    QString label;
    QString detail;         // signature or kind, one line; may be empty
    QString documentation;  // plain text; may be empty
    QString insertText;     // what replaces [replaceStart, replaceEnd)
    int replaceStart = 0;
    int replaceEnd = 0;

    bool operator==(const CompletionItem&) const = default;
};

struct HoverInfo {
    QString contents;  // plain text
    int rangeStart = 0;
    int rangeEnd = 0;

    bool operator==(const HoverInfo&) const = default;
};

// ---- Offsets and tokens -----------------------------------------------------------------------

// 0 <= offset <= text.size() and `offset` does not fall between a surrogate pair's halves.
bool isValidOffset(const QString& text, int offset);

// How identifiers are delimited in a language: Scheme names may hold punctuation (string->list,
// set-car!); everything else uses letters, digits and underscore.
enum class TokenSyntax { Scheme, Word };
TokenSyntax tokenSyntaxFor(const QString& language);  // "scheme" -> Scheme, anything else Word

struct TokenRange {
    int start = 0;
    int end = 0;
    bool operator==(const TokenRange&) const = default;
};

// The identifier that touches `offset` (the one ending at it, else the one starting at it).
// An empty range at `offset` when none does. `offset` is clamped to a valid one.
TokenRange identifierAt(const QString& text, int offset, TokenSyntax syntax);

// ---- Validation -------------------------------------------------------------------------------

// A bounded copy of `item` when its fields and range are valid for a completion at `cursor` in
// `text` (0 <= replaceStart <= cursor <= replaceEnd <= length, no split surrogate pairs, label
// non-empty, no control characters in label, insertText non-empty); else nullopt. Over-long
// strings are cut on a character boundary.
std::optional<CompletionItem> validateCompletion(const CompletionItem& item, const QString& text,
                                                 int cursor);
// A bounded copy when `info` has non-empty contents and a valid, non-empty range that contains
// `offset` (rangeStart <= offset <= rangeEnd); else nullopt.
std::optional<HoverInfo> validateHover(const HoverInfo& info, const QString& text, int offset);

// Validated, deduplicated by label (first wins) and capped at limits::kMaxCompletionItems.
QList<CompletionItem> validatedCompletions(const QList<CompletionItem>& items, const QString& text,
                                           int cursor);

// ---- Wire items (adapters and helpers) ----------------------------------------------------------

// {"label":..., "detail"?, "documentation"?, "insertText"?, "start"?, "end"?}. `start`/`end`
// default to the identifier around `cursor`, insertText to the label. A non-array, a non-object
// element or a field of the wrong type makes the whole array malformed (nullopt); an item whose
// values fail validateCompletion is dropped.
std::optional<QList<CompletionItem>> parseWireCompletions(const QJsonValue& array,
                                                          const QString& text, int cursor,
                                                          TokenSyntax syntax);
QJsonArray completionsToJson(const QList<CompletionItem>& items);
// {"contents":..., "start"?, "end"?}; the range defaults to the identifier at `offset`.
std::optional<HoverInfo> parseWireHover(const QJsonValue& contents, const QJsonValue& start,
                                        const QJsonValue& end, const QString& text, int offset,
                                        TokenSyntax syntax);

// What a helper or adapter said about one query, before it is checked against the editor's
// snapshot. Fields absent on the wire are undefined JSON values.
struct AssistWireReply {
    quint64 id = 0;
    QJsonValue items{QJsonValue::Undefined};     // completion: array of wire items
    QJsonValue contents{QJsonValue::Undefined};  // hover: string; absent means nothing to say
    QJsonValue start{QJsonValue::Undefined};     // hover range (UTF-16 offsets); optional
    QJsonValue end{QJsonValue::Undefined};
};

// ---- Tickets ------------------------------------------------------------------------------------

enum class AssistKind { Complete, Hover };

// What a query was asked against.
struct AssistTicket {
    quint64 id = 0;           // unique per query within the controller
    QString ownerKey;
    QString blockId;
    quint64 documentRevision = 0;
    int cursor = 0;           // the caret (completion) or the hovered offset (hover)
    quint64 sessionGeneration = 0;  // the live session's start count (0: no session)
    AssistKind kind = AssistKind::Complete;

    bool operator==(const AssistTicket&) const = default;
};

// The editor's state now. A reply applies only when everything the ticket names still holds:
// same owner and block, document revision, session generation and, for a completion, caret. The
// hovered offset of a hover is not compared (the pointer may move without invalidating it).
bool ticketMatches(const AssistTicket& ticket, const AssistTicket& current);

// ---- Sources and merging ------------------------------------------------------------------------

inline constexpr int kAssistPriorityStatic = 100;
inline constexpr int kAssistPriorityService = 200;
inline constexpr int kAssistPriorityLive = 300;

struct AssistRequest {
    AssistTicket ticket;
    QString providerId;  // the cell's provider: "biwa", "gambit", "org.example.python/python"
    QString language;    // highlighter / token language: "scheme", "python", ...; may be empty
    QString text;      // the exact snapshot offsets refer to
    int cursor = 0;
    bool explicitRequest = false;  // Ctrl+Space; as-you-type requests leave it false
};

struct AssistResult {
    QString source;  // the producing source's ID
    int priority = 0;
    QList<CompletionItem> items;
    std::optional<HoverInfo> hover;
    bool available = true;  // false: the source could not answer (busy, not running, error)
};

// A producer of completions and hover. Results must already be validated for the request
// (validatedCompletions / validateHover). `done` is called at most once, on the caller's thread,
// possibly before the call returns; a source that never answers (cancelled, destroyed) simply does
// not call it. The controller drops results whose ticket no longer matches.
class AssistSource {
public:
    virtual ~AssistSource() = default;
    virtual QString id() const = 0;
    virtual int priority() const = 0;
    virtual bool handles(const AssistRequest& request) const = 0;
    virtual void complete(const AssistRequest& request, std::function<void(AssistResult)> done) = 0;
    virtual void hover(const AssistRequest& request, std::function<void(AssistResult)> done) = 0;
    // Drops every query in flight (a Run was pressed, the cell changed): their `done` never runs.
    virtual void cancel() {}
};

// The validated result a wire reply stands for, against the request's snapshot. nullopt when the
// reply is malformed (wrong types, unknown fields, a hover without a valid range). A well-formed
// reply with nothing in it is an available, empty result.
std::optional<AssistResult> assistResultFromWire(const AssistWireReply& reply, AssistKind kind,
                                                 const AssistRequest& request, const QString& sourceId,
                                                 int priority);

// Highest priority first, then label (case-insensitive, then exact). The same label from several
// results keeps the highest priority's item; fields it lacks (detail, documentation) are filled
// from lower ones. Capped at limits::kMaxCompletionItems.
QList<CompletionItem> mergeCompletions(const QList<AssistResult>& results);
// The hover of the highest priority result that has one.
std::optional<HoverInfo> pickHover(const QList<AssistResult>& results);

}  // namespace zinc::extensions
