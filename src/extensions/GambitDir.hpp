#pragma once

// Where the Gambit helper finds Gambit's library directory (`~~lib`, the module sources used by
// `import`). Pure function so the order is testable; see third_party/gambit/README.md.
//
// Order:
//   1. ZINC_GAMBIT_DIR (explicit override; used even when it does not exist)
//   2. <app dir>/gambit, or on macOS <app dir>/../Resources/gambit, when it holds a lib/ folder
//   3. the build tree's install dir (compile-time default), unless ZINC_GAMBIT_NO_BUILD_FALLBACK
//      is set to something other than "" or "0" (relocation tests)
// An empty result means "let Gambit use its compiled-in default" (the build tree's install prefix);
// SchemeRuntimeGambit.cpp turns that into a missing folder when the build fallback is disabled.

#include <QDir>
#include <QFileInfo>
#include <QString>

namespace zinc::extensions {

struct GambitDirInputs {
    QString envDir;                // ZINC_GAMBIT_DIR
    QString appDir;                // directory of the helper executable
    QString buildDefault;          // compile-time build tree install dir (may be empty)
    bool noBuildFallback = false;  // ZINC_GAMBIT_NO_BUILD_FALLBACK
    bool macBundleLayout = false;  // true on macOS
};

inline QString bundledGambitDir(const QString& appDir, bool macBundleLayout) {
    if (appDir.isEmpty()) {
        return {};
    }
    const QString rel = macBundleLayout ? QStringLiteral("../Resources/gambit")
                                        : QStringLiteral("gambit");
    const QString dir = QDir::cleanPath(QDir(appDir).filePath(rel));
    return QFileInfo(QDir(dir).filePath(QStringLiteral("lib"))).isDir() ? dir : QString();
}

inline QString resolveGambitDir(const GambitDirInputs& in) {
    if (!in.envDir.isEmpty()) {
        return in.envDir;
    }
    const QString bundled = bundledGambitDir(in.appDir, in.macBundleLayout);
    if (!bundled.isEmpty()) {
        return bundled;
    }
    return in.noBuildFallback ? QString() : in.buildDefault;
}

// Zinc's own Gambit interpreter, for language services (ZINC_GAMBIT_GSI): <gambitDir>/bin/gsi
// (gsi.exe on Windows) when it exists, else the build tree's install dir's, unless the build
// fallback is off. Empty when there is none. A gsi found in the build tree's install dir finds its
// own library; a relocated one needs `-:~~=<gambit dir>` as its first argument (services get the
// folder in ZINC_GAMBIT_DIR).
inline QString resolveGambitGsi(const QString& gambitDir, const QString& buildDefault, bool noBuildFallback) {
#if defined(Q_OS_WIN)
    const QString name = QStringLiteral("gsi.exe");
#else
    const QString name = QStringLiteral("gsi");
#endif
    for (const QString& dir : {gambitDir, noBuildFallback ? QString() : buildDefault}) {
        if (dir.isEmpty()) {
            continue;
        }
        const QFileInfo info(QDir(dir).filePath(QStringLiteral("bin/") + name));
        if (info.isFile() && info.isExecutable()) {
            return info.absoluteFilePath();
        }
    }
    return {};
}

}  // namespace zinc::extensions
