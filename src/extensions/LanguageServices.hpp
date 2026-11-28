#pragma once

// Language services (docs/language-service-protocol.md): descriptors built from manifests, how a
// service is launched, and how its trust is keyed. Pure functions of their arguments; nothing here
// starts a process.
//
// A service shares the package's id namespace with its repls and reuses their launch rules and the
// trust mechanism (PackageTrust.hpp). Its trust record and interpreter choice are stored under the
// provider ID "service:<serviceId>" ("service:" cannot clash with a repl ID, which has no colon),
// and its trust key is trustKey(packageId, contentHash, {"service:<id>", command, args,
// interpreter}).

#include "core/result.hpp"
#include "extensions/ExtensionManifest.hpp"
#include "extensions/PackageTrust.hpp"
#include "extensions/ReplProviders.hpp"

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

namespace zinc::extensions {

struct LanguageServiceDef {
    QString packageId;
    QString serviceId;    // local to the package
    QString label;
    QString description;
    QStringList fences;
    QString packageDir;   // absolute; the service's working directory
    int protocol = 1;
    std::optional<ReplLaunchSpec> launch;  // this platform's entry; nullopt when it has none

    // "<packageId>/<serviceId>", unique across packages.
    QString key() const { return packageId + QLatin1Char('/') + serviceId; }
    bool operator==(const LanguageServiceDef&) const = default;
};

// The ID under which trust records and interpreter choices of a service are stored.
QString serviceRecordId(const QString& serviceId);

// The services `manifest` declares, for `platformKey`. Pure.
QVector<LanguageServiceDef> languageServicesOf(const Manifest& manifest, const QString& packageDir,
                                               const QString& platformKey);

// The launch of a service as the host would start it now. `interpreter` is the program the user
// chose for a bare command (empty: look it up on PATH with `findOnPath`, default QStandardPaths).
Result<ResolvedLaunch, ProviderAvailability> resolveServiceLaunch(const LanguageServiceDef& def,
                                                                  const QString& interpreter,
                                                                  const FindOnPath& findOnPath = {});

LaunchIdentity serviceLaunchIdentity(const LanguageServiceDef& def, const ResolvedLaunch& resolved);
QString serviceTrustKey(const LanguageServiceDef& def, const QString& contentHash,
                        const ResolvedLaunch& resolved);

// What Zinc tells a service about the machine (all optional except the state folder).
struct ServiceEnvironment {
    QString gambitGsi;    // ZINC_GAMBIT_GSI: Zinc's bundled gsi; unset when empty
    QString gambitDir;    // ZINC_GAMBIT_DIR: Zinc's Gambit library folder; unset when empty
    QString stateDir;     // ZINC_SERVICE_STATE_DIR: this service's device-local folder
};

// `base` plus ZINC_GAMBIT_GSI, ZINC_GAMBIT_DIR, ZINC_SERVICE_STATE_DIR and ZINC_SERVICE_PROTOCOL=1.
// Unset values are removed from the result (a service never sees a stale one).
QProcessEnvironment serviceProcessEnvironment(const QProcessEnvironment& base, const ServiceEnvironment& env);

// "<root>/<packageId>/<serviceId>": the device-local state folder of a service, outside the
// package folder so writing there never changes the package's content hash.
QString serviceStateDir(const QString& stateRoot, const QString& packageId, const QString& serviceId);
// Creates it (and parents). The path, or "" when it cannot be created.
QString ensureServiceStateDir(const QString& stateRoot, const QString& packageId, const QString& serviceId);
// Deletes "<root>/<packageId>" (the package was removed).
void removeServiceState(const QString& stateRoot, const QString& packageId);

}  // namespace zinc::extensions
