#pragma once

// REPL providers (plan/language-providers.md, milestone 1). A provider is an immutable
// descriptor of one language a REPL cell can run: a stable ID, the code-block fence that stores
// the cell, display strings (source text, translated by the UI layer), and how its session is
// configured. Zinc registers Biwa and Gambit here; milestone 2 adds providers from extension
// manifests by building more descriptors and handing a longer list to the same lookup functions.
//
// An external provider (milestone 2) comes from a package manifest's "contributes.repls" and
// runs an adapter process speaking the provider protocol (ProviderProtocol.hpp). Its fence is
// "zinc-repl:<packageId>/<providerId>" and its ID is "<packageId>/<providerId>".
//
// Everything below is a pure function of its arguments (the only I/O is the executable check in
// isProviderAvailable()), so the registry can be tested without a helper process.

#include "core/result.hpp"
#include "extensions/ExtensionManifest.hpp"
#include "extensions/ExtensionRuntime.hpp"
#include "extensions/PackageTrust.hpp"

#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <optional>
#include <variant>

namespace zinc::extensions {

// How a session finds its helper and which setup it gets.
enum class ReplInitPolicy { None, GambitInitFile };
// Which evaluation limit a provider's cells use.
enum class ReplTimeoutPolicy { Biwa, Gambit };

// What a built-in provider runs on: one of the two Scheme helpers.
struct BuiltinBackend {
    SchemeRuntimeKind runtime = SchemeRuntimeKind::Biwa;
    ReplInitPolicy init = ReplInitPolicy::None;
    ReplTimeoutPolicy timeout = ReplTimeoutPolicy::Biwa;
};

// What an external provider runs: the package's adapter for this platform.
struct ExternalBackend {
    QString packageId;
    QString providerId;   // local to the package
    QString packageDir;   // absolute; the adapter's working directory
    int protocol = 1;
    std::optional<ReplLaunchSpec> launch;  // this platform's entry; nullopt when it has none
    QString language;     // manifest "language", informational
    bool operator==(const ExternalBackend&) const = default;
};

using ReplBackend = std::variant<BuiltinBackend, ExternalBackend>;

struct ReplProvider {
    QString id;     // stable and unique: "biwa", "gambit", "org.example.python/python"
    QString fence;  // the persisted code-block language; never changes once released
    // Source (untranslated) display text. The UI layer translates them in the "SlashMenu" and
    // "ReplBlock" contexts (qsTranslate), so they stay literal here.
    QString label;
    QString description;
    QString keywords;
    QString badge;  // short runtime tag shown on the cell; empty for the default provider
    ReplBackend backend = BuiltinBackend{};

    bool isExternal() const { return std::holds_alternative<ExternalBackend>(backend); }
    const BuiltinBackend* builtin() const { return std::get_if<BuiltinBackend>(&backend); }
    const ExternalBackend* external() const { return std::get_if<ExternalBackend>(&backend); }
};

// The providers one package's manifest declares, for `platformKey` ("linux" ...; the launch is
// empty when the provider has no entry for it). Labels and descriptions are manifest data: not
// translated. Pure.
QVector<ReplProvider> externalReplProviders(const Manifest& manifest, const QString& packageDir,
                                            const QString& platformKey);

// Biwa ("zinc-repl", the legacy fence) then Gambit ("zinc-repl-gambit"). Order is menu order.
const QVector<ReplProvider>& builtinReplProviders();

// Exact fence match; nullopt for any other language (ordinary code blocks, unknown fences).
std::optional<ReplProvider> findReplProviderByFence(const QVector<ReplProvider>& providers,
                                                    const QString& fence);
std::optional<ReplProvider> findReplProviderById(const QVector<ReplProvider>& providers,
                                                 const QString& id);

// The provider a cell's session runs on: the one owning the fence, else Biwa (the legacy
// meaning of an unrecognised REPL language handed to run()).
ReplProvider replProviderOrDefault(const QVector<ReplProvider>& providers, const QString& fence);

// What the host knows right now; the inputs of the session factory.
// A launch ready for QProcess: absolute program, arguments, working directory.
struct ResolvedLaunch {
    QString program;
    QStringList arguments;
    QString workingDirectory;
};

struct ReplHostSettings {
    // Development and test override: every external provider counts as trusted without a
    // record (ZINC_REPL_TRUST_EXTERNAL=1). Never set it for real use.
    bool trustExternal = false;
    // Whether the user trusts this provider as installed and launched (PackageTrust.hpp). Unset
    // means nothing is trusted. Reads records and file hashes; starts nothing.
    std::function<TrustState(const ExternalBackend&, const ResolvedLaunch&)> externalTrust;
    // The interpreter the user chose for a provider whose command is a bare program name; empty
    // means look the command up on PATH.
    std::function<QString(const ExternalBackend&)> interpreterFor;
    int externalTimeoutMs = 30000;  // evaluation limit of external cells
    QString biwaHelper;
    QString gambitHelper;
    QString gambitInitPath;
    int biwaTimeoutMs = 10000;
    int gambitTimeoutMs = 0;  // 0 is unlimited
};

// The session factory's product: everything SchemeReplSession needs to start for a cell.
struct ReplSessionSpec {
    QString helperProgram;
    QString initPath;
    int timeoutMs = 0;
    // External providers: the resolved adapter launch (helperProgram is the program).
    bool external = false;
    QStringList arguments;
    QString workingDirectory;
    QString expectedProviderId;  // the manifest's provider ID; the adapter's hello must match
};

// Why a provider cannot run now. `code` is stable ("untrusted", "changed", "unverifiable",
// "no-adapter", "not-found", "interpreter-invalid", "missing-file", "not-executable",
// "helper-missing"); the UI turns it into text.
struct ProviderAvailability {
    bool available = false;
    QString code;    // empty when available
    QString detail;  // e.g. the interpreter name that was not found; diagnostics, not translated
};

// Resolves an adapter launch against its package folder: a package path must name an existing
// regular file inside `packageDir` after symlinks resolve (the command also executable); a bare
// command is looked up with `findOnPath` (default: PATH). Checks the filesystem, starts nothing.
using FindOnPath = std::function<QString(const QString& program)>;
Result<ResolvedLaunch, ProviderAvailability> resolveReplLaunch(const ReplLaunchSpec& launch,
                                                               const QString& packageDir,
                                                               const FindOnPath& findOnPath = {});

// The trust record's view of a resolved launch: the provider, its manifest launch, and the
// program a bare command resolved to (empty for a package-relative command).
LaunchIdentity launchIdentityOf(const ExternalBackend& backend, const ResolvedLaunch& resolved);

// The launch of an external provider as the host would start it now (the user's interpreter
// choice applied); the error says why it cannot be resolved.
Result<ResolvedLaunch, ProviderAvailability> resolveExternalLaunch(const ExternalBackend& backend,
                                                                   const ReplHostSettings& host);

// The spec for a session of `provider`. For an external one that cannot be resolved, the
// program is empty (check providerAvailability first).
ReplSessionSpec makeReplSessionSpec(const ReplProvider& provider, const ReplHostSettings& host);

// Whether the provider can run now, and why not. Built-ins: their helper exists and is
// executable. External: has an adapter for this platform, its launch resolves (the user's
// interpreter choice applied), and the user trusts it as installed. Starts no process.
ProviderAvailability providerAvailability(const ReplProvider& provider, const ReplHostSettings& host);
bool isProviderAvailable(const ReplProvider& provider, const ReplHostSettings& host);

}  // namespace zinc::extensions
