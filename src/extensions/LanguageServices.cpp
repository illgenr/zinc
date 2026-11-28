#include "extensions/LanguageServices.hpp"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace zinc::extensions {

QString serviceRecordId(const QString& serviceId) {
    return QStringLiteral("service:") + serviceId;
}

QVector<LanguageServiceDef> languageServicesOf(const Manifest& manifest, const QString& packageDir,
                                               const QString& platformKey) {
    QVector<LanguageServiceDef> out;
    for (const LanguageServiceContribution& service : manifest.contributes.languageServices) {
        LanguageServiceDef def;
        def.packageId = manifest.id;
        def.serviceId = service.id;
        def.label = service.label;
        def.description = service.description;
        def.fences = service.fences;
        def.packageDir = packageDir;
        def.protocol = service.protocol;
        if (service.entry.contains(platformKey)) {
            def.launch = service.entry.value(platformKey);
        }
        out.append(def);
    }
    return out;
}

Result<ResolvedLaunch, ProviderAvailability> resolveServiceLaunch(const LanguageServiceDef& def,
                                                                  const QString& interpreter,
                                                                  const FindOnPath& findOnPath) {
    using R = Result<ResolvedLaunch, ProviderAvailability>;
    if (!def.launch) {
        return R::err(ProviderAvailability{false, QStringLiteral("no-adapter"), {}});
    }
    FindOnPath find = findOnPath;
    if (!interpreter.isEmpty()) {
        find = [interpreter](const QString&) { return isUsableInterpreter(interpreter) ? interpreter : QString(); };
    }
    auto resolved = resolveReplLaunch(*def.launch, def.packageDir, find);
    if (resolved.is_err() && resolved.unwrap_err().code == QLatin1String("not-found") && !interpreter.isEmpty()) {
        return R::err(ProviderAvailability{false, QStringLiteral("interpreter-invalid"), interpreter});
    }
    return resolved;
}

LaunchIdentity serviceLaunchIdentity(const LanguageServiceDef& def, const ResolvedLaunch& resolved) {
    LaunchIdentity id;
    id.providerId = serviceRecordId(def.serviceId);
    if (def.launch) {
        id.command = def.launch->command;
        id.args = def.launch->args;
        if (!isPackageRelativeCommand(def.launch->command)) {
            id.interpreter = resolved.program;
        }
    }
    return id;
}

QString serviceTrustKey(const LanguageServiceDef& def, const QString& contentHash, const ResolvedLaunch& resolved) {
    return trustKey(def.packageId, contentHash, serviceLaunchIdentity(def, resolved));
}

QProcessEnvironment serviceProcessEnvironment(const QProcessEnvironment& base, const ServiceEnvironment& env) {
    QProcessEnvironment out = base;
    const auto set = [&out](const QString& name, const QString& value) {
        if (value.isEmpty()) {
            out.remove(name);
        } else {
            out.insert(name, value);
        }
    };
    set(QStringLiteral("ZINC_GAMBIT_GSI"), env.gambitGsi);
    set(QStringLiteral("ZINC_GAMBIT_DIR"), env.gambitDir);
    set(QStringLiteral("ZINC_SERVICE_STATE_DIR"), env.stateDir);
    out.insert(QStringLiteral("ZINC_SERVICE_PROTOCOL"), QStringLiteral("1"));
    return out;
}

QString serviceStateDir(const QString& stateRoot, const QString& packageId, const QString& serviceId) {
    return QDir(stateRoot).filePath(packageId + QLatin1Char('/') + serviceId);
}

QString ensureServiceStateDir(const QString& stateRoot, const QString& packageId, const QString& serviceId) {
    if (stateRoot.isEmpty()) {
        return {};
    }
    const QString dir = QFileInfo(serviceStateDir(stateRoot, packageId, serviceId)).absoluteFilePath();
    return QDir().mkpath(dir) ? dir : QString();
}

void removeServiceState(const QString& stateRoot, const QString& packageId) {
    if (stateRoot.isEmpty() || packageId.isEmpty()) {
        return;
    }
    QDir(QDir(stateRoot).filePath(packageId)).removeRecursively();
}

}  // namespace zinc::extensions
