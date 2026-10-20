#include <catch2/catch_test_macros.hpp>

#include <QFontDatabase>
#include <QFontInfo>
#include <QGlyphRun>
#include <QRawFont>
#include <QTextLayout>
#include <algorithm>

#include "ui/FontUtils.hpp"

using zinc::ui::installJapaneseFallbackFonts;
using zinc::ui::japaneseFallbackFamilies;
using zinc::ui::prefersJapaneseHan;

namespace {

// Families of the glyph runs `text` is drawn with.
QStringList runFamilies(const QString& text, const QFont& font) {
    QTextLayout layout(text, font);
    layout.beginLayout();
    layout.createLine();
    layout.endLayout();
    QStringList families;
    for (const auto& run : layout.glyphRuns()) families.append(run.rawFont().familyName());
    return families;
}

} // namespace

TEST_CASE("Japanese fallback fonts are registered for kanji and kana", "[i18n][fonts]") {
    const auto fallbacks = japaneseFallbackFamilies();
    REQUIRE(fallbacks.first() == QStringLiteral("Noto Sans JP"));
    for (const auto* family : {"Noto Sans CJK JP", "Hiragino Sans", "Yu Gothic UI", "Meiryo"}) {
        CHECK(fallbacks.contains(QString::fromLatin1(family)));
    }
    CHECK(prefersJapaneseHan(QLocale(QLocale::English, QLocale::UnitedStates)));
    CHECK(prefersJapaneseHan(QLocale(QLocale::Japanese, QLocale::Japan)));
    CHECK_FALSE(prefersJapaneseHan(QLocale(QLocale::Chinese, QLocale::China)));
    CHECK_FALSE(prefersJapaneseHan(QLocale(QLocale::Chinese, QLocale::Taiwan)));

    installJapaneseFallbackFonts(QLocale(QLocale::English, QLocale::UnitedStates));
    installJapaneseFallbackFonts(QLocale(QLocale::English, QLocale::UnitedStates));
    for (const auto script : {QChar::Script_Han, QChar::Script_Hiragana, QChar::Script_Katakana}) {
        CAPTURE(int(script));
        // In preference order, once each, however often it is called.
        CHECK(QFontDatabase::applicationFallbackFontFamilies(script).mid(0, fallbacks.size()) == fallbacks);
        CHECK(QFontDatabase::applicationFallbackFontFamilies(script).count(fallbacks.first()) == 1);
    }
}

TEST_CASE("Kanji and kana use an installed Japanese font, Latin keeps the UI font", "[i18n][fonts]") {
    installJapaneseFallbackFonts(QLocale(QLocale::English, QLocale::UnitedStates));
    const auto fallbacks = japaneseFallbackFamilies();
    const auto installed = std::find_if(fallbacks.begin(), fallbacks.end(),
                                        [](const QString& family) { return QFontDatabase::hasFamily(family); });
    if (installed == fallbacks.end()) SKIP("No Japanese fallback font is installed");

    // ThemeManager.fontFamily: Qt 6 reads a comma-separated list as one (missing) family name.
    const QFont font(QStringLiteral("Inter, SF Pro Text, -apple-system, BlinkMacSystemFont, sans-serif"));
    const auto latin = runFamilies(QStringLiteral("abc"), font);
    REQUIRE(latin.size() == 1);
    CHECK(latin.first() == QFontInfo(font).family());
    CHECK_FALSE(fallbacks.contains(latin.first()));
    for (const auto& text : {QStringLiteral("直骨"), QStringLiteral("ひらがな"), QStringLiteral("カタカナ")}) {
        CAPTURE(text.toStdString());
        CHECK(runFamilies(text, font) == QStringList{*installed});
    }
}
