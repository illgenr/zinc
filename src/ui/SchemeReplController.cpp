#include "ui/SchemeReplController.hpp"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>
#include <QPointer>
#include <QSettings>
#include <QSet>
#include <QVariantMap>

#include <algorithm>
#include <memory>

#if defined(ZINC_HAS_EXTENSIONS)
#include "extensions/ExtensionHostClient.hpp"
#include "extensions/ExtensionRuntime.hpp"
#include "extensions/GambitInit.hpp"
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


struct Cell {
    QString owner;
    QString id;  // current ID; renameCell() changes it, so callbacks read it from here
    QVariantList transcript;
    bool running = false;
#if defined(ZINC_HAS_EXTENSIONS)
    extensions::SchemeRuntimeKind runtime = extensions::SchemeRuntimeKind::Biwa;
    std::unique_ptr<extensions::SchemeReplSession> session;
#endif
};

using CellPtr = std::shared_ptr<Cell>;

struct Store {
    QHash<QString, CellPtr> cells;        // by storeKey(owner, cellId)
    QHash<QString, QStringList> orders;   // owner -> cell IDs in page order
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
    store().orders.remove(owner);
}

int g_anonymousOwners = 0;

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

bool SchemeReplController::available() const {
#if defined(ZINC_HAS_EXTENSIONS)
    return QFileInfo(helperProgram_).isExecutable();
#else
    return false;
#endif
}

bool SchemeReplController::gambitAvailable() const {
#if defined(ZINC_HAS_EXTENSIONS)
    return QFileInfo(gambitHelperProgram_).isExecutable();
#else
    return false;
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
                               const QString& language) {
    if (cellId.isEmpty()) {
        return false;
    }
#if defined(ZINC_HAS_EXTENSIONS)
    const auto runtime =
        extensions::replRuntimeForLanguage(language).value_or(extensions::SchemeRuntimeKind::Biwa);
    const bool gambit = runtime == extensions::SchemeRuntimeKind::Gambit;
    if (!(gambit ? gambitAvailable() : available())) {
        appendTo(ensureCell(ownerKey_, cellId), {entry(QStringLiteral("error"),
                              gambit ? tr("Scheme (Gambit) is not available: the "
                                          "zinc-extension-host-gambit helper is missing.")
                                     : tr("Scheme is not available: the zinc-extension-host "
                                          "helper is missing."))});
        return false;
    }
    const CellPtr cellPtr = ensureCell(ownerKey_, cellId);
    Cell& c = *cellPtr;
    if (c.running) {
        return false;
    }
    if (c.session && c.runtime != runtime) {
        // The cell's language changed: the old runtime's definitions mean nothing to the new one.
        c.session.reset();
    }
    c.runtime = runtime;
    const std::weak_ptr<Cell> weak = cellPtr;
    if (!c.session) {
        c.session = std::make_unique<extensions::SchemeReplSession>();
        c.session->setHelperProgram(gambit ? gambitHelperProgram_ : helperProgram_);
        // The session belongs to the store, not to this controller, which may go away.
        connect(c.session.get(), &extensions::SchemeReplSession::ended,
                &SchemeReplEvents::instance(),
                [weak](const QString&, extensions::ReplPhase phase) {
                    if (const auto live = weak.lock()) {
                        appendTo(live, {entry(QStringLiteral("notice"), lostNotice(phase))});
                    }
                });
    }
    // Gambit cells load the init file; takes effect when the helper (re)starts.
    c.session->setInitPath(gambit ? extensions::gambitInitPath() : QString());
    if (!c.session->isStarted() && liveSessionCount() >= g_maxSessions) {
        appendTo(cellPtr, {entry(QStringLiteral("error"),
                              tr("Too many Scheme sessions are open (%1). Stop a session or "
                                 "close a page with a REPL cell, then run again.")
                                  .arg(g_maxSessions))});
        return false;
    }

    appendTo(cellPtr, {entry(QStringLiteral("input"), source)});
    setRunningOn(cellPtr, true);
    const int timeoutMs = gambit ? gambitTimeoutMs_ : timeoutMs_;
    const QString initPath = c.session->initPath();
    c.session->evaluateDetailed(source, timeoutMs,
                                [weak, timeoutMs, initPath](const extensions::ReplOutcome& outcome) {
        const auto live = weak.lock();
        if (!live) {
            return;
        }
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
                text = tr("Stopped: the Scheme helper did not start in time.");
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
    });
    return true;
#else
    Q_UNUSED(source);
    Q_UNUSED(language);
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

}  // namespace zinc::ui
