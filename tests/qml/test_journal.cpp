#include <catch2/catch_test_macros.hpp>

#include <QDate>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>

#include "ui/Journal.hpp"
#include "ui/MarkdownBlocks.hpp"

using namespace zinc::ui;
using journal::Period;

namespace {

QStringList titles(const QList<journal::PathSegment>& path) {
    QStringList out;
    for (const auto& segment : path) out << segment.title;
    return out;
}

journal::PageNode node(const QString& id, const QString& parentId, const QString& title,
                       const QString& notebookId = QStringLiteral("nb")) {
    return {id, notebookId, parentId, title};
}

QJsonObject calendarOf(const QString& markdown) {
    const auto blocks = MarkdownBlocks().parse(markdown);
    REQUIRE(blocks.size() == 1);
    REQUIRE(blocks.first().toMap().value("blockType").toString() == QStringLiteral("calendar"));
    return QJsonDocument::fromJson(blocks.first().toMap().value("content").toString().toUtf8()).object();
}

} // namespace

TEST_CASE("Journal: the default path files a day under its ISO week", "[journal]") {
    const auto path = journal::dailyPath(journal::defaultPathPattern(), QDate(2026, 10, 27));
    CHECK(titles(path) == QStringList{"Journal", "2026", "2026 Week 44", "2026-10-27"});
    CHECK(path.at(0).period == Period::None);
    CHECK(path.at(1).period == Period::Year);
    CHECK(path.at(2).period == Period::Week);
    CHECK(path.at(3).period == Period::Day);
}

TEST_CASE("Journal: week folders use the ISO week-year around New Year", "[journal]") {
    const auto pattern = journal::defaultPathPattern();
    CHECK(titles(journal::dailyPath(pattern, QDate(2025, 12, 30)))
          == QStringList{"Journal", "2026", "2026 Week 1", "2025-12-30"});
    CHECK(titles(journal::dailyPath(pattern, QDate(2027, 1, 1)))
          == QStringList{"Journal", "2026", "2026 Week 53", "2027-01-01"});
}

TEST_CASE("Journal: path patterns use template macros in English", "[journal]") {
    const auto path = journal::dailyPath(QStringLiteral(" Diary / %yyyy / %mmmm %yyyy // %dddd %dd "), QDate(2026, 10, 27));
    CHECK(titles(path) == QStringList{"Diary", "2026", "October 2026", "Tuesday 27"});
    CHECK(path.at(2).period == Period::Month);
    CHECK(path.at(3).period == Period::Day);
}

TEST_CASE("Journal: the last segment is always the day, and a blank pattern falls back", "[journal]") {
    CHECK(journal::dailyPath(QStringLiteral("Log/%yyyy"), QDate(2026, 1, 2)).last().period == Period::Day);
    CHECK(titles(journal::dailyPath(QStringLiteral(" / "), QDate(2026, 10, 27)))
          == titles(journal::dailyPath(journal::defaultPathPattern(), QDate(2026, 10, 27))));
    // A single segment with no macro would put every day on one page; the date is appended.
    CHECK(titles(journal::dailyPath(QStringLiteral("Journal"), QDate(2026, 10, 27)))
          == QStringList{"Journal", "2026-10-27"});
}

TEST_CASE("Journal: stable page ids depend only on the parent and the title", "[journal]") {
    const auto a = journal::stablePageId(QStringLiteral("parent"), QStringLiteral("2026-10-27"));
    CHECK(a == journal::stablePageId(QStringLiteral("parent"), QStringLiteral("2026-10-27")));
    CHECK(a != journal::stablePageId(QStringLiteral("other"), QStringLiteral("2026-10-27")));
    CHECK(a != journal::stablePageId(QStringLiteral("parent"), QStringLiteral("2026-10-28")));
    CHECK_FALSE(QUuid::fromString(a).isNull());
    CHECK(a.size() == 36);
}

TEST_CASE("Journal: resolvePath follows titles and stable ids", "[journal]") {
    const auto path = journal::dailyPath(journal::defaultPathPattern(), QDate(2026, 10, 27));
    const auto weekId = journal::stablePageId(QStringLiteral("year"), QStringLiteral("2026 Week 44"));
    const QList<journal::PageNode> pages{
        node("other-journal", "", "Journal", "nb2"),
        node("journal", "", "Journal"),
        node("year", "journal", "2026"),
        node("loose-year", "", "2026"),
        node(weekId, "year", "Renamed week"),
    };

    SECTION("prefers the root in the preferred notebook") {
        const auto ids = journal::resolvePath(pages, path, QStringLiteral("nb"));
        CHECK(ids == QStringList{"journal", "year", weekId, ""});
    }
    SECTION("falls back to the first root by title") {
        const auto ids = journal::resolvePath(pages, path, QStringLiteral("missing"));
        CHECK(ids == QStringList{"other-journal", "", "", ""});
    }
    SECTION("finds a moved day page by its stable id") {
        auto moved = pages;
        moved << node(journal::stablePageId(weekId, QStringLiteral("2026-10-27")), "elsewhere", "2026-10-27");
        CHECK(journal::resolvePath(moved, path, QStringLiteral("nb")).last()
              == journal::stablePageId(weekId, QStringLiteral("2026-10-27")));
    }
}

TEST_CASE("Journal: period pages get a calendar of their period", "[journal]") {
    const QDate day(2026, 10, 27);
    CHECK(journal::periodPageMarkdown(Period::None, day).isEmpty());
    CHECK(journal::periodPageMarkdown(Period::Day, day).isEmpty());

    const auto week = calendarOf(journal::periodPageMarkdown(Period::Week, day));
    CHECK(week.value("view").toString() == QStringLiteral("week"));
    CHECK(week.value("start").toString() == QStringLiteral("2026-10-26"));
    CHECK(week.value("mondayFirst").toBool());
    CHECK(week.value("source").toString() == QStringLiteral("journal"));

    const auto month = calendarOf(journal::periodPageMarkdown(Period::Month, day));
    CHECK(month.value("view").toString() == QStringLiteral("month"));
    CHECK(month.value("month").toInt() == 10);

    const auto year = calendarOf(journal::periodPageMarkdown(Period::Year, day));
    CHECK(year.value("view").toString() == QStringLiteral("year"));
    CHECK(year.value("year").toInt() == 2026);
}

TEST_CASE("Journal: entries split text blocks into lines", "[journal]") {
    const auto blocks = MarkdownBlocks().parse(QStringLiteral(
        "# Plans 2026-11-01\n\n"
        "Morning walk.\nCall **Ana** 2026-10-30 14:00\n\n"
        "- Dentist\n  - bring card\n- Gym\n\n"
        "- [x] Pay rent\n\n"
        "```\ncode 2026-10-30\n```\n"));
    const auto entries = journal::textEntries(blocks);
    QStringList texts;
    for (const auto& e : entries) texts << e.text;
    CHECK(texts == QStringList{"Plans 2026-11-01", "Morning walk.", "Call **Ana** 2026-10-30 14:00",
                               "Dentist", "bring card", "Gym", "Pay rent"});
    CHECK(entries.at(3).kind == journal::EntryKind::Bullet);
    CHECK(entries.at(4).depth == 1);
    CHECK(entries.at(6).kind == journal::EntryKind::Todo);
    CHECK(entries.at(6).checked);
    CHECK(entries.at(1).kind == journal::EntryKind::Text);
    CHECK(entries.at(2).blockIndex == entries.at(1).blockIndex);
}

TEST_CASE("Journal: date references strip the date and keep the time", "[journal]") {
    const auto blocks = MarkdownBlocks().parse(QStringLiteral(
        "Call **Ana** 2026-10-30 14:00\n\n"
        "- Trip [Nov 2](zinc://date/2026-11-02) to 2026-11-04\n"
        "- not a date 2026-13-40\n"));
    const auto refs = journal::dateReferences(journal::textEntries(blocks));
    REQUIRE(refs.size() == 3);
    CHECK(refs.at(0).date == QDate(2026, 10, 30));
    CHECK(refs.at(0).text == QStringLiteral("14:00 Call Ana"));
    CHECK(refs.at(1).date == QDate(2026, 11, 2));
    CHECK(refs.at(1).text == QStringLiteral("Trip to"));
    CHECK(refs.at(2).date == QDate(2026, 11, 4));
    CHECK(refs.at(2).text == QStringLiteral("Trip to"));
}

TEST_CASE("Journal: plainText drops inline Markdown", "[journal]") {
    CHECK(journal::plainText(QStringLiteral("**Bold** _it_ ~~gone~~ `code` [Page](zinc://page/x)"))
          == QStringLiteral("Bold it gone code Page"));
    CHECK(journal::plainText(QStringLiteral("a\\*b")) == QStringLiteral("a*b"));
}

TEST_CASE("Journal: appendItem adds a bullet after the existing content", "[journal]") {
    CHECK(journal::appendItem(QString(), QStringLiteral("Dentist")) == QStringLiteral("- Dentist\n"));
    CHECK(journal::appendItem(QStringLiteral("- Gym\n"), QStringLiteral("Dentist"))
          == QStringLiteral("- Gym\n- Dentist\n"));
    CHECK(journal::appendItem(QStringLiteral("Some prose."), QStringLiteral(" Dentist "))
          == QStringLiteral("Some prose.\n\n- Dentist\n"));
    CHECK(journal::appendItem(QStringLiteral("- Gym\n\n"), QStringLiteral("two\nlines"))
          == QStringLiteral("- Gym\n- two lines\n"));
}
