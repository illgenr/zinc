#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVariantList>

namespace zinc::ui {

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

    // Helpers across every owner in this process.
    static int maxSessions();
    static void setMaxSessions(int count);  // tests
    static int liveSessionCount();

    // Starts an evaluation of `source` in the cell's session, on the runtime of the cell's
    // `language` (unknown languages mean Biwa). False (with an error entry in the
    // transcript when there is a cell to show it) when unavailable, busy or over the limit.
    Q_INVOKABLE bool run(const QString& cellId, const QString& source,
                         const QString& language = kReplLanguage);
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

    // Overrides the helpers (tests); default to the ones beside the executable.
    void setHelperProgram(const QString& program) { helperProgram_ = program; }
    void setGambitHelperProgram(const QString& program) { gambitHelperProgram_ = program; }

signals:
    void ownerKeyChanged();
    void transcriptChanged(const QString& cellId);
    void runningChanged(const QString& cellId, bool running);
    void timeoutMsChanged();
    void gambitTimeoutMsChanged();

private:
    QString ownerKey_;
    bool ephemeral_ = true;
    QString helperProgram_;
    QString gambitHelperProgram_;
    int timeoutMs_;
    int gambitTimeoutMs_ = 0;
};

}  // namespace zinc::ui
