#include "extensions/ReplProviders.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include <algorithm>

namespace zinc::extensions {

namespace {

QVector<ReplProvider> makeBuiltins() {
    return {
        ReplProvider{
            QStringLiteral("biwa"),       // i18n-ignore: provider id
            replLanguageFor(SchemeRuntimeKind::Biwa),
            QStringLiteral(QT_TRANSLATE_NOOP("SlashMenu", "Scheme REPL")),
            QStringLiteral(QT_TRANSLATE_NOOP("SlashMenu", "Run Scheme code and see the results")),
            QStringLiteral(QT_TRANSLATE_NOOP("SlashMenuKeywords", "scheme lisp eval interpreter")),
            QString(),
            BuiltinBackend{SchemeRuntimeKind::Biwa, ReplInitPolicy::None, ReplTimeoutPolicy::Biwa},
        },
        ReplProvider{
            QStringLiteral("gambit"),     // i18n-ignore: provider id
            replLanguageFor(SchemeRuntimeKind::Gambit),
            QStringLiteral(QT_TRANSLATE_NOOP("SlashMenu", "Scheme REPL (Gambit)")),
            QStringLiteral(QT_TRANSLATE_NOOP("SlashMenu",
                                             "Run Scheme code on the experimental Gambit runtime")),
            QStringLiteral(QT_TRANSLATE_NOOP("SlashMenuKeywords", "scheme lisp gambit experimental")),
            QStringLiteral(QT_TRANSLATE_NOOP("ReplBlock", "Gambit")),
            BuiltinBackend{SchemeRuntimeKind::Gambit, ReplInitPolicy::GambitInitFile,
                           ReplTimeoutPolicy::Gambit},
        },
    };
}

}  // namespace

const QVector<ReplProvider>& builtinReplProviders() {
    static const QVector<ReplProvider> providers = makeBuiltins();
    return providers;
}

std::optional<ReplProvider> findReplProviderByFence(const QVector<ReplProvider>& providers,
                                                    const QString& fence) {
    const auto it = std::find_if(providers.cbegin(), providers.cend(),
                                 [&](const ReplProvider& p) { return p.fence == fence; });
    return it == providers.cend() ? std::nullopt : std::optional<ReplProvider>(*it);
}

std::optional<ReplProvider> findReplProviderById(const QVector<ReplProvider>& providers,
                                                 const QString& id) {
    const auto it = std::find_if(providers.cbegin(), providers.cend(),
                                 [&](const ReplProvider& p) { return p.id == id; });
    return it == providers.cend() ? std::nullopt : std::optional<ReplProvider>(*it);
}

ReplProvider replProviderOrDefault(const QVector<ReplProvider>& providers, const QString& fence) {
    if (const auto found = findReplProviderByFence(providers, fence)) {
        return *found;
    }
    return providers.isEmpty() ? builtinReplProviders().first() : providers.first();
}

QVector<ReplProvider> externalReplProviders(const Manifest& manifest, const QString& packageDir,
                                            const QString& platformKey) {
    QVector<ReplProvider> out;
    for (const ReplContribution& repl : manifest.contributes.repls) {
        ExternalBackend backend;
        backend.packageId = manifest.id;
        backend.providerId = repl.id;
        backend.packageDir = packageDir;
        backend.protocol = repl.protocol;
        backend.language = repl.language;
        if (repl.entry.contains(platformKey)) {
            backend.launch = repl.entry.value(platformKey);
        }
        out.append(ReplProvider{
            qualifiedReplId(manifest.id, repl.id),
            externalReplFence(manifest.id, repl.id),
            repl.label,
            repl.description,
            repl.language,
            repl.label,
            backend,
        });
    }
    return out;
}

namespace {

Result<QString, ProviderAvailability> insidePackage(const QString& packageDir, const QString& relative,
                                                    bool needExecutable) {
    using R = Result<QString, ProviderAvailability>;
    const QString root = QFileInfo(packageDir).canonicalFilePath();
    const QFileInfo info(QDir(packageDir).filePath(relative));
    const QString real = info.canonicalFilePath();  // empty when it does not exist
    if (root.isEmpty() || real.isEmpty() || !info.isFile()) {
        return R::err(ProviderAvailability{false, QStringLiteral("missing-file"), relative});
    }
    if (!real.startsWith(root + QLatin1Char('/'))) {
        return R::err(ProviderAvailability{false, QStringLiteral("missing-file"), relative});
    }
    if (needExecutable && !QFileInfo(real).isExecutable()) {
        return R::err(ProviderAvailability{false, QStringLiteral("not-executable"), relative});
    }
    return R::ok(real);
}

}  // namespace

Result<ResolvedLaunch, ProviderAvailability> resolveReplLaunch(const ReplLaunchSpec& launch,
                                                               const QString& packageDir,
                                                               const FindOnPath& findOnPath) {
    using R = Result<ResolvedLaunch, ProviderAvailability>;
    ResolvedLaunch out;
    out.workingDirectory = packageDir;
    if (isPackageRelativeCommand(launch.command)) {
        auto program = insidePackage(packageDir, normalizedPackagePath(launch.command), true);
        if (program.is_err()) {
            return R::err(program.unwrap_err());
        }
        out.program = std::move(program).unwrap();
    } else {
        out.program = findOnPath ? findOnPath(launch.command)
                                 : QStandardPaths::findExecutable(launch.command);
        if (out.program.isEmpty()) {
            return R::err(ProviderAvailability{false, QStringLiteral("not-found"), launch.command});
        }
    }
    for (const QString& arg : launch.args) {
        if (isLiteralReplFlag(arg)) {
            out.arguments.append(arg);
            continue;
        }
        auto path = insidePackage(packageDir, arg, false);
        if (path.is_err()) {
            return R::err(path.unwrap_err());
        }
        out.arguments.append(std::move(path).unwrap());
    }
    return R::ok(std::move(out));
}

namespace {

// PATH lookup, except that a provider whose command is a bare program uses the interpreter the
// user chose for it.
FindOnPath findOnPathFor(const ExternalBackend& backend, const ReplHostSettings& host) {
    const QString chosen = host.interpreterFor ? host.interpreterFor(backend) : QString();
    if (chosen.isEmpty()) {
        return {};  // resolveReplLaunch's default: PATH
    }
    return [chosen](const QString&) { return isUsableInterpreter(chosen) ? chosen : QString(); };
}

}  // namespace

LaunchIdentity launchIdentityOf(const ExternalBackend& backend, const ResolvedLaunch& resolved) {
    LaunchIdentity id;
    id.providerId = backend.providerId;
    if (backend.launch) {
        id.command = backend.launch->command;
        id.args = backend.launch->args;
        if (!isPackageRelativeCommand(backend.launch->command)) {
            id.interpreter = resolved.program;
        }
    }
    return id;
}

Result<ResolvedLaunch, ProviderAvailability> resolveExternalLaunch(const ExternalBackend& backend,
                                                                   const ReplHostSettings& host) {
    using R = Result<ResolvedLaunch, ProviderAvailability>;
    if (!backend.launch) {
        return R::err(ProviderAvailability{false, QStringLiteral("no-adapter"), {}});
    }
    auto resolved = resolveReplLaunch(*backend.launch, backend.packageDir, findOnPathFor(backend, host));
    if (resolved.is_err() && resolved.unwrap_err().code == QLatin1String("not-found")) {
        const QString chosen = host.interpreterFor ? host.interpreterFor(backend) : QString();
        if (!chosen.isEmpty()) {
            return R::err(ProviderAvailability{false, QStringLiteral("interpreter-invalid"), chosen});
        }
    }
    return resolved;
}

ReplSessionSpec makeReplSessionSpec(const ReplProvider& provider, const ReplHostSettings& host) {
    if (const ExternalBackend* external = provider.external()) {
        ReplSessionSpec spec;
        spec.external = true;
        spec.timeoutMs = host.externalTimeoutMs;
        spec.expectedProviderId = external->providerId;
        spec.workingDirectory = external->packageDir;
        if (auto resolved = resolveExternalLaunch(*external, host); resolved.is_ok()) {
            const ResolvedLaunch launch = std::move(resolved).unwrap();
            spec.helperProgram = launch.program;
            spec.arguments = launch.arguments;
        }
        return spec;
    }
    const BuiltinBackend builtin = provider.builtin() ? *provider.builtin() : BuiltinBackend{};
    return ReplSessionSpec{
        builtin.runtime == SchemeRuntimeKind::Gambit ? host.gambitHelper : host.biwaHelper,
        builtin.init == ReplInitPolicy::GambitInitFile ? host.gambitInitPath : QString(),
        builtin.timeout == ReplTimeoutPolicy::Gambit ? host.gambitTimeoutMs : host.biwaTimeoutMs,
    };
}

ProviderAvailability providerAvailability(const ReplProvider& provider, const ReplHostSettings& host) {
    if (const ExternalBackend* external = provider.external()) {
        auto resolved = resolveExternalLaunch(*external, host);
        if (resolved.is_err()) {
            return resolved.unwrap_err();
        }
        if (host.trustExternal) {
            return {true, {}, {}};
        }
        const TrustState state = host.externalTrust ? host.externalTrust(*external, resolved.unwrap())
                                                    : TrustState::Untrusted;
        switch (state) {
        case TrustState::Trusted:
            return {true, {}, {}};
        case TrustState::Changed:
            return {false, QStringLiteral("changed"), {}};
        case TrustState::Unverifiable:
            return {false, QStringLiteral("unverifiable"), {}};
        case TrustState::Untrusted:
            break;
        }
        return {false, QStringLiteral("untrusted"), {}};
    }
    const bool ok = QFileInfo(makeReplSessionSpec(provider, host).helperProgram).isExecutable();
    return ok ? ProviderAvailability{true, {}, {}}
              : ProviderAvailability{false, QStringLiteral("helper-missing"), {}};
}

bool isProviderAvailable(const ReplProvider& provider, const ReplHostSettings& host) {
    return providerAvailability(provider, host).available;
}

}  // namespace zinc::extensions
