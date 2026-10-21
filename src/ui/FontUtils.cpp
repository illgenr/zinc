#include "ui/FontUtils.hpp"

#include <QFontDatabase>

#include <algorithm>

namespace zinc::ui {

QString firstInstalledFamily(const QStringList& preferred, const QStringList& installed, const QString& fallback) {
    for (const auto& family : preferred) {
        const auto match = std::find_if(installed.cbegin(), installed.cend(), [&family](const QString& candidate) {
            return candidate.compare(family, Qt::CaseInsensitive) == 0;
        });
        if (match != installed.cend()) return *match;
    }
    return fallback;
}

QStringList japaneseFallbackFamilies() {
    return {QStringLiteral("Noto Sans JP"), QStringLiteral("Noto Sans CJK JP"), QStringLiteral("Hiragino Sans"), // i18n-ignore: font family names
            QStringLiteral("Hiragino Kaku Gothic ProN"), QStringLiteral("Yu Gothic UI"), QStringLiteral("Meiryo")}; // i18n-ignore: font family names
}

bool prefersJapaneseHan(const QLocale& system) {
    return system.language() != QLocale::Chinese;
}

void installJapaneseFallbackFonts(const QLocale& system) {
    if (!prefersJapaneseHan(system)) return;
    const auto families = japaneseFallbackFamilies();
    for (const auto script : {QChar::Script_Han, QChar::Script_Hiragana, QChar::Script_Katakana}) {
        if (QFontDatabase::applicationFallbackFontFamilies(script).contains(families.first())) continue;
        // The family added last has the highest priority.
        for (auto it = families.crbegin(); it != families.crend(); ++it) {
            QFontDatabase::addApplicationFallbackFontFamily(script, *it);
        }
    }
}

FontUtils::FontUtils(QObject* parent)
    : QObject(parent) {}

QStringList FontUtils::systemFontFamilies() const {
    return QFontDatabase::families();
}

QString FontUtils::resolveFamily(const QStringList& preferred, bool monospace) const {
    const auto fallback = QFontDatabase::systemFont(monospace ? QFontDatabase::FixedFont : QFontDatabase::GeneralFont);
    return firstInstalledFamily(preferred, QFontDatabase::families(), fallback.family());
}

} // namespace zinc::ui

