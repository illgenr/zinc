#include "ui/application/OwnershipClaim.hpp"

#include <QFile>
#include <QLockFile>

namespace zinc::ui {

OwnershipClaim::OwnershipClaim(std::unique_ptr<QLockFile> lock) : lock_(std::move(lock)) {}
OwnershipClaim::~OwnershipClaim() = default;

std::unique_ptr<OwnershipClaim> OwnershipClaim::acquire(const QString& lockPath, int timeoutMs) {
    auto lock = std::make_unique<QLockFile>(lockPath);
    lock->setStaleLockTime(0);  // only a dead owner makes the claim stale, never elapsed time
    if (!lock->tryLock(timeoutMs)) return nullptr;
    // The folder is private already; the lock file (which holds a pid and a host name) is too.
    QFile::setPermissions(lockPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return std::unique_ptr<OwnershipClaim>(new OwnershipClaim(std::move(lock)));
}

} // namespace zinc::ui
