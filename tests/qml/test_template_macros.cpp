#include <catch2/catch_test_macros.hpp>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "ui/LocaleManager.hpp"
#include "ui/TemplateMacros.hpp"

using zinc::ui::TemplateMacroContext;

namespace {

TemplateMacroContext fixedContext() {
    TemplateMacroContext context;
    context.now = QDateTime(QDate(2026, 3, 7), QTime(9, 5, 4));
    context.locale = QLocale(QLocale::English, QLocale::UnitedStates);
    context.title = QStringLiteral("Daily 2026-03-07");
    context.parentTitle = QStringLiteral("Journal");
    context.notebookName = QStringLiteral("Personal");
    context.userName = QStringLiteral("Sam");
    return context;
}

QString expand(const QString& text) {
    return zinc::ui::expandTemplateMacros(text, fixedContext());
}

} // namespace

TEST_CASE("TemplateMacros: date and time parts", "[template][macros]") {
    CHECK(expand(QStringLiteral("%yyyy-%mm-%dd")) == QStringLiteral("2026-03-07"));
    CHECK(expand(QStringLiteral("%yy/%mm")) == QStringLiteral("26/03"));
    CHECK(expand(QStringLiteral("%dddd, %mmmm %dd")) == QStringLiteral("Saturday, March 07"));
    CHECK(expand(QStringLiteral("%ddd %mmm")) == QStringLiteral("Sat Mar"));
    CHECK(expand(QStringLiteral("%hh:%mi:%ss")) == QStringLiteral("09:05:04"));
    CHECK(expand(QStringLiteral("Week %ww")) == QStringLiteral("Week 10"));
    CHECK(expand(QStringLiteral("%wyear Week %w")) == QStringLiteral("2026 Week 10"));
}

TEST_CASE("TemplateMacros: %wyear is the year of the ISO week", "[template][macros]") {
    auto context = fixedContext();
    context.now = QDateTime(QDate(2025, 12, 30), QTime(9, 0));
    CHECK(zinc::ui::expandTemplateMacros(QStringLiteral("%wyear Week %w (%yyyy)"), context)
          == QStringLiteral("2026 Week 1 (2025)"));
}

TEST_CASE("TemplateMacros: shortcuts and relative dates", "[template][macros]") {
    CHECK(expand(QStringLiteral("%date")) == QStringLiteral("2026-03-07"));
    CHECK(expand(QStringLiteral("%time")) == QStringLiteral("09:05"));
    CHECK(expand(QStringLiteral("%datetime")) == QStringLiteral("2026-03-07 09:05"));
    CHECK(expand(QStringLiteral("%yesterday → %tomorrow")) == QStringLiteral("2026-03-06 → 2026-03-08"));
}

TEST_CASE("TemplateMacros: page context", "[template][macros]") {
    CHECK(expand(QStringLiteral("# %title")) == QStringLiteral("# Daily 2026-03-07"));
    CHECK(expand(QStringLiteral("%parent / %notebook by %user"))
          == QStringLiteral("Journal / Personal by Sam"));
}

TEST_CASE("TemplateMacros: literals and unknown macros are preserved", "[template][macros]") {
    CHECK(expand(QStringLiteral("100%% done")) == QStringLiteral("100% done"));
    CHECK(expand(QStringLiteral("50% off, %unknown, trailing %")) == QStringLiteral("50% off, %unknown, trailing %"));
    CHECK(expand(QStringLiteral("%%date")) == QStringLiteral("%date"));
    CHECK(expand(QString()) == QString());
}

TEST_CASE("TemplateMacros: structured payloads stay valid JSON", "[template][macros]") {
    auto context = fixedContext();
    context.title = QStringLiteral(R"(Quote "and" | pipe)");
    const auto markdown = QStringLiteral(
        "Intro %date\n<!-- zinc-table v1 {\"rows\":[[\"%title\",\"%dd\"]]} -->\n50% done");
    const auto expanded = zinc::ui::expandTemplateMacrosInMarkdown(markdown, context);
    const auto lines = expanded.split(QLatin1Char('\n'));
    REQUIRE(lines.size() == 3);
    CHECK(lines[0] == QStringLiteral("Intro 2026-03-07"));
    CHECK(lines[2] == QStringLiteral("50% done"));
    REQUIRE(lines[1].startsWith(QStringLiteral("<!-- zinc-table v1 ")));
    REQUIRE(lines[1].endsWith(QStringLiteral(" -->")));
    const auto json = lines[1].mid(19, lines[1].size() - 19 - 4);
    const auto document = QJsonDocument::fromJson(json.toUtf8());
    REQUIRE(document.isObject());
    const auto row = document.object().value(QStringLiteral("rows")).toArray().at(0).toArray();
    CHECK(row.at(0).toString() == context.title);
    CHECK(row.at(1).toString() == QStringLiteral("07"));

    CHECK(zinc::ui::expandTemplateMacrosInBlock(QStringLiteral("paragraph"), QStringLiteral("%dd"), context)
          == QStringLiteral("07"));
    CHECK(zinc::ui::expandTemplateMacrosInBlock(QStringLiteral("kanban"), QStringLiteral("{\"c\":\"%title\"}"), context)
          == QStringLiteral(R"({"c":"Quote \"and\" | pipe"})"));
    CHECK(zinc::ui::expandTemplateMacrosInJson(QStringLiteral("not json %dd"), context)
          == QStringLiteral("not json %dd"));
    CHECK(zinc::ui::expandTemplateMacrosInBlock(QStringLiteral("recurring"), QStringLiteral("{\"title\":\"%title\"}"), context)
          == QStringLiteral(R"({"title":"Quote \"and\" | pipe"})"));
    // Macro values cannot split a table cell, so recurring lists keep their shape.
    CHECK(zinc::ui::expandTemplateMacrosInMarkdown(QStringLiteral("| [ ] | %title | a\\|b |"), context)
          == QStringLiteral(R"(| [ ] | Quote "and" \| pipe | a\|b |)"));
}

TEST_CASE("TemplateMacros: names follow the UI language, dates stay ISO", "[template][macros][i18n]") {
    auto& manager = zinc::ui::LocaleManager::instance();
    struct RestoreEnglish {
        ~RestoreEnglish() {
            zinc::ui::LocaleManager::instance().setLanguage(QStringLiteral("en"));
            QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
        }
    } restore;
    const auto expandNow = [](const QString& text) {
        // A default context, as DataStore builds it, takes the default QLocale set by LocaleManager.
        TemplateMacroContext context;
        context.now = QDateTime(QDate(2026, 3, 7), QTime(9, 5, 4));
        return zinc::ui::expandTemplateMacros(text, context);
    };
    const auto text = QStringLiteral("%dddd %mmmm %ddd %mmm | %date %datetime %time");

    manager.setLanguage(QStringLiteral("ja"));
    CHECK(expandNow(text) == QStringLiteral("土曜日 3月 土 3月 | 2026-03-07 2026-03-07 09:05 09:05"));
    manager.setLanguage(QStringLiteral("en"));
    CHECK(expandNow(text) == QStringLiteral("Saturday March Sat Mar | 2026-03-07 2026-03-07 09:05 09:05"));
}
