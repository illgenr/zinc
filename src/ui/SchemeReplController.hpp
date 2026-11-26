#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <memory>

namespace zinc::extensions {
class SchemeReplSession;
}

namespace zinc::ui {

/**
 * Scheme REPL cells of one open editor (plan/scheme-repl.md).
 *
 * A REPL cell is a code block whose language is `zinc-repl`. Each cell, identified by its stable
 * block ID, gets its own helper process (`zinc-extension-host --repl`), started on its first
 * run, so definitions survive successive runs, row moves and delegate recreation. The
 * transcript lives here too, so every output placement shows the same entries. Nothing runs
 * when a page opens or syncs: only run() starts a helper.
 *
 * One evaluation runs at a time per cell, and at most maxSessions() helpers run across all
 * editors. A timeout, stop() or a helper crash ends the cell's session: the transcript is kept
 * with a "definitions lost" notice, and the next run() starts fresh. release() (block deleted),
 * retainOnly() (cells left on the page), releaseAll() (page closed or changed) and destruction
 * stop the helpers.
 *
 * Transcript entries are {kind, text} maps; kind is "input", "output", "value", "error" or
 * "notice".
 *
 * Builds without ZINC_HAS_EXTENSIONS get available == false, and run() does nothing.
 */
class SchemeReplController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(int timeoutMs READ timeoutMs WRITE setTimeoutMs NOTIFY timeoutMsChanged)

public:
    static inline const QString kReplLanguage = QStringLiteral("zinc-repl");  // i18n-ignore: stored block language

    explicit SchemeReplController(QObject* parent = nullptr);
    ~SchemeReplController() override;

    // The helper is built in and present on disk.
    bool available() const;

    int timeoutMs() const { return timeoutMs_; }
    void setTimeoutMs(int ms);

    // Helpers across every controller in this process.
    static int maxSessions();
    static void setMaxSessions(int count);  // tests
    static int liveSessionCount();

    // Starts an evaluation of `source` in the cell's session. False (with an error entry in the
    // transcript when there is a cell to show it) when unavailable, busy or over the limit.
    Q_INVOKABLE bool run(const QString& cellId, const QString& source);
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
    Q_INVOKABLE QStringList cellIds() const { return cells_.keys(); }

    // Overrides the helper (tests); defaults to the one beside the executable.
    void setHelperProgram(const QString& program) { helperProgram_ = program; }

signals:
    void transcriptChanged(const QString& cellId);
    void runningChanged(const QString& cellId, bool running);
    void timeoutMsChanged();

private:
    struct Cell;

    Cell& cell(const QString& cellId);
    void append(const QString& cellId, const QVariantList& entries);
    void setRunning(const QString& cellId, bool running);

    QHash<QString, std::shared_ptr<Cell>> cells_;
    QString helperProgram_;
    int timeoutMs_;
};

}  // namespace zinc::ui
