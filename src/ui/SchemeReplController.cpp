#include "ui/SchemeReplController.hpp"
#include "ui/ReplScriptFile.hpp"
#include "ui/DataStore.hpp"
#include "ui/ReplScriptStore.hpp"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QHash>
#include <QPointer>
#include <QSettings>
#include <QTextCursor>
#include <QTextDocument>
#include <QSet>
#include <QVariantMap>

#include <algorithm>
#include <memory>

#include "ui/ExtensionRegistry.hpp"
#include "ui/application/ScriptApi.hpp"

#if defined(ZINC_HAS_EXTENSIONS)
#include "application/BlockHandle.hpp"
#include "application/Dispatcher.hpp"
#include "application/Envelope.hpp"
#include "extensions/EditorAssist.hpp"
#include "extensions/SchemeCatalogue.hpp"
#include "extensions/ExtensionHostClient.hpp"
#include "extensions/ExtensionRuntime.hpp"
#include "extensions/GambitInit.hpp"
#include "extensions/ReplProviders.hpp"
#include "extensions/SchemeReplSession.hpp"
#endif

namespace zinc::ui {

namespace {

constexpr int kDefaultTimeoutMs = 10000;
constexpr int kMaxTimeoutMs = 60000;
constexpr qsizetype kMaxTranscriptEntries = 500;
constexpr qsizetype kMaxTranscriptChars = 256 * 1024;

int g_maxSessions = 4;

QVariantMap entry(const QString& kind, const QString& text) {
    return QVariantMap{{QStringLiteral("kind"), kind}, {QStringLiteral("text"), text}};
}

qsizetype entryChars(const QVariant& e) {
    return e.toMap().value(QStringLiteral("text")).toString().size();
}

// Appends `added` and drops the oldest entries past the count and size caps.
QVariantList capped(QVariantList transcript, const QVariantList& added) {
    transcript.append(added);
    qsizetype chars = 0;
    for (const QVariant& e : std::as_const(transcript)) {
        chars += entryChars(e);
    }
    qsizetype drop = 0;
    while (drop < transcript.size() - 1
           && (transcript.size() - drop > kMaxTranscriptEntries || chars > kMaxTranscriptChars)) {
        chars -= entryChars(transcript.at(drop));
        ++drop;
    }
    return drop > 0 ? transcript.mid(drop) : transcript;
}


#if defined(ZINC_HAS_EXTENSIONS)
// What the host keeps for one evaluation of a built-in Scheme cell (Gambit or Biwa): the origin
// captured when Run started (never from helper frames), the evaluation and helper start it belongs
// to, its capability grant and caller identity, and its own request ledger. Dropped when the
// evaluation ends, which revokes the origin.
struct ScriptEval {
    ScriptOrigin origin;
    application::RequestLedger ledger;
    quint64 evalId = 0;
    QSet<QString> capabilities;
    QString caller;
};
#endif

struct Cell {
    QString owner;
    QString id;  // current ID; renameCell() changes it, so callbacks read it from here
    QVariantList transcript;
    bool running = false;
#if defined(ZINC_HAS_EXTENSIONS)
    QString providerId;  // the provider the session is bound to
    QString launchKey;   // external providers: trust key (files + launch) the session started with
    std::unique_ptr<extensions::SchemeReplSession> session;
    // The names a built-in helper listed when last asked (all of them, so any prefix can be
    // served from it while an evaluation runs), valid for one session generation.
    struct LiveName {
        QString name;
        QString detail;
    };
    QList<LiveName> liveNames;
    quint64 liveNamesGeneration = 0;
    std::shared_ptr<ScriptEval> script;  // the running evaluation's application API grant, if any
#endif
};

using CellPtr = std::shared_ptr<Cell>;

#if defined(ZINC_HAS_EXTENSIONS)
// One cell's editor-assist state: the query in flight (or last answered) and the editor's
// current document state it must still match.
struct AssistState {
    extensions::AssistTicket ticket;
    extensions::AssistRequest request;
    QList<extensions::AssistResult> results;
    std::vector<std::shared_ptr<extensions::AssistSource>> sources;
    int pending = 0;
    bool active = false;
    bool synchronous = false;  // inside the request call: answers are returned, not signalled
    qint64 contextRevision = 0;
    int contextCursor = 0;
};
using AssistPtr = std::shared_ptr<AssistState>;
#endif

struct Store {
    QHash<QString, CellPtr> cells;        // by storeKey(owner, cellId)
    QHash<QString, QStringList> orders;   // owner -> cell IDs in page order
#if defined(ZINC_HAS_EXTENSIONS)
    QHash<QString, AssistPtr> assists;    // by storeKey(owner, cellId); no cell needed to exist
    quint64 nextTicket = 0;
    int liveQueries = 0;
    std::vector<std::shared_ptr<extensions::AssistSource>> extraSources;
#endif
};

QString storeKey(const QString& owner, const QString& cellId) {
    return owner + QLatin1Char('\x1f') + cellId;
}

// Owner keys of one tab are "<tabId>|<pageId>".
bool ownerBelongsToTab(const QString& owner, const QString& tabId) {
    return !tabId.isEmpty() && owner.startsWith(tabId + QLatin1Char('|'));
}

Store& store() {
    static Store* s = [] {
        // Helpers die with the application, before static destruction.
        qAddPostRoutine([] { store().cells.clear(); });
        if (QCoreApplication::instance()) {
            QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit,
                             &SchemeReplEvents::instance(), [] { store().cells.clear(); });
        }
        return new Store;
    }();
    return *s;
}

CellPtr findCell(const QString& owner, const QString& cellId) {
    return store().cells.value(storeKey(owner, cellId));
}

CellPtr ensureCell(const QString& owner, const QString& cellId) {
    CellPtr& slot = store().cells[storeKey(owner, cellId)];
    if (!slot) {
        slot = std::make_shared<Cell>();
        slot->owner = owner;
        slot->id = cellId;
    }
    return slot;
}

void appendTo(const CellPtr& c, const QVariantList& entries) {
    if (entries.isEmpty()) {
        return;
    }
    c->transcript = capped(std::move(c->transcript), entries);
    emit SchemeReplEvents::instance().transcriptChanged(c->owner, c->id);
}

void setRunningOn(const CellPtr& c, bool running) {
    if (c->running == running) {
        return;
    }
    c->running = running;
    emit SchemeReplEvents::instance().runningChanged(c->owner, c->id, running);
}

// Drops the cell; destroying its session kills the helper without calling back.
void releaseCell(const QString& owner, const QString& cellId) {
#if defined(ZINC_HAS_EXTENSIONS)
    store().assists.remove(storeKey(owner, cellId));
#endif
    emit SchemeReplEvents::instance().assistDocReleased(owner, cellId);  // language services close the doc
    const CellPtr c = store().cells.take(storeKey(owner, cellId));
    if (!c) {
        return;
    }
    auto& events = SchemeReplEvents::instance();
    if (c->running) {
        emit events.runningChanged(owner, cellId, false);
    }
    if (!c->transcript.isEmpty()) {
        emit events.transcriptChanged(owner, cellId);
    }
}

QStringList cellIdsOf(const QString& owner) {
    QStringList ids;
    for (const CellPtr& c : std::as_const(store().cells)) {
        if (c->owner == owner) {
            ids.append(c->id);
        }
    }
    return ids;
}

void releaseOwner(const QString& owner) {
    for (const QString& id : cellIdsOf(owner)) {
        releaseCell(owner, id);
    }
#if defined(ZINC_HAS_EXTENSIONS)
    // Assist state exists without a cell (a query before the first Run).
    const QString prefix = owner + QLatin1Char('\x1f');
    for (auto it = store().assists.begin(); it != store().assists.end();) {
        if (it.key().startsWith(prefix)) {
            emit SchemeReplEvents::instance().assistDocReleased(owner, it.key().mid(prefix.size()));
            it = store().assists.erase(it);
        } else {
            ++it;
        }
    }
#endif
    store().orders.remove(owner);
}

int g_anonymousOwners = 0;

// lupdate scans zinc_ui, not zinc_extensions, so the registry's display strings
// (extensions/ReplProviders.cpp) are marked here too. QML translates them with qsTranslate.
[[maybe_unused]] const char* const kProviderStrings[] = {
    QT_TRANSLATE_NOOP("SlashMenu", "Scheme REPL"),
    QT_TRANSLATE_NOOP("SlashMenu", "Run Scheme code and see the results"),
    QT_TRANSLATE_NOOP("SlashMenu", "Scheme REPL (Gambit)"),
    QT_TRANSLATE_NOOP("SlashMenu", "Run Scheme code on the experimental Gambit runtime"),
    QT_TRANSLATE_NOOP("SlashMenuKeywords", "scheme lisp eval interpreter"),
    QT_TRANSLATE_NOOP("SlashMenuKeywords", "scheme lisp gambit experimental"),
    QT_TRANSLATE_NOOP("ReplBlock", "Gambit"),
};

#if defined(ZINC_HAS_EXTENSIONS)
QString lostNotice(extensions::ReplPhase phase) {
    switch (phase) {
    case extensions::ReplPhase::Startup:
        return QCoreApplication::translate(
            "zinc::ui::SchemeReplController",
            "Session lost during startup. The next run starts a fresh one.");
    case extensions::ReplPhase::Init:
        return QCoreApplication::translate(
            "zinc::ui::SchemeReplController",
            "Session lost while loading the init file. Definitions are gone; the next run "
            "starts fresh.");
    case extensions::ReplPhase::Evaluation:
    case extensions::ReplPhase::None:
        break;
    }
    return QCoreApplication::translate(
        "zinc::ui::SchemeReplController",
        "Session ended. Definitions from earlier runs are gone; the next run starts fresh.");
}

// The session factory: a session configured for `spec`. It belongs to the store, not to a
// controller, which may go away; its loss lands in the cell's transcript.
std::unique_ptr<extensions::SchemeReplSession> makeSession(const CellPtr& cell,
                                                           const extensions::ReplSessionSpec& spec) {
    auto session = std::make_unique<extensions::SchemeReplSession>();
    session->setHelperProgram(spec.helperProgram);
    if (spec.external) {
        session->setAdapterLaunch(extensions::AdapterLaunch{
            spec.helperProgram, spec.arguments, spec.workingDirectory, spec.expectedProviderId});
    }
    const std::weak_ptr<Cell> weak = cell;
    QObject::connect(session.get(), &extensions::SchemeReplSession::ended,
                     &SchemeReplEvents::instance(),
                     [weak](const QString&, extensions::ReplPhase phase) {
                         if (const auto live = weak.lock()) {
                             appendTo(live, {entry(QStringLiteral("notice"), lostNotice(phase))});
                         }
                     });
    return session;
}

// The answer to one application API call of a cell's evaluation (SchemeReplSession::ApiHandler).
// Everything that decides authority is read from the cell's own record, never from the call.
extensions::ApiAnswer answerScriptCall(const CellPtr& cell, const extensions::ApiCall& call) {
    const auto refuse = [](const QString& code, const QString& message, const QString& reason = {}) {
        extensions::ApiAnswer answer;
        answer.error = QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}};
        if (!reason.isEmpty()) {
            answer.error.insert(QStringLiteral("details"), QJsonObject{{QStringLiteral("reason"), reason}});
        }
        return answer;
    };
    if (call.cancelled()) {
        return refuse(QStringLiteral("cancelled"), QStringLiteral("The evaluation was stopped"));  // i18n-ignore: API protocol text
    }
    const std::shared_ptr<ScriptEval> script = cell ? cell->script : nullptr;
    if (!script) {
        return refuse(QStringLiteral("permission-denied"), QStringLiteral("The application API is not enabled for this cell"));  // i18n-ignore: API protocol text
    }
    if (call.evalId != script->evalId || call.generation != script->origin.generation) {
        // A call of an earlier evaluation or helper: its authority was revoked when that ended.
        return refuse(QStringLiteral("stale-target"), QStringLiteral("This evaluation no longer owns its origin"),  // i18n-ignore: API protocol text
                      QStringLiteral("evaluation-replaced"));
    }
    const application::ResponseEnvelope response = ScriptApi::call(
        script->origin, script->ledger, call.evalId, call.apiId, call.method, call.params, false,
        script->capabilities, script->caller);
    extensions::ApiAnswer answer;
    answer.ok = response.ok;
    if (response.ok) {
        answer.result = response.result;
    } else {
        answer.error = application::errorToJson(response.error);
    }
    return answer;
}

// Ends the cell's session like Stop (the transcript says definitions are lost) and drops it.
void endSessionOf(const CellPtr& cell) {
    if (!cell->session) {
        return;
    }
    if (cell->session->isStarted()) {
        cell->session->stop();
    }
    cell->session.reset();
}

// What the factory needs from a controller: its helper overrides and limits.
// `fresh` makes the trust check hash the package files now (before launching); otherwise the
// registry's last scan serves (menus, bindings).
extensions::ReplHostSettings hostSettingsOf(const SchemeReplController& c, bool fresh = false) {
    extensions::ReplHostSettings host;
    host.biwaHelper = c.helperProgram();
    host.gambitHelper = c.gambitHelperProgram();
    host.gambitInitPath = extensions::gambitInitPath();
    host.biwaTimeoutMs = c.timeoutMs();
    host.gambitTimeoutMs = c.gambitTimeoutMs();
    // Development and test override: every external provider counts as trusted.
    host.trustExternal = qEnvironmentVariableIntValue("ZINC_REPL_TRUST_EXTERNAL") != 0;
    if (const auto* registry = qobject_cast<const ExtensionRegistry*>(c.registry())) {
        registry->applyExternalHostSettings(host, fresh);
    }
    return host;
}

// The providers cells may use: the built-ins, then those of enabled, valid packages.
QVector<extensions::ReplProvider> registeredProviders(const SchemeReplController& c) {
    QVector<extensions::ReplProvider> all = extensions::builtinReplProviders();
    if (const auto* registry = qobject_cast<const ExtensionRegistry*>(c.registry())) {
        all += registry->replProviders();
    }
    return all;
}

// Why an external provider cannot run, as text for its menu entry and for a cell's Run.
QString unavailableText(const extensions::ProviderAvailability& a) {
    const QString code = a.code;
    if (code == QLatin1String("untrusted")) {
        return QCoreApplication::translate("zinc::ui::SchemeReplController", "Not trusted yet");
    }
    if (code == QLatin1String("changed")) {
        return QCoreApplication::translate("zinc::ui::SchemeReplController",
                                           "Package changed since you trusted it");
    }
    if (code == QLatin1String("unverifiable")) {
        return QCoreApplication::translate("zinc::ui::SchemeReplController",
                                           "Package is too large to verify");
    }
    if (code == QLatin1String("interpreter-invalid")) {
        return QCoreApplication::translate("zinc::ui::SchemeReplController",
                                           "The chosen interpreter cannot be used: %1").arg(a.detail);
    }
    if (code == QLatin1String("no-adapter")) {
        return QCoreApplication::translate("zinc::ui::SchemeReplController",
                                           "No adapter for this platform");
    }
    if (code == QLatin1String("not-found")) {
        return QCoreApplication::translate("zinc::ui::SchemeReplController",
                                           "%1 was not found. Choose an interpreter in Settings > Extensions.").arg(a.detail);
    }
    if (code == QLatin1String("missing-file")) {
        return QCoreApplication::translate("zinc::ui::SchemeReplController",
                                           "Adapter file missing: %1").arg(a.detail);
    }
    if (code == QLatin1String("not-executable")) {
        return QCoreApplication::translate("zinc::ui::SchemeReplController",
                                           "Adapter is not executable: %1").arg(a.detail);
    }
    return {};
}

// ---- Editor assistance ------------------------------------------------------------------------

// The names of a built-in helper's assist reply.
QList<Cell::LiveName> liveNamesOf(const extensions::ReplAssistReply& reply) {
    QList<Cell::LiveName> names;
    for (const QJsonValue& v : reply.wire.items.toArray()) {
        const QJsonObject o = v.toObject();
        names.append({o.value(QStringLiteral("label")).toString(), o.value(QStringLiteral("detail")).toString()});
    }
    return names;
}

constexpr qsizetype kMaxCachedLiveNames = 2000;

// Remembers `names` for session generation `generation`. A listing for the empty prefix is the
// whole set (it replaces the cache); one for a longer prefix is added to it. Bounded.
void cacheLiveNames(Cell& cell, quint64 generation, const QList<Cell::LiveName>& names, bool complete) {
    if (complete || cell.liveNamesGeneration != generation) {
        cell.liveNames.clear();
    }
    cell.liveNamesGeneration = generation;
    QSet<QString> known;
    for (const auto& n : std::as_const(cell.liveNames)) {
        known.insert(n.name);
    }
    for (const auto& n : names) {
        if (cell.liveNames.size() >= kMaxCachedLiveNames) {
            break;
        }
        if (!known.contains(n.name)) {
            cell.liveNames.append(n);
            known.insert(n.name);
        }
    }
}

// The cell's own session as an assist source: priority above the static catalogue and any service.
// It never starts anything: with no started, idle session it answers from what it cached (built-in
// helpers) or says it cannot (adapters).
class LiveSessionSource final : public extensions::AssistSource {
public:
    explicit LiveSessionSource(std::weak_ptr<Cell> cell) : cell_(std::move(cell)) {}

    static QString sourceId() { return QStringLiteral("live"); }
    QString id() const override { return sourceId(); }
    int priority() const override { return extensions::kAssistPriorityLive; }
    bool handles(const extensions::AssistRequest&) const override { return true; }

    void complete(const extensions::AssistRequest& request, std::function<void(extensions::AssistResult)> done) override {
        query(extensions::AssistKind::Complete, request, std::move(done));
    }
    void hover(const extensions::AssistRequest& request, std::function<void(extensions::AssistResult)> done) override {
        query(extensions::AssistKind::Hover, request, std::move(done));
    }

private:
    // Static, not members: the source may be gone when a session answers.
    static extensions::AssistResult unavailable() {
        return {sourceId(), extensions::kAssistPriorityLive, {}, std::nullopt, false};
    }

    // The cached names as a result for `request` (prefix filter for completion, exact name for hover).
    static extensions::AssistResult fromNames(const QList<Cell::LiveName>& names, extensions::AssistKind kind,
                                              const extensions::AssistRequest& request) {
        extensions::AssistResult result{sourceId(), extensions::kAssistPriorityLive, {}, std::nullopt, true};
        const auto token = extensions::identifierAt(request.text, request.cursor, extensions::TokenSyntax::Scheme);
        if (kind == extensions::AssistKind::Complete) {
            const QString prefix = request.text.mid(token.start, request.cursor - token.start);
            QList<extensions::CompletionItem> items;
            for (const auto& n : names) {
                if (n.name.startsWith(prefix)) {
                    items.append({n.name, n.detail, {}, n.name, token.start, token.end});
                }
            }
            result.items = extensions::validatedCompletions(items, request.text, request.cursor);
        } else if (token.start < token.end) {
            const QString name = request.text.mid(token.start, token.end - token.start);
            for (const auto& n : names) {
                if (n.name == name) {
                    result.hover = extensions::validateHover(
                        {QStringLiteral("%1: defined in this session (%2)").arg(name, n.detail),
                         token.start, token.end},
                        request.text, request.cursor);
                }
            }
        }
        return result;
    }

    void query(extensions::AssistKind kind, const extensions::AssistRequest& request,
               std::function<void(extensions::AssistResult)> done) {
        const auto cell = cell_.lock();
        if (!cell || !cell->session || !cell->session->isStarted()) {
            done(unavailable());
            return;
        }
        extensions::SchemeReplSession& session = *cell->session;
        const std::weak_ptr<Cell> weak = cell_;
        if (session.isExternal()) {
            const quint64 generation = session.generation();
            const bool sent = session.assist(kind, request.text, request.cursor,
                [weak, kind, request, generation, done](const extensions::ReplAssistReply& reply) {
                    const auto live = weak.lock();
                    if (!live || !live->session || live->session->generation() != generation || !reply.ok()) {
                        done(unavailable());
                        return;
                    }
                    ++store().liveQueries;
                    const auto result = extensions::assistResultFromWire(reply.wire, kind, request, sourceId(), extensions::kAssistPriorityLive);
                    done(result ? *result : unavailable());
                });
            if (!sent) {
                done(unavailable());  // busy or not advertised: nothing cached for an adapter
            }
            return;
        }
        // A built-in helper. Hover asks it about the one name; completion has it list the names it
        // defines that start with the prefix. Listed names are remembered (and refreshed after
        // every Run), so a busy session is served from them.
        const quint64 generation = session.generation();
        const bool cached = cell->liveNamesGeneration == generation;
        if (kind == extensions::AssistKind::Hover) {
            const bool asked = session.canAssist(kind)
                && session.assist(kind, request.text, request.cursor,
                    [weak, request, generation, done](const extensions::ReplAssistReply& reply) {
                        const auto live = weak.lock();
                        if (!live || !live->session || live->session->generation() != generation || !reply.ok()) {
                            done(unavailable());
                            return;
                        }
                        ++store().liveQueries;
                        const auto result = extensions::assistResultFromWire(
                            reply.wire, extensions::AssistKind::Hover, request, sourceId(),
                            extensions::kAssistPriorityLive);
                        done(result ? *result : unavailable());
                    });
            if (!asked) {
                done(cached ? fromNames(cell->liveNames, kind, request) : unavailable());
            }
            return;
        }
        const auto token = extensions::identifierAt(request.text, request.cursor, extensions::TokenSyntax::Scheme);
        const bool emptyPrefix = token.start == request.cursor;
        const bool sent = session.canAssist(extensions::AssistKind::Complete)
            && session.assist(extensions::AssistKind::Complete, request.text, request.cursor,
                [weak, kind, request, generation, done, emptyPrefix](const extensions::ReplAssistReply& reply) {
                    const auto live = weak.lock();
                    if (!live || !live->session || live->session->generation() != generation) {
                        done(unavailable());
                        return;
                    }
                    if (!reply.ok()) {
                        done(live->liveNamesGeneration == generation ? fromNames(live->liveNames, kind, request)
                                                                     : unavailable());
                        return;
                    }
                    ++store().liveQueries;
                    const QList<Cell::LiveName> names = liveNamesOf(reply);
                    cacheLiveNames(*live, generation, names, emptyPrefix && kind == extensions::AssistKind::Complete);
                    done(fromNames(names, kind, request));
                });
        if (!sent) {
            done(cached ? fromNames(cell->liveNames, kind, request) : unavailable());
        }
    }

    std::weak_ptr<Cell> cell_;
};

// After a Run, asks a built-in helper (idle again, with new definitions) for its whole set of
// names, so a later Run that keeps it busy can still be completed against them. Not for adapters,
// whose answers depend on the caret. Costs one small round trip; typing never causes it.
void refreshLiveNames(const CellPtr& cell) {
    if (!cell->session || !cell->session->isStarted() || cell->session->isExternal()
        || !cell->session->canAssist(extensions::AssistKind::Complete)) {
        return;
    }
    const std::weak_ptr<Cell> weak = cell;
    const quint64 generation = cell->session->generation();
    cell->session->assist(extensions::AssistKind::Complete, QString(), 0,
        [weak, generation](const extensions::ReplAssistReply& reply) {
            const auto live = weak.lock();
            if (live && reply.ok() && live->session && live->session->generation() == generation) {
                cacheLiveNames(*live, generation, liveNamesOf(reply), true);
            }
        });
}

QVariantMap itemToMap(const extensions::CompletionItem& i) {
    return QVariantMap{{QStringLiteral("label"), i.label},
                       {QStringLiteral("detail"), i.detail},
                       {QStringLiteral("documentation"), i.documentation},
                       {QStringLiteral("insertText"), i.insertText},
                       {QStringLiteral("start"), i.replaceStart},
                       {QStringLiteral("end"), i.replaceEnd}};
}

QVariantList itemsToList(const QList<extensions::CompletionItem>& items) {
    QVariantList out;
    out.reserve(items.size());
    for (const auto& i : items) {
        out.append(itemToMap(i));
    }
    return out;
}

QVariantMap hoverToMap(const std::optional<extensions::HoverInfo>& h) {
    if (!h) {
        return {};
    }
    return QVariantMap{{QStringLiteral("contents"), h->contents},
                       {QStringLiteral("start"), h->rangeStart},
                       {QStringLiteral("end"), h->rangeEnd}};
}

// The built-in static catalogues, shared by every controller.
const std::vector<std::shared_ptr<extensions::AssistSource>>& staticAssistSources() {
    static const std::vector<std::shared_ptr<extensions::AssistSource>> sources{
        extensions::makeStaticSchemeSource(extensions::SchemeDialect::Biwa),
        extensions::makeStaticSchemeSource(extensions::SchemeDialect::Gambit)};
    return sources;
}

// The language a provider's cells are written in, as the editor's highlighter and token rules
// know it: "scheme" for the built-ins, the manifest's `language` for an extension's.
QString assistLanguageOf(const extensions::ReplProvider& provider) {
    if (const auto* external = provider.external()) {
        return external->language;
    }
    return QStringLiteral("scheme");
}

QString highlighterFor(const QString& language) {
    return language == QLatin1String("scheme") || language == QLatin1String("python") ? language : QString();
}

// The context a ticket is compared with: what the editor last reported, and the live session now.
extensions::AssistTicket currentContext(const QString& owner, const QString& cellId, const AssistState& state) {
    extensions::AssistTicket now;
    now.ownerKey = owner;
    now.blockId = cellId;
    now.documentRevision = static_cast<quint64>(state.contextRevision);
    now.cursor = state.contextCursor;
    const CellPtr cell = findCell(owner, cellId);
    now.sessionGeneration = cell && cell->session ? cell->session->generation() : 0;
    now.kind = state.ticket.kind;
    return now;
}
#endif

}  // namespace

SchemeReplEvents& SchemeReplEvents::instance() {
    static SchemeReplEvents* events = new SchemeReplEvents;  // lives to exit; outlives sessions
    return *events;
}

SchemeReplController::SchemeReplController(QObject* parent)
    : QObject(parent),
      ownerKey_(QStringLiteral("anonymous-%1").arg(++g_anonymousOwners)),
      timeoutMs_(kDefaultTimeoutMs) {
    gambitTimeoutMs_ = storedGambitTimeoutMs();
#if defined(ZINC_HAS_EXTENSIONS)
    helperProgram_ = extensions::ExtensionHostClient::defaultHelperProgram();
    gambitHelperProgram_ = extensions::ExtensionHostClient::defaultHelperProgram(
        extensions::SchemeRuntimeKind::Gambit);
#endif
    auto& events = SchemeReplEvents::instance();
    connect(&events, &SchemeReplEvents::transcriptChanged, this,
            [this](const QString& owner, const QString& id) {
                if (owner == ownerKey_) emit transcriptChanged(id);
            });
    connect(&events, &SchemeReplEvents::gambitTimeoutMsChanged, this, [this](int ms) {
        if (ms == gambitTimeoutMs_) return;
        gambitTimeoutMs_ = ms;
        emit gambitTimeoutMsChanged();
    });
    connect(&events, &SchemeReplEvents::runningChanged, this,
            [this](const QString& owner, const QString& id, bool running) {
                if (owner == ownerKey_) emit runningChanged(id, running);
            });
}

SchemeReplController::~SchemeReplController() {
    // An unnamed controller owns its cells alone; a named owner's cells outlive the editor.
    if (ephemeral_) {
        releaseOwner(ownerKey_);
    }
}

void SchemeReplController::setOwnerKey(const QString& key) {
    if (key.isEmpty() || key == ownerKey_) {
        return;
    }
    if (ephemeral_) {
        releaseOwner(ownerKey_);
        ephemeral_ = false;
    }
    ownerKey_ = key;
    emit ownerKeyChanged();
}

QObject* SchemeReplController::registry() const {
    return registry_.data();
}

void SchemeReplController::setRegistry(QObject* registry) {
    auto* next = qobject_cast<ExtensionRegistry*>(registry);
    if (next == registry_.data()) {
        return;
    }
    if (registry_) {
        disconnect(registry_, nullptr, this, nullptr);
    }
    registry_ = next;
    if (registry_) {
        connect(registry_, &ExtensionRegistry::extensionsChanged, this, [this] {
            retireExternalSessions(registry_);
            emit providersChanged();
        });
    }
    emit registryChanged();
    emit providersChanged();
}

void SchemeReplController::retireExternalSessions(QObject* registryObject) {
#if defined(ZINC_HAS_EXTENSIONS)
    const auto* registry = qobject_cast<const ExtensionRegistry*>(registryObject);
    if (!registry) {
        return;
    }
    const QVector<extensions::ReplProvider> providers = registry->replProviders();
    extensions::ReplHostSettings host;
    host.trustExternal = qEnvironmentVariableIntValue("ZINC_REPL_TRUST_EXTERNAL") != 0;
    registry->applyExternalHostSettings(host, false);
    // Collect first: ending a session calls back into the store.
    QList<CellPtr> doomed;
    for (const CellPtr& c : std::as_const(store().cells)) {
        if (!c->session || !c->providerId.contains(QLatin1Char('/'))) {
            continue;  // built-in providers never come and go
        }
        const auto provider = extensions::findReplProviderById(providers, c->providerId);
        bool keep = provider.has_value() && provider->external()
                    && extensions::isProviderAvailable(*provider, host);
        if (keep && !c->launchKey.isEmpty()) {
            const auto launch = extensions::resolveExternalLaunch(*provider->external(), host);
            keep = launch.is_ok()
                   && registry->externalLaunchKey(*provider->external(), launch.unwrap(), false) == c->launchKey;
        }
        if (!keep) {
            doomed.append(c);
        }
    }
    for (const CellPtr& c : std::as_const(doomed)) {
        endSessionOf(c);  // cancels a pending evaluation; its late reply is dropped with the process
        c->launchKey.clear();
        appendTo(c, {entry(QStringLiteral("notice"),
                           QCoreApplication::translate(
                               "zinc::ui::SchemeReplController",
                               "The extension was changed, disabled or removed, so this session was ended."))});
    }
#else
    Q_UNUSED(registryObject);
#endif
}

bool SchemeReplController::providerAvailable(const QString& id) const {
#if defined(ZINC_HAS_EXTENSIONS)
    const auto provider = extensions::findReplProviderById(registeredProviders(*this), id);
    return provider && extensions::isProviderAvailable(*provider, hostSettingsOf(*this));
#else
    Q_UNUSED(id);
    return false;
#endif
}

bool SchemeReplController::available() const {
    return providerAvailable(QStringLiteral("biwa"));  // i18n-ignore: provider id
}

bool SchemeReplController::gambitAvailable() const {
    return providerAvailable(QStringLiteral("gambit"));  // i18n-ignore: provider id
}

QVariantMap SchemeReplController::providerForFence(const QString& fence) const {
#if defined(ZINC_HAS_EXTENSIONS)
    const auto provider = extensions::findReplProviderByFence(registeredProviders(*this), fence);
    if (!provider) {
        return {};
    }
    const auto availability = extensions::providerAvailability(*provider, hostSettingsOf(*this));
    QVariantMap map{
        {QStringLiteral("id"), provider->id},
        {QStringLiteral("fence"), provider->fence},
        {QStringLiteral("label"), provider->label},
        {QStringLiteral("description"), provider->description},
        {QStringLiteral("keywords"), provider->keywords},
        {QStringLiteral("badge"), provider->badge},
        {QStringLiteral("available"), availability.available},
        {QStringLiteral("external"), provider->isExternal()},
        {QStringLiteral("unavailableReason"), availability.available || !provider->isExternal()
                                                  ? QString() : unavailableText(availability)},
    };
    if (const auto* external = provider->external()) {
        map.insert(QStringLiteral("packageId"), external->packageId);
        map.insert(QStringLiteral("providerId"), external->providerId);
    }
    return map;
#else
    Q_UNUSED(fence);
    return {};
#endif
}

bool SchemeReplController::isReplFence(const QString& fence) const {
    return !providerForFence(fence).isEmpty();
}

bool SchemeReplController::anyProviderAvailable() const {
    for (const QVariant& p : providers()) {
        if (p.toMap().value(QStringLiteral("available")).toBool()) {
            return true;
        }
    }
    return false;
}

QVariantList SchemeReplController::providers() const {
    QVariantList list;
#if defined(ZINC_HAS_EXTENSIONS)
    for (const auto& provider : registeredProviders(*this)) {
        list.append(providerForFence(provider.fence));
    }
#endif
    return list;
}

QString SchemeReplController::cellProviderId(const QString& cellId) const {
    const CellPtr c = findCell(ownerKey_, cellId);
#if defined(ZINC_HAS_EXTENSIONS)
    return c && c->session ? c->providerId : QString();
#else
    Q_UNUSED(c);
    return {};
#endif
}

void SchemeReplController::reconcileProviders(const QVariantMap& languageByCell) {
#if defined(ZINC_HAS_EXTENSIONS)
    for (const QString& id : cellIdsOf(ownerKey_)) {
        const CellPtr c = findCell(ownerKey_, id);
        if (!c || !c->session || !languageByCell.contains(id)) {
            continue;
        }
        const auto expected = extensions::findReplProviderByFence(
            registeredProviders(*this), languageByCell.value(id).toString());
        if (!expected || expected->id != c->providerId) {
            endSessionOf(c);
        }
    }
#else
    Q_UNUSED(languageByCell);
#endif
}

void SchemeReplController::setTimeoutMs(int ms) {
    const int next = std::clamp(ms, 100, kMaxTimeoutMs);
    if (next == timeoutMs_) {
        return;
    }
    timeoutMs_ = next;
    emit timeoutMsChanged();
}

int SchemeReplController::normalizedGambitTimeoutMs(int ms) {
    return ms <= 0 ? 0 : std::clamp(ms, 100, kMaxTimeoutMs);
}

int SchemeReplController::storedGambitTimeoutMs() {
    return normalizedGambitTimeoutMs(QSettings().value(kGambitTimeoutSettingsKey, 0).toInt());
}

void SchemeReplController::storeGambitTimeoutMs(int ms) {
    const int next = normalizedGambitTimeoutMs(ms);
    if (next != storedGambitTimeoutMs()) {
        QSettings().setValue(kGambitTimeoutSettingsKey, next);
    }
    SchemeReplEvents::instance().gambitTimeoutMsChanged(next);
}

void SchemeReplController::setGambitTimeoutMs(int ms) {
    if (normalizedGambitTimeoutMs(ms) == gambitTimeoutMs_) {
        return;
    }
    storeGambitTimeoutMs(ms);  // every controller, this one included, follows the event
}

int SchemeReplController::maxSessions() {
    return g_maxSessions;
}

void SchemeReplController::setMaxSessions(int count) {
    g_maxSessions = std::max(1, count);
}

int SchemeReplController::liveSessionCount() {
    int count = 0;
    for (const CellPtr& c : std::as_const(store().cells)) {
#if defined(ZINC_HAS_EXTENSIONS)
        if (c->session && c->session->isStarted()) {
            ++count;
        }
#else
        Q_UNUSED(c);
#endif
    }
    return count;
}

bool SchemeReplController::run(const QString& cellId, const QString& source,
                               const QString& language, const QString& documentHandle) {
    if (cellId.isEmpty()) {
        return false;
    }
#if defined(ZINC_HAS_EXTENSIONS)
    if (language.startsWith(QLatin1String("zinc-repl:"))
        && !extensions::findReplProviderByFence(registeredProviders(*this), language)) {
        // An extension's language whose package is disabled, removed or not installed (or
        // recovery mode): never fall back to another runtime.
        appendTo(ensureCell(ownerKey_, cellId),
                 QVariantList{entry(QStringLiteral("error"),
                                    tr("No installed extension provides this language. It may be "
                                       "disabled or removed (Settings > Extensions)."))});
        return false;
    }
    // Launching hashes the package files now: what runs is what the user trusted.
    const extensions::ReplHostSettings host = hostSettingsOf(*this, true);
    const extensions::ReplProvider provider =
        extensions::replProviderOrDefault(registeredProviders(*this), language);
    if (const auto availability = extensions::providerAvailability(provider, host); !availability.available) {
        const auto* builtin = provider.builtin();
        const QString text =
            !builtin ? tr("%1 is not available: %2").arg(provider.label, unavailableText(availability))
            : builtin->runtime == extensions::SchemeRuntimeKind::Gambit
                ? tr("Scheme (Gambit) is not available: the "
                     "zinc-extension-host-gambit helper is missing.")
                : tr("Scheme is not available: the zinc-extension-host helper is missing.");
        const CellPtr refused = ensureCell(ownerKey_, cellId);
        if (provider.isExternal() && refused->session) {
            // No new launch, and the old session ran code that is no longer trusted: end it.
            endSessionOf(refused);
            refused->launchKey.clear();
        }
        appendTo(refused, QVariantList{entry(QStringLiteral("error"), text)});
        return false;
    }
    const CellPtr cellPtr = ensureCell(ownerKey_, cellId);
    Cell& c = *cellPtr;
    if (c.running) {
        return false;
    }
    // The trust key of what is about to run (files and launch); a session started with another
    // one is stale.
    QString launchKey;
    if (const auto* external = provider.external()) {
        if (const auto* registry = qobject_cast<const ExtensionRegistry*>(registry_.data())) {
            if (const auto launch = extensions::resolveExternalLaunch(*external, host); launch.is_ok()) {
                launchKey = registry->externalLaunchKey(*external, launch.unwrap(), true);
            }
        }
    }
    if (c.session && (c.providerId != provider.id || c.launchKey != launchKey)) {
        // The cell's language changed, or the package was replaced: the old session's
        // definitions mean nothing to the new provider or files.
        endSessionOf(cellPtr);
    }
    c.launchKey = launchKey;
    c.providerId = provider.id;
    const std::weak_ptr<Cell> weak = cellPtr;
    const extensions::ReplSessionSpec spec = extensions::makeReplSessionSpec(provider, host);
    if (!c.session) {
        c.session = makeSession(cellPtr, spec);
    }
    // Takes effect when the helper (re)starts.
    c.session->setInitPath(spec.initPath);
    if (!c.session->isStarted() && liveSessionCount() >= g_maxSessions) {
        appendTo(cellPtr, {entry(QStringLiteral("error"),
                              tr("Too many Scheme sessions are open (%1). Stop a session or "
                                 "close a page with a REPL cell, then run again.")
                                  .arg(g_maxSessions))});
        return false;
    }

    cancelAssist(cellId);  // a Run has priority over a query in flight
    appendTo(cellPtr, {entry(QStringLiteral("input"), source)});
    setRunningOn(cellPtr, true);
    // The application API is available to built-in Scheme cells (Gambit and Biwa). Extension
    // commands and external providers get no handler: a call is answered permission-denied.
    const auto* builtinProvider = provider.builtin();
    const bool isGambit = builtinProvider && builtinProvider->runtime == extensions::SchemeRuntimeKind::Gambit;
    const bool isBiwa = builtinProvider && builtinProvider->runtime == extensions::SchemeRuntimeKind::Biwa;
    const bool scriptApi = (isGambit || isBiwa) && ScriptApi::available();
    std::shared_ptr<ScriptEval> script;
    if (scriptApi) {
        // Captured now, at Run: where the cell is and which workspace it belongs to. Nothing a helper
        // sends later can change it.
        script = std::make_shared<ScriptEval>();
        script->origin.workspace = ScriptApi::workspaceToken();
        script->origin.pageId = ownerKey_.section(QLatin1Char('|'), 1);
        script->origin.blockHandle = documentHandle;
        if (const auto handle = application::decodeBlockHandle(documentHandle)) {
            script->origin.epoch = handle->epoch;
        }
        script->capabilities = isBiwa ? ScriptApi::biwaCellCapabilities()
                                      : ScriptApi::gambitCellCapabilities();
        script->caller = isBiwa ? QStringLiteral("biwa-cell") : QStringLiteral("gambit-cell");  // i18n-ignore: API caller id
        c.script = script;
        c.session->setApiHandler([weak](const extensions::ApiCall& call, extensions::ApiCompletion done) {
            done(answerScriptCall(weak.lock(), call));
        });
    } else {
        c.script.reset();
        c.session->setApiHandler({});
    }
    const int timeoutMs = spec.timeoutMs;
    const QString initPath = c.session->initPath();
    const bool external = spec.external;
    c.session->evaluateDetailed(source, timeoutMs,
                                [weak, timeoutMs, initPath, external](const extensions::ReplOutcome& outcome) {
        const auto live = weak.lock();
        if (!live) {
            return;
        }
        live->script.reset();  // the evaluation is over: its origin authority ends with it
        const extensions::ReplReply& reply = outcome.reply;
        QVariantList entries;
        if (outcome.init) {
            if (!outcome.init->output.isEmpty()) {
                entries.append(entry(QStringLiteral("output"), outcome.init->output));
            }
            if (outcome.init->error) {
                const auto& e = *outcome.init->error;
                entries.append(entry(
                    QStringLiteral("error"),
                    e.line > 0 ? tr("Init file error (%1, line %2): %3")
                                     .arg(initPath).arg(e.line).arg(e.message)
                               : tr("Init file error (%1): %2").arg(initPath, e.message)));
            }
        }
        if (!reply.output.isEmpty()) {
            entries.append(entry(QStringLiteral("output"), reply.output));
        }
        if (reply.value) {
            entries.append(entry(QStringLiteral("value"), *reply.value));
        }
        if (reply.error) {
            const auto& e = *reply.error;
            QString text;
            if (e.code == extensions::codes::kTimeout
                && outcome.lostPhase == extensions::ReplPhase::Startup) {
                text = external ? tr("Stopped: the adapter did not start in time.")
                                : tr("Stopped: the Scheme helper did not start in time.");
            } else if (e.code == extensions::codes::kTimeout
                       && outcome.lostPhase == extensions::ReplPhase::Init) {
                text = tr("Stopped: the init file took too long to load.");
            } else if (e.code == extensions::codes::kTimeout) {
                text = tr("Stopped: the run took longer than %n second(s).", nullptr,
                          (timeoutMs + 999) / 1000);
            } else if (e.code == extensions::codes::kCancelled) {
                text = tr("Stopped.");
            } else if (e.line > 0) {
                text = tr("Line %1: %2").arg(e.line).arg(e.message);
            } else {
                text = e.message;
            }
            entries.append(entry(QStringLiteral("error"), text));
        }
        if (reply.truncated) {
            entries.append(entry(QStringLiteral("notice"),
                                 tr("Output was cut off at its size limit.")));
        }
        setRunningOn(live, false);
        appendTo(live, entries);
        refreshLiveNames(live);
    });
    if (script && c.session->isBusy()) {
        // The evaluation and helper start it will run on are known now (the handler runs later).
        script->evalId = c.session->currentEvalId();
        script->origin.generation = c.session->generation();
    }
    return true;
#else
    Q_UNUSED(source);
    Q_UNUSED(language);
    Q_UNUSED(documentHandle);
    return false;
#endif
}

void SchemeReplController::stop(const QString& cellId) {
#if defined(ZINC_HAS_EXTENSIONS)
    const CellPtr c = findCell(ownerKey_, cellId);
    if (c && c->session) {
        c->session->stop();
    }
#else
    Q_UNUSED(cellId);
#endif
}

bool SchemeReplController::isRunning(const QString& cellId) const {
    const CellPtr c = findCell(ownerKey_, cellId);
    return c && c->running;
}

bool SchemeReplController::hasSession(const QString& cellId) const {
#if defined(ZINC_HAS_EXTENSIONS)
    const CellPtr c = findCell(ownerKey_, cellId);
    return c && c->session && c->session->isStarted();
#else
    Q_UNUSED(cellId);
    return false;
#endif
}

QVariantList SchemeReplController::transcript(const QString& cellId) const {
    const CellPtr c = findCell(ownerKey_, cellId);
    return c ? c->transcript : QVariantList{};
}

void SchemeReplController::clearTranscript(const QString& cellId) {
    const CellPtr c = findCell(ownerKey_, cellId);
    if (!c || c->transcript.isEmpty()) {
        return;
    }
    c->transcript.clear();
    emit SchemeReplEvents::instance().transcriptChanged(c->owner, c->id);
}

QString SchemeReplController::transcriptText(const QString& cellId) const {
    QStringList lines;
    for (const QVariant& e : transcript(cellId)) {
        const QVariantMap map = e.toMap();
        const QString kind = map.value(QStringLiteral("kind")).toString();
        const QString text = map.value(QStringLiteral("text")).toString();
        if (kind == QLatin1String("input")) {
            lines.append(QStringLiteral("> ") + QString(text).replace(QLatin1Char('\n'), QStringLiteral("\n  ")));
        } else if (kind == QLatin1String("value")) {
            lines.append(QStringLiteral("=> ") + text);
        } else {
            lines.append(text);
        }
    }
    return lines.join(QLatin1Char('\n'));
}

bool SchemeReplController::renameCell(const QString& from, const QString& to) {
    if (from == to || to.isEmpty()) {
        return false;
    }
    const CellPtr c = findCell(ownerKey_, from);
    if (!c || findCell(ownerKey_, to)) {
        return false;
    }
    store().cells.remove(storeKey(ownerKey_, from));
#if defined(ZINC_HAS_EXTENSIONS)
    store().assists.remove(storeKey(ownerKey_, from));  // a query against the old ID is stale
#endif
    emit SchemeReplEvents::instance().assistDocReleased(ownerKey_, from);
    c->id = to;
    store().cells.insert(storeKey(ownerKey_, to), c);
    auto& events = SchemeReplEvents::instance();
    if (c->running) {
        emit events.runningChanged(ownerKey_, from, false);
        emit events.runningChanged(ownerKey_, to, true);
    }
    emit events.transcriptChanged(ownerKey_, from);
    emit events.transcriptChanged(ownerKey_, to);
    return true;
}

void SchemeReplController::release(const QString& cellId) {
    releaseCell(ownerKey_, cellId);
}

void SchemeReplController::retainOnly(const QStringList& cellIds) {
    const QSet<QString> keep(cellIds.cbegin(), cellIds.cend());
    for (const QString& id : cellIdsOf(ownerKey_)) {
        if (!keep.contains(id)) {
            release(id);
        }
    }
#if defined(ZINC_HAS_EXTENSIONS)
    // Assist state exists for cells that never ran: forget the ones that left the page.
    const QString prefix = ownerKey_ + QLatin1Char('\x1f');
    for (auto it = store().assists.begin(); it != store().assists.end();) {
        if (it.key().startsWith(prefix) && !keep.contains(it.key().mid(prefix.size()))) {
            emit SchemeReplEvents::instance().assistDocReleased(ownerKey_, it.key().mid(prefix.size()));
            it = store().assists.erase(it);
        } else {
            ++it;
        }
    }
#endif
}

void SchemeReplController::releaseAll() {
    releaseOwner(ownerKey_);
}

QStringList SchemeReplController::cellIds() const {
    return cellIdsOf(ownerKey_);
}

QStringList SchemeReplController::cellOrder() const {
    return store().orders.value(ownerKey_);
}

void SchemeReplController::setCellOrder(const QStringList& cellIds) {
    if (cellIds.isEmpty()) {
        store().orders.remove(ownerKey_);
    } else {
        store().orders.insert(ownerKey_, cellIds);
    }
}

void SchemeReplController::releaseTab(const QString& tabId) {
    QSet<QString> owners;
    for (const CellPtr& c : std::as_const(store().cells)) {
        if (ownerBelongsToTab(c->owner, tabId)) {
            owners.insert(c->owner);
        }
    }
    for (auto it = store().orders.cbegin(); it != store().orders.cend(); ++it) {
        if (ownerBelongsToTab(it.key(), tabId)) {
            owners.insert(it.key());
        }
    }
    for (const QString& owner : std::as_const(owners)) {
        releaseOwner(owner);
    }
}

// ---- Editor assistance ------------------------------------------------------------------------

#if defined(ZINC_HAS_EXTENSIONS)
namespace {

AssistPtr assistStateOf(const QString& owner, const QString& cellId) {
    AssistPtr& slot = store().assists[storeKey(owner, cellId)];
    if (!slot) {
        slot = std::make_shared<AssistState>();
    }
    return slot;
}

// Sources for a request: the built-in static ones and any added ones that handle it, then the
// cell's live session (a source of its own, created per query so it holds no state).
std::vector<std::shared_ptr<extensions::AssistSource>> sourcesFor(const extensions::AssistRequest& request,
                                                                   const CellPtr& cell) {
    std::vector<std::shared_ptr<extensions::AssistSource>> out;
    for (const auto& source : staticAssistSources()) {
        if (source->handles(request)) {
            out.push_back(source);
        }
    }
    for (const auto& source : store().extraSources) {
        if (source->handles(request)) {
            out.push_back(source);
        }
    }
    if (cell) {
        out.push_back(std::make_shared<LiveSessionSource>(cell));
    }
    return out;
}

}  // namespace
#endif

QVariantMap SchemeReplController::assistInfo(const QString& fence) const {
#if defined(ZINC_HAS_EXTENSIONS)
    const auto provider = extensions::findReplProviderByFence(registeredProviders(*this), fence);
    if (!provider) {
        return {};
    }
    const QString language = assistLanguageOf(*provider);
    extensions::AssistRequest probe;
    probe.providerId = provider->id;
    probe.language = language;
    bool hasStatic = false;
    for (const auto& source : staticAssistSources()) {
        hasStatic = hasStatic || source->handles(probe);
    }
    for (const auto& source : store().extraSources) {
        hasStatic = hasStatic || source->handles(probe);
    }
    // A live source can only answer once a session runs, which is not known without starting
    // one: the editor asks anyway and gets nothing when there is none.
    return QVariantMap{{QStringLiteral("language"), language},
                       {QStringLiteral("highlighter"), highlighterFor(language)},
                       {QStringLiteral("providerId"), provider->id},
                       {QStringLiteral("completion"), true},
                       {QStringLiteral("hover"), true},
                       {QStringLiteral("static"), hasStatic}};
#else
    Q_UNUSED(fence);
    return {};
#endif
}

QVariantMap SchemeReplController::requestCompletions(const QString& cellId, const QString& fence,
                                                     const QString& text, int cursor, qint64 revision,
                                                     bool explicitRequest) {
#if defined(ZINC_HAS_EXTENSIONS)
    namespace ex = extensions;
    const auto provider = ex::findReplProviderByFence(registeredProviders(*this), fence);
    if (cellId.isEmpty() || !provider || !ex::isValidOffset(text, cursor)
        || text.toUtf8().size() > ex::limits::kMaxReplSourceBytes) {
        return {};
    }
    const AssistPtr state = assistStateOf(ownerKey_, cellId);
    const CellPtr cell = findCell(ownerKey_, cellId);
    cancelAssist(cellId);

    ex::AssistRequest request;
    request.ticket.id = ++store().nextTicket;
    request.ticket.ownerKey = ownerKey_;
    request.ticket.blockId = cellId;
    request.ticket.documentRevision = static_cast<quint64>(revision);
    request.ticket.cursor = cursor;
    request.ticket.sessionGeneration = cell && cell->session ? cell->session->generation() : 0;
    request.ticket.kind = ex::AssistKind::Complete;
    request.providerId = provider->id;
    request.language = assistLanguageOf(*provider);
    request.text = text;
    request.cursor = cursor;
    request.explicitRequest = explicitRequest;

    *state = AssistState{};
    state->ticket = request.ticket;
    state->request = request;
    state->contextRevision = revision;
    state->contextCursor = cursor;
    state->active = true;
    state->synchronous = true;
    state->sources = sourcesFor(request, cell);
    state->pending = static_cast<int>(state->sources.size());

    const QString owner = ownerKey_;
    const QPointer<SchemeReplController> self(this);
    const quint64 ticketId = request.ticket.id;
    const auto sources = state->sources;  // iterate a copy: answers may cancel the query
    for (const auto& source : sources) {
        source->complete(request, [self, owner, cellId, ticketId, state](ex::AssistResult result) {
            // Stale: another query, a cancel, or the document or session moved on.
            if (!state->active || state->ticket.id != ticketId
                || !ex::ticketMatches(state->ticket, currentContext(owner, cellId, *state))) {
                return;
            }
            --state->pending;
            if (result.available) {
                state->results.append(result);
            }
            // A source that could not answer adds nothing: no signal.
            if (!state->synchronous && self && result.available) {
                emit self->assistCompletions(cellId, static_cast<qint64>(ticketId),
                                             itemsToList(ex::mergeCompletions(state->results)),
                                             state->pending > 0);
            }
        });
        if (!state->active || state->ticket.id != ticketId) {
            break;
        }
    }
    state->synchronous = false;
    return QVariantMap{{QStringLiteral("ticket"), static_cast<qint64>(ticketId)},
                       {QStringLiteral("items"), itemsToList(ex::mergeCompletions(state->results))},
                       {QStringLiteral("pending"), state->pending > 0}};
#else
    Q_UNUSED(cellId); Q_UNUSED(fence); Q_UNUSED(text); Q_UNUSED(cursor); Q_UNUSED(revision);
    Q_UNUSED(explicitRequest);
    return {};
#endif
}

QVariantMap SchemeReplController::requestHover(const QString& cellId, const QString& fence,
                                               const QString& text, int offset, qint64 revision) {
#if defined(ZINC_HAS_EXTENSIONS)
    namespace ex = extensions;
    const auto provider = ex::findReplProviderByFence(registeredProviders(*this), fence);
    if (cellId.isEmpty() || !provider || !ex::isValidOffset(text, offset)
        || text.toUtf8().size() > ex::limits::kMaxReplSourceBytes) {
        return {};
    }
    const AssistPtr state = assistStateOf(ownerKey_, cellId);
    state->contextRevision = revision;  // the editor's state at the time of the request
    const CellPtr cell = findCell(ownerKey_, cellId);
    // A hover does not displace the completion query of the same cell.
    auto hoverState = std::make_shared<AssistState>();
    ex::AssistRequest request;
    request.ticket.id = ++store().nextTicket;
    request.ticket.ownerKey = ownerKey_;
    request.ticket.blockId = cellId;
    request.ticket.documentRevision = static_cast<quint64>(revision);
    request.ticket.cursor = offset;
    request.ticket.sessionGeneration = cell && cell->session ? cell->session->generation() : 0;
    request.ticket.kind = ex::AssistKind::Hover;
    request.providerId = provider->id;
    request.language = assistLanguageOf(*provider);
    request.text = text;
    request.cursor = offset;

    hoverState->ticket = request.ticket;
    hoverState->request = request;
    hoverState->active = true;
    hoverState->synchronous = true;
    hoverState->sources = sourcesFor(request, cell);
    hoverState->pending = static_cast<int>(hoverState->sources.size());

    const QString owner = ownerKey_;
    const QPointer<SchemeReplController> self(this);
    const quint64 ticketId = request.ticket.id;
    const qint64 contextRevision = revision;
    for (const auto& source : hoverState->sources) {
        source->hover(request, [self, owner, cellId, ticketId, hoverState, state, contextRevision](ex::AssistResult result) {
            // A hover is stale once the document changed (or the session was replaced); the
            // pointer position is not part of it. The cell's completion state holds the latest
            // revision the editor reported.
            const qint64 latest = state->contextRevision;
            ex::AssistTicket now = hoverState->ticket;
            now.documentRevision = static_cast<quint64>(latest);
            const CellPtr live = findCell(owner, cellId);
            now.sessionGeneration = live && live->session ? live->session->generation() : 0;
            if (!hoverState->active || hoverState->ticket.id != ticketId
                || !ex::ticketMatches(hoverState->ticket, now) || latest != contextRevision) {
                return;
            }
            --hoverState->pending;
            if (result.available) {
                hoverState->results.append(result);
            }
            if (!hoverState->synchronous && self && result.available) {
                emit self->assistHover(cellId, static_cast<qint64>(ticketId),
                                       hoverToMap(ex::pickHover(hoverState->results)),
                                       hoverState->pending > 0);
            }
        });
    }
    hoverState->synchronous = false;
    return QVariantMap{{QStringLiteral("ticket"), static_cast<qint64>(ticketId)},
                       {QStringLiteral("hover"), hoverToMap(ex::pickHover(hoverState->results))},
                       {QStringLiteral("pending"), hoverState->pending > 0}};
#else
    Q_UNUSED(cellId); Q_UNUSED(fence); Q_UNUSED(text); Q_UNUSED(offset); Q_UNUSED(revision);
    return {};
#endif
}

void SchemeReplController::noteDocumentState(const QString& cellId, qint64 revision, int cursor) {
#if defined(ZINC_HAS_EXTENSIONS)
    const auto it = store().assists.find(storeKey(ownerKey_, cellId));
    if (it == store().assists.end()) {
        // No query has been made yet: remember the state so a first hover can compare against it.
        AssistPtr state = assistStateOf(ownerKey_, cellId);
        state->contextRevision = revision;
        state->contextCursor = cursor;
        return;
    }
    (*it)->contextRevision = revision;
    (*it)->contextCursor = cursor;
#else
    Q_UNUSED(cellId); Q_UNUSED(revision); Q_UNUSED(cursor);
#endif
}

bool SchemeReplController::replaceRange(QQuickTextDocument* document, int start, int end,
                                        const QString& expected, const QString& text) const {
    QTextDocument* doc = document ? document->textDocument() : nullptr;
    if (!doc || start < 0 || end < start) {
        return false;
    }
    const QString current = doc->toPlainText();
    if (end > current.size() || current.mid(start, end - start) != expected) {
        return false;
    }
    QTextCursor cursor(doc);
    cursor.setPosition(start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    cursor.beginEditBlock();
    cursor.insertText(text);
    cursor.endEditBlock();
    return true;
}

QVariantMap SchemeReplController::saveScript(const QVariant& pathOrUrl, const QString& text) const {
    return saveReplScript(pathOrUrl, text);
}

QVariantMap SchemeReplController::loadScript(const QVariant& pathOrUrl) const {
    return loadReplScript(pathOrUrl);
}

QString SchemeReplController::defaultScriptSuffix(const QString& fence) const {
    return replScriptSuffixForLanguage(fence, assistInfo(fence).value(QStringLiteral("highlighter")).toString());
}

namespace {
QVariantMap noStore() {
    return {{QStringLiteral("ok"), false},
            {QStringLiteral("error"), QCoreApplication::translate("SchemeReplController", "The database is not available.")}};
}
}  // namespace

QVariantList SchemeReplController::listDatabaseScripts(QObject* store) const {
    auto* data = qobject_cast<DataStore*>(store);
    return data ? repl_script_store::listScripts(*data) : QVariantList{};
}

QVariantMap SchemeReplController::saveDatabaseScript(QObject* store, const QString& name, const QString& fence,
                                                     const QString& text, const QString& replacePageId) const {
    auto* data = qobject_cast<DataStore*>(store);
    return data ? repl_script_store::saveScript(*data, name, fence, text, replacePageId) : noStore();
}

QVariantMap SchemeReplController::loadDatabaseScript(QObject* store, const QString& pageId) const {
    auto* data = qobject_cast<DataStore*>(store);
    return data ? repl_script_store::loadScript(*data, pageId) : noStore();
}

QVariantMap SchemeReplController::deleteDatabaseScript(QObject* store, const QString& pageId) const {
    auto* data = qobject_cast<DataStore*>(store);
    return data ? repl_script_store::deleteScript(*data, pageId) : noStore();
}

void SchemeReplController::cancelAssist(const QString& cellId) {
#if defined(ZINC_HAS_EXTENSIONS)
    const auto it = store().assists.find(storeKey(ownerKey_, cellId));
    if (it == store().assists.end()) {
        return;
    }
    const AssistPtr state = *it;
    if (state->active) {
        state->active = false;
        for (const auto& source : state->sources) {
            source->cancel();
        }
    }
    // The cell's session drops its own query when a Run starts; for any other cancel the reply is
    // simply ignored here (the ticket no longer matches an active query).
#else
    Q_UNUSED(cellId);
#endif
}

void SchemeReplController::addAssistSource(std::shared_ptr<extensions::AssistSource> source) {
#if defined(ZINC_HAS_EXTENSIONS)
    if (source) {
        store().extraSources.push_back(std::move(source));
    }
#else
    Q_UNUSED(source);
#endif
}

void SchemeReplController::removeAssistSource(const std::shared_ptr<extensions::AssistSource>& source) {
#if defined(ZINC_HAS_EXTENSIONS)
    auto& list = store().extraSources;
    list.erase(std::remove(list.begin(), list.end(), source), list.end());
#else
    Q_UNUSED(source);
#endif
}

int SchemeReplController::liveAssistQueryCount() {
#if defined(ZINC_HAS_EXTENSIONS)
    return store().liveQueries;
#else
    return 0;
#endif
}

}  // namespace zinc::ui
