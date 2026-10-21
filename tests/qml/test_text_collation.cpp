#include <catch2/catch_test_macros.hpp>

#include <QLocale>

#include "ui/TextCollation.hpp"

using zinc::ui::compareUiText;

namespace {

struct RestoreEnglish {
    ~RestoreEnglish() { QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates)); }
};

} // namespace

TEST_CASE("compareUiText follows the default locale and its changes", "[i18n][sort]") {
    RestoreEnglish restore;
    // Swedish sorts Ö after Z; German sorts it with O.
    QLocale::setDefault(QLocale(QLocale::Swedish, QLocale::Sweden));
    CHECK(compareUiText(u"Zebra", u"Örn") < 0);
    QLocale::setDefault(QLocale(QLocale::German, QLocale::Germany));
    CHECK(compareUiText(u"Zebra", u"Örn") > 0);
}

TEST_CASE("compareUiText orders Japanese kana by the gojuon", "[i18n][sort]") {
    RestoreEnglish restore;
    QLocale::setDefault(QLocale(QLocale::Japanese, QLocale::Japan));
    CHECK(compareUiText(u"あさ", u"かさ") < 0);
    CHECK(compareUiText(u"カメラ", u"さくら") < 0);
    CHECK(compareUiText(u"same", u"same") == 0);
}
