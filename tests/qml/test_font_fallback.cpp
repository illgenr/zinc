#include <catch2/catch_test_macros.hpp>

#include <QFontDatabase>
#include <QFontInfo>
#include <QGlyphRun>
#include <QRawFont>
#include <QTextLayout>
#include <algorithm>

#include "ui/FontUtils.hpp"

using zinc::ui::firstInstalledFamily;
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

    // ThemeManager.fontFamily resolves its list to one installed family; the result may be any family.
    const QFont font(zinc::ui::FontUtils().resolveFamily({QStringLiteral("Inter"), QStringLiteral("SF Pro Text")}));
    const auto latin = runFamilies(QStringLiteral("abc"), font);
    REQUIRE(latin.size() == 1);
    CHECK(latin.first() == QFontInfo(font).family());
    CHECK_FALSE(fallbacks.contains(latin.first()));
    for (const auto& text : {QStringLiteral("直骨"), QStringLiteral("ひらがな"), QStringLiteral("カタカナ")}) {
        CAPTURE(text.toStdString());
        CHECK(runFamilies(text, font) == QStringList{*installed});
    }
}

TEST_CASE("Font preference lists resolve to the first installed family", "[fonts]") {
    const QStringList installed{QStringLiteral("DejaVu Sans"), QStringLiteral("Inter"), QStringLiteral("Noto Sans")};
    const auto fallback = QStringLiteral("System UI");

    CHECK(firstInstalledFamily({QStringLiteral("Inter"), QStringLiteral("Noto Sans")}, installed, fallback) == QStringLiteral("Inter"));
    CHECK(firstInstalledFamily({QStringLiteral("SF Pro Text"), QStringLiteral("Noto Sans")}, installed, fallback) == QStringLiteral("Noto Sans"));
    // fontconfig and CoreText family names are matched without regard to case; the installed spelling is returned.
    CHECK(firstInstalledFamily({QStringLiteral("inter")}, installed, fallback) == QStringLiteral("Inter"));
    CHECK(firstInstalledFamily({QStringLiteral("SF Pro Text")}, installed, fallback) == fallback);
    CHECK(firstInstalledFamily({}, installed, fallback) == fallback);
}

TEST_CASE("FontUtils.resolveFamily returns a real family, never the list", "[fonts]") {
    const zinc::ui::FontUtils fonts;
    const auto resolved = fonts.resolveFamily({QStringLiteral("No Such Font"), QStringLiteral("Also Missing")});
    CHECK_FALSE(resolved.isEmpty());
    CHECK_FALSE(resolved.contains(QLatin1Char(',')));
    CHECK(resolved == QFontDatabase::systemFont(QFontDatabase::GeneralFont).family());
    CHECK(fonts.resolveFamily({QStringLiteral("No Such Font")}, true) ==
          QFontDatabase::systemFont(QFontDatabase::FixedFont).family());

    const auto anyInstalled = QFontDatabase::families().value(0);
    if (anyInstalled.isEmpty()) SKIP("No fonts are installed");
    CHECK(fonts.resolveFamily({QStringLiteral("No Such Font"), anyInstalled}) == anyInstalled);
}
