#include "extensions/GambitInit.hpp"

#include <QDir>
#include <QStandardPaths>

namespace zinc::extensions {

QString resolveGambitInitPath(const QString& envInit, const QString& envNoInit,
                              const QString& appConfigDir) {
    if (envNoInit == QLatin1String("1")) {
        return {};
    }
    if (!envInit.isEmpty()) {
        return envInit;
    }
    if (appConfigDir.isEmpty()) {
        return {};
    }
    return QDir(appConfigDir).filePath(QStringLiteral("init.scm"));
}

QString gambitInitPath() {
    return resolveGambitInitPath(qEnvironmentVariable("ZINC_GAMBIT_INIT"),
                                 qEnvironmentVariable("ZINC_GAMBIT_NO_INIT"),
                                 QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));
}

}  // namespace zinc::extensions
