#pragma once

// The ownership claim of one storage instance (docs/application-api.md section 8a). Whoever holds the
// claim is the only process allowed to open the storage for writing: a running GUI holds it for its
// whole life; a headless command (`zinc api`, the legacy CLI) holds it while it works. Both take it
// BEFORE they open the store, so a GUI start and a headless mutation cannot both become the writer.
// The claim is an advisory file lock (QLockFile): released by the OS when the holder dies, because a
// lock whose process is gone is detected as stale.

#include <QString>

#include <memory>

class QLockFile;

namespace zinc::ui {

class OwnershipClaim {
public:
    // Waits up to `timeoutMs` (0: try once). Null when another live process holds the claim.
    [[nodiscard]] static std::unique_ptr<OwnershipClaim> acquire(const QString& lockPath, int timeoutMs);
    ~OwnershipClaim();
    OwnershipClaim(const OwnershipClaim&) = delete;
    OwnershipClaim& operator=(const OwnershipClaim&) = delete;

private:
    explicit OwnershipClaim(std::unique_ptr<QLockFile> lock);
    std::unique_ptr<QLockFile> lock_;
};

} // namespace zinc::ui
