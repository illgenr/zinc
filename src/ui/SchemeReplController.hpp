#pragma once

#include <QObject>
#include <QPointer>
#include <QQuickTextDocument>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <memory>

namespace zinc::extensions {
class AssistSource;
}

namespace zinc::ui {

class ExtensionRegistry;

/**
 * Process-wide notifications of the REPL session store. Controllers forward the ones for their
 * owner; a session's output reaches its transcript whether or not any controller is alive.
 */
class SchemeReplEvents : public QObject {
    Q_OBJECT
public:
    static SchemeReplEvents& instance();
signals:
    void ownerKeyChanged();
    void transcriptChanged(const QString& owner, const QString& cellId);
    void runningChanged(const QString& owner, const QString& cellId, bool running);
    // The stored Gambit evaluation limit changed (Settings or any controller); live controllers follow.
    void gambitTimeoutMsChanged(int ms);
    // A cell (or a query-only cell) of the owner is gone or was renamed: language services close
    // the document they kept for it.
    void assistDocReleased(const QString& owner, const QString& cellId);
};

/**
 * Scheme REPL cells of one open editor (plan/scheme-repl.md).
 *
 * A REPL cell is a code block whose language is `zinc-repl` (Biwa, always) or `zinc-repl-gambit`
 * (Gambit, experimental; see replRuntimeForLanguage()). Each cell, identified by its stable
 * block ID, gets its own helper process (`zinc-extension-host --repl`), started on its first
 * run, so definitions survive successive runs, row moves and delegate recreation. The
 * transcript lives here too, so every output placement shows the same entries. Nothing runs
 * when a page opens or syncs: only run() starts a helper.
 *
 * Sessions and transcripts live in a process-wide store, keyed by owner key + block ID, not in
 * the controller. The owner key names one open page instance (editor tab + page; BlockEditor
 * sets "<tabId>|<pageId>"), so an editor that is hidden, destroyed and rebuilt for the same tab
 * and page finds its helpers, pending evaluation, definitions and transcript again, and output
 * that arrives meanwhile lands in the transcript. A controller whose ownerKey was never set owns
 * its cells alone and releases them when destroyed. Whoever closes a tab or window calls
 * releaseTab(); quitting releases everything.
 *
 * One evaluation runs at a time per cell, and at most maxSessions() helpers run across all
 * owners, hidden ones included. A timeout, stop() or a helper crash ends the cell's session: the transcript is kept
 * with a "definitions lost" notice, and the next run() starts fresh. release() (block deleted),
 * retainOnly() (cells left on the page), releaseAll() (page closed or changed) and destruction
 * stop the helpers.
 *
 * A Gambit cell loads the init file (extensions/GambitInit.hpp) once per helper start, before
 * its first evaluation: its output and any error (with path and line) go to the transcript, and
 * the cell's source is evaluated either way. Its evaluation is unlimited unless gambitTimeoutMs
 * says otherwise. A session lost while starting, loading the init file or evaluating leaves a
 * notice naming that phase.
 *
 * Transcript entries are {kind, text} maps; kind is "input", "output", "value", "error" or
 * "notice".
 *
 * Builds without ZINC_HAS_EXTENSIONS get available == false, and run() does nothing.
 */
class SchemeReplController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool gambitAvailable READ gambitAvailable CONSTANT)
    // The registered REPL providers, in menu order: maps {id, fence, label, description,
    // keywords, badge, available}. label, description, keywords and badge are source text for
    // qsTranslate (contexts SlashMenu, SlashMenuKeywords, ReplBlock).
    //   external (bool), unavailableReason (translated text, "" when available), and for external
    //   providers also packageId, providerId. External providers come from `registry`.
    Q_PROPERTY(QVariantList providers READ providers NOTIFY providersChanged)
    // The ExtensionRegistry that supplies external providers (packages' "contributes.repls");
    // optional. Its changes (a package added, disabled, removed) update `providers` and end the
    // sessions of cells whose provider disappeared.
    Q_PROPERTY(QObject* registry READ registry WRITE setRegistry NOTIFY registryChanged)
    Q_PROPERTY(int timeoutMs READ timeoutMs WRITE setTimeoutMs NOTIFY timeoutMsChanged)
    Q_PROPERTY(int gambitTimeoutMs READ gambitTimeoutMs WRITE setGambitTimeoutMs
                   NOTIFY gambitTimeoutMsChanged)
    Q_PROPERTY(QString ownerKey READ ownerKey WRITE setOwnerKey NOTIFY ownerKeyChanged)

public:
    static inline const QString kReplLanguage = QStringLiteral("zinc-repl");  // i18n-ignore: stored block language

    explicit SchemeReplController(QObject* parent = nullptr);
    ~SchemeReplController() override;

    // The Biwa helper is built in and present on disk. Gates REPL cells in general.
    bool available() const;
    // The experimental Gambit helper (zinc-extension-host-gambit) is present on disk.
    bool gambitAvailable() const;
    // Some provider's helper is present: REPL fences render as cells (Run reports what is missing).
    Q_INVOKABLE bool anyProviderAvailable() const;

    QVariantList providers() const;
    QObject* registry() const;
    void setRegistry(QObject* registry);
    // The provider owning `fence` as a map (see providers), empty when it is no REPL fence.
    Q_INVOKABLE QVariantMap providerForFence(const QString& fence) const;
    Q_INVOKABLE bool isReplFence(const QString& fence) const;
    // The provider a cell's live session is bound to; empty without a session.
    Q_INVOKABLE QString cellProviderId(const QString& cellId) const;
    // `languageByCell`: block ID -> its current language ("" when not a code block). Ends the
    // session (like Stop; the transcript says definitions are lost) of every cell whose language
    // now belongs to a different provider or to none.
    Q_INVOKABLE void reconcileProviders(const QVariantMap& languageByCell);

    int timeoutMs() const { return timeoutMs_; }
    void setTimeoutMs(int ms);

    // Evaluation limit of Gambit cells in ms; 0 (the default) is unlimited. Persisted in the
    // QSettings key `extensions/gambitTimeoutMs`. Biwa cells keep timeoutMs.
    int gambitTimeoutMs() const { return gambitTimeoutMs_; }
    void setGambitTimeoutMs(int ms);
    // 0 stays 0 (unlimited); anything else is clamped to 100..kMaxTimeoutMs.
    static int normalizedGambitTimeoutMs(int ms);
    // The persisted value (0 when unset); Settings uses it so no controller is needed.
    static int storedGambitTimeoutMs();
    // Persists the limit and tells every live controller (SchemeReplEvents).
    static void storeGambitTimeoutMs(int ms);
    static inline const QString kGambitTimeoutSettingsKey =
        QStringLiteral("extensions/gambitTimeoutMs");  // i18n-ignore: settings key

    QString ownerKey() const { return ownerKey_; }
    // Adopts the cells stored under `key`. An unnamed controller first releases its own cells;
    // a named one leaves its old owner's cells to whoever releases them. Empty keys are ignored.
    void setOwnerKey(const QString& key);

    // Ends the session of every cell, whatever its owner, whose external provider the registry no
    // longer offers (package disabled, removed, discovery off), cannot run (trust revoked or
    // lost, interpreter gone) or whose package files or launch differ from what the session was
    // started with (replaced). A pending evaluation is cancelled and its late reply dropped. The
    // registry calls it whenever its list changes.
    static void retireExternalSessions(QObject* registry);

    // Helpers across every owner in this process.
    static int maxSessions();
    static void setMaxSessions(int count);  // tests
    static int liveSessionCount();

    // Starts an evaluation of `source` in the cell's session, on the runtime of the cell's
    // `language` (unknown languages mean Biwa). False (with an error entry in the
    // transcript when there is a cell to show it) when unavailable, busy or over the limit.
    //
    // `documentHandle` is the cell's block handle in its editor (BlockEditor.documentHandleForBlock),
    // captured now: it is the origin of the application API calls the evaluation makes
    // (docs/application-api.md section 13). Built-in Scheme cells (Gambit and Biwa) get the API;
    // for external providers the handle is ignored.
    Q_INVOKABLE bool run(const QString& cellId, const QString& source,
                         const QString& language = kReplLanguage,
                         const QString& documentHandle = QString());
    Q_INVOKABLE void stop(const QString& cellId);
    Q_INVOKABLE bool isRunning(const QString& cellId) const;
    Q_INVOKABLE bool hasSession(const QString& cellId) const;
    Q_INVOKABLE QVariantList transcript(const QString& cellId) const;
    Q_INVOKABLE void clearTranscript(const QString& cellId);
    // Plain text of the transcript, for copying.
    Q_INVOKABLE QString transcriptText(const QString& cellId) const;

    // Moves a cell's session and transcript to a new ID, e.g. after a page reload gave every
    // block a new ID (Markdown stores none). No-op when `from` is unknown or `to` is in use.
    Q_INVOKABLE bool renameCell(const QString& from, const QString& to);
    Q_INVOKABLE void release(const QString& cellId);
    Q_INVOKABLE void retainOnly(const QStringList& cellIds);
    Q_INVOKABLE void releaseAll();
    Q_INVOKABLE QStringList cellIds() const;
    // Cell IDs of this owner in page order, as last set by the editor; lets a rebuilt editor
    // match its (new) block IDs to the surviving sessions by position.
    Q_INVOKABLE QStringList cellOrder() const;
    Q_INVOKABLE void setCellOrder(const QStringList& cellIds);
    // Releases every owner key of the tab: "<tabId>|<anything>". Tab or window closed.
    Q_INVOKABLE void releaseTab(const QString& tabId);

    // ---- Editor assistance (plan/language-providers.md, milestone 4) ----
    //
    // Completion and hover for the cell's input, language-agnostic: the controller asks every
    // assist source that handles the cell's provider (the static catalogue, the cell's live
    // session when it is idle, and any source added with addAssistSource(), which is where a
    // language service plugs in) and merges the answers (live > service > static, the same label
    // once). Static answers come back from the call itself; later ones arrive as signals with the
    // merged list so far. Typing and hovering never start a session or evaluate anything: the live
    // source only talks to a session that is already started and idle, and a Run cancels the query
    // in flight. Positions are UTF-16 offsets into the `text` passed to the call.
    //
    // A reply is applied only when the ticket still matches (owner, cell, document revision,
    // caret, session generation): the editor reports edits and caret moves with noteDocumentState().
    //
    // assistInfo(fence): {language, highlighter ("scheme", "python" or ""), completion, hover}
    // without touching a session. Empty map for a fence that is no REPL fence.
    Q_INVOKABLE QVariantMap assistInfo(const QString& fence) const;
    // {ticket, items, pending}; items are maps {label, detail, documentation, insertText, start, end}.
    Q_INVOKABLE QVariantMap requestCompletions(const QString& cellId, const QString& fence,
                                               const QString& text, int cursor, qint64 revision,
                                               bool explicitRequest);
    // {ticket, hover: {contents, start, end} or {}, pending}.
    Q_INVOKABLE QVariantMap requestHover(const QString& cellId, const QString& fence,
                                         const QString& text, int offset, qint64 revision);
    // The editor's current document revision and caret for the cell; a query made against
    // another one is stale and its late answers are dropped.
    Q_INVOKABLE void noteDocumentState(const QString& cellId, qint64 revision, int cursor);
    // Drops the query in flight (focus left, popup closed, Run pressed).
    Q_INVOKABLE void cancelAssist(const QString& cellId);
    // Replaces [start, end) of the editor's document with `text` as one edit (one undo step), only
    // when that range still holds `expected`. False when it does not (the text changed).
    Q_INVOKABLE bool replaceRange(QQuickTextDocument* document, int start, int end,
                                  const QString& expected, const QString& text) const;
    // Script files (the cell's Script menu). Plain file operations: no session starts and no code
    // runs. `pathOrUrl` is a local path or a file:// URL. {ok, path, error} and
    // {ok, path, text, error}; limits and rules are in ReplScriptFile.hpp.
    Q_INVOKABLE QVariantMap saveScript(const QVariant& pathOrUrl, const QString& text) const;
    Q_INVOKABLE QVariantMap loadScript(const QVariant& pathOrUrl) const;
    // "scm", "py" or "txt" for a REPL fence.
    Q_INVOKABLE QString defaultScriptSuffix(const QString& fence) const;
    // Scripts saved in the database (pages of the Scripts notebook; ReplScriptStore.hpp). `store` is
    // the DataStore; with anything else every call fails. Nothing runs.
    Q_INVOKABLE QVariantList listDatabaseScripts(QObject* store) const;
    Q_INVOKABLE QVariantMap saveDatabaseScript(QObject* store, const QString& name, const QString& fence,
                                               const QString& text, const QString& replacePageId = {}) const;
    Q_INVOKABLE QVariantMap loadDatabaseScript(QObject* store, const QString& pageId) const;
    Q_INVOKABLE QVariantMap deleteDatabaseScript(QObject* store, const QString& pageId) const;
    // More producers, process-wide. Sources are consulted in addition to the built-in ones.
    static void addAssistSource(std::shared_ptr<extensions::AssistSource> source);
    static void removeAssistSource(const std::shared_ptr<extensions::AssistSource>& source);
    // Queries answered by live sessions since startup (tests).
    static int liveAssistQueryCount();

    // Overrides the helpers (tests); default to the ones beside the executable.
    QString helperProgram() const { return helperProgram_; }
    QString gambitHelperProgram() const { return gambitHelperProgram_; }
    void setHelperProgram(const QString& program) { helperProgram_ = program; emit providersChanged(); }
    void setGambitHelperProgram(const QString& program) { gambitHelperProgram_ = program; emit providersChanged(); }

signals:
    void ownerKeyChanged();
    void transcriptChanged(const QString& cellId);
    void runningChanged(const QString& cellId, bool running);
    void timeoutMsChanged();
    void gambitTimeoutMsChanged();
    void providersChanged();
    void registryChanged();
    // Later answers of a query (see requestCompletions / requestHover): the merged result so far
    // and whether more sources are still to answer.
    void assistCompletions(const QString& cellId, qint64 ticket, const QVariantList& items, bool pending);
    void assistHover(const QString& cellId, qint64 ticket, const QVariantMap& hover, bool pending);

private:
    QPointer<ExtensionRegistry> registry_;
    bool providerAvailable(const QString& id) const;
    QString ownerKey_;
    bool ephemeral_ = true;
    QString helperProgram_;
    QString gambitHelperProgram_;
    int timeoutMs_;
    int gambitTimeoutMs_ = 0;
};

}  // namespace zinc::ui
