#pragma once

// Owns the GUI process's side of the application API (docs/application-api.md section 8a): the
// ownership claim of the storage instance and the local IPC server over the live service.
// Start it BEFORE the workspace is opened, attach the DataStore once it exists, shut it down when the
// event loop ends. Windows share this one host: every editor of every window is in the process-wide
// LiveDocumentRegistry, so there is one service per process.

#include <QObject>
#include <QString>

#include <memory>

#include "ui/application/ApiServer.hpp"
#include "ui/application/LiveDocumentRegistry.hpp"
#include "ui/application/OwnershipClaim.hpp"

namespace zinc::ui {

class DataStore;
class DataStoreServices;

class ApplicationApiHost : public QObject {
    Q_OBJECT

public:
    explicit ApplicationApiHost(QObject* parent = nullptr);
    ~ApplicationApiHost() override;

    // Takes the claim (waiting up to `claimTimeoutMs` for a headless command that holds it), then
    // listens. False (and `lastError`) when the API is not served; the GUI then runs without it and the
    // storage's own locks still apply. Idempotent.
    bool start(int claimTimeoutMs = 1500);
    // The store this process opens. Until set, requests answer workspace-unavailable ("starting").
    void attachStore(DataStore* store);
    // Closes the endpoint and releases the claim (queued requests answer workspace-unavailable).
    void shutdown();

    // Optional C++ override for pages.open (tests); in production Main.qml registers via LiveDocuments.
    void setOpenPageHandler(LiveDocumentRegistry::OpenPageHandler handler);

    [[nodiscard]] bool serving() const { return server_ && server_->isListening(); }
    [[nodiscard]] QString lastError() const { return lastError_; }
    [[nodiscard]] ApiServer* server() const { return server_.get(); }

private:
    std::unique_ptr<OwnershipClaim> claim_;
    std::unique_ptr<ApiServer> server_;
    std::unique_ptr<DataStoreServices> services_;
    DataStore* store_ = nullptr;
    QString lastError_;
};

} // namespace zinc::ui
