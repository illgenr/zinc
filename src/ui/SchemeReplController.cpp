#include "ui/SchemeReplController.hpp"

#include <QFileInfo>
#include <QSet>
#include <QVariantMap>

#include <algorithm>

#if defined(ZINC_HAS_EXTENSIONS)
#include "extensions/ExtensionHostClient.hpp"
#include "extensions/SchemeReplSession.hpp"
#endif

namespace zinc::ui {

namespace {

constexpr int kDefaultTimeoutMs = 10000;
constexpr int kMaxTimeoutMs = 60000;
constexpr qsizetype kMaxTranscriptEntries = 500;
constexpr qsizetype kMaxTranscriptChars = 256 * 1024;

int g_maxSessions = 4;

QSet<SchemeReplController*>& controllers() {
    static QSet<SchemeReplController*> all;
    return all;
}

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

}  // namespace

struct SchemeReplController::Cell {
    QString id;  // current ID; renameCell() changes it, so callbacks read it from here
    QVariantList transcript;
    bool running = false;
#if defined(ZINC_HAS_EXTENSIONS)
    std::unique_ptr<extensions::SchemeReplSession> session;
#endif
};

SchemeReplController::SchemeReplController(QObject* parent)
    : QObject(parent), timeoutMs_(kDefaultTimeoutMs) {
#if defined(ZINC_HAS_EXTENSIONS)
    helperProgram_ = extensions::ExtensionHostClient::defaultHelperProgram();
#endif
    controllers().insert(this);
}

SchemeReplController::~SchemeReplController() {
    controllers().remove(this);
    // Sessions kill their helpers without calling back.
    cells_.clear();
}

bool SchemeReplController::available() const {
#if defined(ZINC_HAS_EXTENSIONS)
    return QFileInfo(helperProgram_).isExecutable();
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

int SchemeReplController::maxSessions() {
    return g_maxSessions;
}

void SchemeReplController::setMaxSessions(int count) {
    g_maxSessions = std::max(1, count);
}

int SchemeReplController::liveSessionCount() {
    int count = 0;
    for (const SchemeReplController* controller : std::as_const(controllers())) {
        for (const auto& c : controller->cells_) {
#if defined(ZINC_HAS_EXTENSIONS)
            if (c->session && c->session->isStarted()) {
                ++count;
            }
#else
            Q_UNUSED(c);
#endif
        }
    }
    return count;
}

SchemeReplController::Cell& SchemeReplController::cell(const QString& cellId) {
    auto it = cells_.find(cellId);
    if (it == cells_.end()) {
        it = cells_.insert(cellId, std::make_shared<Cell>());
        (*it)->id = cellId;
    }
    return **it;
}

void SchemeReplController::append(const QString& cellId, const QVariantList& entries) {
    if (entries.isEmpty()) {
        return;
    }
    Cell& c = cell(cellId);
    c.transcript = capped(std::move(c.transcript), entries);
    emit transcriptChanged(cellId);
}

void SchemeReplController::setRunning(const QString& cellId, bool running) {
    auto it = cells_.find(cellId);
    if (it == cells_.end() || (*it)->running == running) {
        return;
    }
    (*it)->running = running;
    emit runningChanged(cellId, running);
}

bool SchemeReplController::run(const QString& cellId, const QString& source) {
    if (cellId.isEmpty()) {
        return false;
    }
#if defined(ZINC_HAS_EXTENSIONS)
    if (!available()) {
        append(cellId, {entry(QStringLiteral("error"),
                              tr("Scheme is not available: the zinc-extension-host helper is "
                                 "missing."))});
        return false;
    }
    Cell& c = cell(cellId);
    if (c.running) {
        return false;
    }
    const std::weak_ptr<Cell> weak = cells_.value(cellId);
    if (!c.session) {
        c.session = std::make_unique<extensions::SchemeReplSession>();
        c.session->setHelperProgram(helperProgram_);
        connect(c.session.get(), &extensions::SchemeReplSession::ended, this,
                [this, weak](const QString&) {
                    if (const auto live = weak.lock()) {
                        append(live->id,
                               {entry(QStringLiteral("notice"),
                                      tr("Session ended. Definitions from earlier runs are "
                                         "gone; the next run starts fresh."))});
                    }
                });
    }
    if (!c.session->isStarted() && liveSessionCount() >= g_maxSessions) {
        append(cellId, {entry(QStringLiteral("error"),
                              tr("Too many Scheme sessions are open (%1). Stop a session or "
                                 "close a page with a REPL cell, then run again.")
                                  .arg(g_maxSessions))});
        return false;
    }

    append(cellId, {entry(QStringLiteral("input"), source)});
    setRunning(cellId, true);
    const int timeoutMs = timeoutMs_;
    QPointer<SchemeReplController> self(this);
    c.session->evaluate(source, timeoutMs, [self, weak, timeoutMs](
                                               const extensions::ReplReply& reply) {
        const auto live = weak.lock();
        if (!self || !live) {
            return;
        }
        const QString cellId = live->id;
        QVariantList entries;
        if (!reply.output.isEmpty()) {
            entries.append(entry(QStringLiteral("output"), reply.output));
        }
        if (reply.value) {
            entries.append(entry(QStringLiteral("value"), *reply.value));
        }
        if (reply.error) {
            const auto& e = *reply.error;
            QString text;
            if (e.code == extensions::codes::kTimeout) {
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
        self->setRunning(cellId, false);
        self->append(cellId, entries);
    });
    return true;
#else
    Q_UNUSED(source);
    return false;
#endif
}

void SchemeReplController::stop(const QString& cellId) {
#if defined(ZINC_HAS_EXTENSIONS)
    const auto it = cells_.find(cellId);
    if (it != cells_.end() && (*it)->session) {
        (*it)->session->stop();
    }
#else
    Q_UNUSED(cellId);
#endif
}

bool SchemeReplController::isRunning(const QString& cellId) const {
    const auto it = cells_.find(cellId);
    return it != cells_.end() && (*it)->running;
}

bool SchemeReplController::hasSession(const QString& cellId) const {
#if defined(ZINC_HAS_EXTENSIONS)
    const auto it = cells_.find(cellId);
    return it != cells_.end() && (*it)->session && (*it)->session->isStarted();
#else
    Q_UNUSED(cellId);
    return false;
#endif
}

QVariantList SchemeReplController::transcript(const QString& cellId) const {
    const auto it = cells_.find(cellId);
    return it == cells_.end() ? QVariantList{} : (*it)->transcript;
}

void SchemeReplController::clearTranscript(const QString& cellId) {
    const auto it = cells_.find(cellId);
    if (it == cells_.end() || (*it)->transcript.isEmpty()) {
        return;
    }
    (*it)->transcript.clear();
    emit transcriptChanged(cellId);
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
    if (from == to || to.isEmpty() || !cells_.contains(from) || cells_.contains(to)) {
        return false;
    }
    cells_.insert(to, cells_.take(from));
    cells_.value(to)->id = to;
    if (cells_.value(to)->running) {
        emit runningChanged(from, false);
        emit runningChanged(to, true);
    }
    emit transcriptChanged(from);
    emit transcriptChanged(to);
    return true;
}

void SchemeReplController::release(const QString& cellId) {
    const auto c = cells_.take(cellId);
    if (!c) {
        return;
    }
    // Destroying the session kills its helper without calling back.
    const bool wasRunning = c->running;
    if (wasRunning) {
        emit runningChanged(cellId, false);
    }
    if (!c->transcript.isEmpty()) {
        emit transcriptChanged(cellId);
    }
}

void SchemeReplController::retainOnly(const QStringList& cellIds) {
    const QSet<QString> keep(cellIds.cbegin(), cellIds.cend());
    const QStringList all = cells_.keys();
    for (const QString& id : all) {
        if (!keep.contains(id)) {
            release(id);
        }
    }
}

void SchemeReplController::releaseAll() {
    retainOnly({});
}

}  // namespace zinc::ui
