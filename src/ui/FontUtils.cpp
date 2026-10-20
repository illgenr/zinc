#include "ui/FontUtils.hpp"

#include <QFontDatabase>

namespace zinc::ui {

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

} // namespace zinc::ui

