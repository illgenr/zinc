#pragma once

// The language services of this process (docs/language-service-protocol.md): one
// LanguageServiceHost per (package, service), shared by every editor and window. The manager
// decides whether a service may run at all (enabled and valid package, trusted exactly as
// installed, recovery mode off, Settings switch on), starts nothing until a query for a fence the
// service lists arrives, and retires services that stop being allowed (reconcile()).
//
// The catalog supplies what the manager cannot know (the registry's packages and trust records);
// it is pure data access and never starts a process.

#include "extensions/EditorAssist.hpp"
#include "extensions/LanguageServiceHost.hpp"
#include "extensions/LanguageServices.hpp"

#include <QHash>
#include <QObject>
#include <QVector>

#include <functional>
#include <memory>

namespace zinc::extensions {

// One service of an enabled, valid package as the registry sees it now.
struct ServiceCandidate {
    LanguageServiceDef def;
    TrustState trust = TrustState::Untrusted;
    QString trustKey;                       // key of the files and launch as they are now; empty if unknown
    std::optional<ResolvedLaunch> launch;   // resolved launch (interpreter applied); nullopt if it cannot
    QString launchProblem;                  // ProviderAvailability code when `launch` is empty
};

struct ServiceCatalog {
    // Services of enabled, valid packages, metadata only. `fresh` hashes the package files now
    // (before a launch); otherwise the hash of the last scan serves.
    std::function<QVector<ServiceCandidate>(bool fresh)> candidates;
    // Settings switch on and recovery mode off.
    std::function<bool()> allowed;
    // <AppLocalDataLocation>/extension-state (or the test override).
    QString stateRoot;
    // The Gambit pieces services may use (may be empty).
    std::function<ServiceEnvironment()> environment;
};

struct ServiceStatus {
    QString packageId;
    QString serviceId;
    QString state;       // "stopped", "starting", "running", "failed"
    QString error;       // why it last stopped abnormally; empty otherwise
    QString stderrTail;
    qint64 processId = 0;
    int startCount = 0;
};

class LanguageServiceManager : public QObject {
    Q_OBJECT
public:
    explicit LanguageServiceManager(ServiceCatalog catalog, QObject* parent = nullptr);
    ~LanguageServiceManager() override;

    void setTimings(const ServiceTimings& timings);
    ServiceTimings timings() const { return timings_; }

    // Whether some allowed service lists `fence` (no start; uses the catalog's cached view and the
    // failed state). `request.providerId` gives the fence.
    bool handles(const AssistRequest& request) const;
    // Asks every allowed service that lists the request's fence, starting those that are not
    // running (after a fresh trust check), and calls `done` once with the combined result
    // (unavailable when none answered).
    void query(const AssistRequest& request, AssistKind kind, std::function<void(AssistResult)> done);
    // The cell `blockId` of `ownerKey` is gone.
    void closeDoc(const QString& ownerKey, const QString& blockId);

    // Re-reads the catalog: stops every service that is no longer allowed or whose package files or
    // launch changed, and forgets the failed state of services that left or changed.
    void reconcile();
    // Graceful stop of everything (app quit); services restart lazily.
    void shutdownAll();
    // Clears a failed service (retry) and stops it, so the next query starts fresh.
    void retry(const QString& packageId, const QString& serviceId);

    // Status of one service, whether or not it ever ran. Empty ids when unknown.
    ServiceStatus status(const QString& packageId, const QString& serviceId) const;
    // Services whose process is alive (starting or running).
    int aliveCount() const;
    // The assist source (priority 200) that routes queries here; register it with the controller.
    std::shared_ptr<AssistSource> assistSource();

signals:
    void statusChanged();

private:
    struct Entry {
        std::shared_ptr<LanguageServiceHost> host;
        QString trustKey;  // of the launch the host was created with
    };

    QVector<ServiceCandidate> cached() const;
    // The host for `candidate`, created (not started) when missing; null when it must not run.
    LanguageServiceHost* hostFor(const ServiceCandidate& candidate);
    static bool runnable(const ServiceCandidate& c);
    void retire(const std::shared_ptr<LanguageServiceHost>& host);

    ServiceCatalog catalog_;
    ServiceTimings timings_;
    mutable QVector<ServiceCandidate> cache_;
    mutable bool cacheValid_ = false;
    QHash<QString, Entry> hosts_;  // by LanguageServiceDef::key()
    QVector<std::shared_ptr<LanguageServiceHost>> retired_;  // shutting down
    std::shared_ptr<AssistSource> source_;
};

}  // namespace zinc::extensions
