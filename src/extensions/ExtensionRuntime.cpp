#include "extensions/ExtensionRuntime.hpp"

namespace zinc::extensions {

std::optional<SchemeRuntimeKind> parseSchemeRuntimeId(const QString& id) {
    if (id == QLatin1String("biwa")) {  // i18n-ignore: stored id
        return SchemeRuntimeKind::Biwa;
    }
    if (id == QLatin1String("gambit")) {  // i18n-ignore: stored id
        return SchemeRuntimeKind::Gambit;
    }
    return std::nullopt;
}

QString schemeRuntimeId(SchemeRuntimeKind kind) {
    switch (kind) {
    case SchemeRuntimeKind::Gambit:
        return QStringLiteral("gambit");  // i18n-ignore: stored id
    case SchemeRuntimeKind::Biwa:
        break;
    }
    return QStringLiteral("biwa");  // i18n-ignore: stored id
}

QString helperFileName(SchemeRuntimeKind kind) {
    QString name = QStringLiteral("zinc-extension-host");  // i18n-ignore: file name
    if (kind == SchemeRuntimeKind::Gambit) {
        name += QStringLiteral("-gambit");  // i18n-ignore: file name
    }
#if defined(Q_OS_WIN)
    name += QStringLiteral(".exe");  // i18n-ignore: file name
#endif
    return name;
}

QString helperOverrideEnvVar(SchemeRuntimeKind kind) {
    return kind == SchemeRuntimeKind::Gambit
               ? QStringLiteral("ZINC_EXTENSION_HOST_GAMBIT")  // i18n-ignore: env var
               : QStringLiteral("ZINC_EXTENSION_HOST");        // i18n-ignore: env var
}

std::optional<SchemeRuntimeKind> replRuntimeForLanguage(const QString& language) {
    for (const auto kind : {SchemeRuntimeKind::Biwa, SchemeRuntimeKind::Gambit}) {
        if (language == replLanguageFor(kind)) {
            return kind;
        }
    }
    return std::nullopt;
}

QString replLanguageFor(SchemeRuntimeKind kind) {
    return kind == SchemeRuntimeKind::Gambit
               ? QStringLiteral("zinc-repl-gambit")  // i18n-ignore: stored block language
               : QStringLiteral("zinc-repl");        // i18n-ignore: stored block language
}

}  // namespace zinc::extensions
