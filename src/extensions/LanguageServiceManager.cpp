#include "extensions/LanguageServiceManager.hpp"

#include <QPointer>
#include <QTimer>

namespace zinc::extensions {

namespace {

constexpr auto kSourceId = "language-service";  // i18n-ignore: source id

class ServiceAssistSource final : public AssistSource {
public:
    explicit ServiceAssistSource(LanguageServiceManager* manager) : manager_(manager) {}
    QString id() const override { return QString::fromLatin1(kSourceId); }
    int priority() const override { return kAssistPriorityService; }
    bool handles(const AssistRequest& request) const override {
        return manager_ && manager_->handles(request);
    }
    void complete(const AssistRequest& request, std::function<void(AssistResult)> done) override {
        ask(request, AssistKind::Complete, std::move(done));
    }
    void hover(const AssistRequest& request, std::function<void(AssistResult)> done) override {
        ask(request, AssistKind::Hover, std::move(done));
    }
    // Queries of other cells share this source and are replaced per cell by the service host; a
    // cancelled query's reply is dropped by the controller's ticket check.
    void cancel() override {}

private:
    void ask(const AssistRequest& request, AssistKind kind, std::function<void(AssistResult)> done) {
        if (!manager_) {
            done(AssistResult{id(), priority(), {}, std::nullopt, false});
            return;
        }
        manager_->query(request, kind, std::move(done));
    }
    QPointer<LanguageServiceManager> manager_;
};

}  // namespace

LanguageServiceManager::LanguageServiceManager(ServiceCatalog catalog, QObject* parent)
    : QObject(parent), catalog_(std::move(catalog)) {
    source_ = std::make_shared<ServiceAssistSource>(this);
}

LanguageServiceManager::~LanguageServiceManager() {
    source_.reset();
}

std::shared_ptr<AssistSource> LanguageServiceManager::assistSource() {
    return source_;
}

void LanguageServiceManager::setTimings(const ServiceTimings& timings) {
    timings_ = timings;
}

QVector<ServiceCandidate> LanguageServiceManager::cached() const {
    if (!cacheValid_) {
        cache_ = catalog_.candidates ? catalog_.candidates(false) : QVector<ServiceCandidate>();
        cacheValid_ = true;
    }
    return cache_;
}

bool LanguageServiceManager::runnable(const ServiceCandidate& c) {
    return c.trust == TrustState::Trusted && c.launch.has_value();
}

bool LanguageServiceManager::handles(const AssistRequest& request) const {
    if (catalog_.allowed && !catalog_.allowed()) {
        return false;
    }
    const QString fence = fenceOfProviderId(request.providerId);
    for (const ServiceCandidate& c : cached()) {
        if (!c.def.fences.contains(fence) || !runnable(c)) {
            continue;
        }
        const auto it = hosts_.constFind(c.def.key());
        if (it != hosts_.cend() && it->host->state() == LanguageServiceHost::State::Failed) {
            continue;
        }
        return true;
    }
    return false;
}

LanguageServiceHost* LanguageServiceManager::hostFor(const ServiceCandidate& candidate) {
    const QString key = candidate.def.key();
    auto it = hosts_.find(key);
    if (it != hosts_.end()) {
        return it->host.get();
    }
    // Starting: trust must hold for the files as they are right now.
    if (!catalog_.candidates) {
        return nullptr;
    }
    const QVector<ServiceCandidate> fresh = catalog_.candidates(true);
    const auto match = std::find_if(fresh.cbegin(), fresh.cend(),
                                    [&](const ServiceCandidate& c) { return c.def.key() == key; });
    if (match == fresh.cend() || !runnable(*match)) {
        return nullptr;
    }
    const QString stateDir = ensureServiceStateDir(catalog_.stateRoot, match->def.packageId, match->def.serviceId);
    ServiceEnvironment env = catalog_.environment ? catalog_.environment() : ServiceEnvironment();
    env.stateDir = stateDir;
    ServiceLaunch launch;
    launch.program = match->launch->program;
    launch.arguments = match->launch->arguments;
    launch.workingDirectory = match->def.packageDir;
    launch.environment = serviceProcessEnvironment(QProcessEnvironment::systemEnvironment(), env);
    launch.serviceId = match->def.serviceId;
    Entry entry;
    entry.host = std::make_shared<LanguageServiceHost>(std::move(launch), timings_);
    entry.trustKey = match->trustKey;
    connect(entry.host.get(), &LanguageServiceHost::stateChanged, this, &LanguageServiceManager::statusChanged);
    LanguageServiceHost* host = entry.host.get();
    hosts_.insert(key, std::move(entry));
    return host;
}

void LanguageServiceManager::query(const AssistRequest& request, AssistKind kind,
                                   std::function<void(AssistResult)> done) {
    const AssistResult none{QString::fromLatin1(kSourceId), kAssistPriorityService, {}, std::nullopt, false};
    if (catalog_.allowed && !catalog_.allowed()) {
        done(none);
        return;
    }
    struct Gather {
        int remaining = 0;
        QList<AssistResult> results;
        std::function<void(AssistResult)> done;
        bool sealed = false;
    };
    auto gather = std::make_shared<Gather>();
    gather->done = std::move(done);
    const auto finishIfDone = [gather, none] {
        if (gather->remaining > 0 || !gather->sealed || !gather->done) {
            return;
        }
        AssistResult out = none;
        QList<AssistResult> available;
        for (const AssistResult& r : std::as_const(gather->results)) {
            if (r.available) {
                available.append(r);
            }
        }
        if (!available.isEmpty()) {
            out.available = true;
            out.items = mergeCompletions(available);
            out.hover = pickHover(available);
        }
        const auto done = std::move(gather->done);
        gather->done = nullptr;
        done(std::move(out));
    };

    const QString fence = fenceOfProviderId(request.providerId);
    // Copy: starting a host may refresh nothing here, but callbacks can reach reconcile().
    const QVector<ServiceCandidate> candidates = cached();
    for (const ServiceCandidate& c : candidates) {
        if (!c.def.fences.contains(fence) || !runnable(c)) {
            continue;
        }
        LanguageServiceHost* host = hostFor(c);
        if (!host || host->state() == LanguageServiceHost::State::Failed) {
            continue;
        }
        ++gather->remaining;
        host->query(request, kind, QStringLiteral("language-service:") + c.def.key(), kAssistPriorityService,
                    [gather, finishIfDone](AssistResult result) {
                        --gather->remaining;
                        gather->results.append(std::move(result));
                        finishIfDone();
                    });
    }
    gather->sealed = true;
    finishIfDone();
    emit statusChanged();
}

void LanguageServiceManager::closeDoc(const QString& ownerKey, const QString& blockId) {
    if (hosts_.isEmpty()) {
        return;
    }
    const QString doc = serviceDocId(ownerKey, blockId);
    for (auto it = hosts_.begin(); it != hosts_.end(); ++it) {
        it->host->closeDoc(doc);
    }
}

void LanguageServiceManager::reconcile() {
    cacheValid_ = false;
    const bool allowed = !catalog_.allowed || catalog_.allowed();
    const QVector<ServiceCandidate> now = cached();
    for (auto it = hosts_.begin(); it != hosts_.end();) {
        const auto match = std::find_if(now.cbegin(), now.cend(),
                                        [&](const ServiceCandidate& c) { return c.def.key() == it.key(); });
        const bool keep = allowed && match != now.cend() && runnable(*match) && match->trustKey == it->trustKey;
        if (keep) {
            ++it;
            continue;
        }
        // Gone, untrusted, changed, or switched off: stop it. Its failed state goes with it, so a
        // re-enabled or re-trusted package starts clean.
        retire(it->host);
        it = hosts_.erase(it);
    }
    emit statusChanged();
}

void LanguageServiceManager::retire(const std::shared_ptr<LanguageServiceHost>& host) {
    // The host stays alive while its process is asked to shut down (the shutdown frame, the grace
    // period, the group teardown); destroying it now would cut that short.
    host->shutdown();
    retired_.append(host);
    QTimer::singleShot(timings_.shutdownGraceMs * 3 + 500, this, [this, host] { retired_.removeOne(host); });
}

void LanguageServiceManager::shutdownAll() {
    for (auto it = hosts_.begin(); it != hosts_.end(); ++it) {
        it->host->shutdown();
    }
    emit statusChanged();
}

void LanguageServiceManager::retry(const QString& packageId, const QString& serviceId) {
    const auto it = hosts_.find(packageId + QLatin1Char('/') + serviceId);
    if (it == hosts_.end()) {
        return;
    }
    it->host->shutdown();
    it->host->resetFailure();
    emit statusChanged();
}

ServiceStatus LanguageServiceManager::status(const QString& packageId, const QString& serviceId) const {
    ServiceStatus out;
    out.packageId = packageId;
    out.serviceId = serviceId;
    out.state = QStringLiteral("stopped");
    const auto it = hosts_.constFind(packageId + QLatin1Char('/') + serviceId);
    if (it == hosts_.cend()) {
        return out;
    }
    const LanguageServiceHost& host = *it->host;
    switch (host.state()) {
    case LanguageServiceHost::State::Stopped: break;
    case LanguageServiceHost::State::Starting: out.state = QStringLiteral("starting"); break;
    case LanguageServiceHost::State::Running: out.state = QStringLiteral("running"); break;
    case LanguageServiceHost::State::Failed: out.state = QStringLiteral("failed"); break;
    }
    out.error = host.lastError();
    out.stderrTail = host.stderrTail();
    out.processId = host.processId();
    out.startCount = host.startCount();
    return out;
}

int LanguageServiceManager::aliveCount() const {
    int count = 0;
    for (auto it = hosts_.cbegin(); it != hosts_.cend(); ++it) {
        count += it->host->isAlive() ? 1 : 0;
    }
    return count;
}

}  // namespace zinc::extensions
