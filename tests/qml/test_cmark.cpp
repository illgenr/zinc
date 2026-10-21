#include <catch2/catch_test_macros.hpp>

#include "ui/Cmark.hpp"

TEST_CASE("Cmark: page links display current titles and preserve IDs", "[qml][cmark][links]") {
    zinc::ui::Cmark cmark;
    const auto markdown = QStringLiteral("[Old](zinc://page/child) <a href='zinc://page/child'>Old</a> [Web](https://example.com) [Missing](zinc://page/missing)");
    const auto html = cmark.toHtml(markdown, {{"child", "New & <title>"}});
    REQUIRE(html.count(QStringLiteral("New &amp; &lt;title&gt;")) == 2);
    REQUIRE(html.count(QStringLiteral("zinc://page/child")) == 2);
    REQUIRE(html.contains(QStringLiteral(">Web</a>")));
    REQUIRE(html.contains(QStringLiteral(">Missing</a>")));
}

TEST_CASE("Cmark: renders markdown to HTML", "[qml][cmark]") {
    zinc::ui::Cmark cmark;
    const auto html = cmark.toHtml(QStringLiteral("*Hi*"));
    REQUIRE(html.contains(QStringLiteral("<em>Hi</em>")));
}

TEST_CASE("Cmark: renders GitHub Flavored Markdown extensions", "[qml][cmark][gfm]") {
    zinc::ui::Cmark cmark;

    SECTION("strikethrough and autolinks") {
        const auto html = cmark.toHtml(QStringLiteral("~~removed~~ https://example.com"));
        REQUIRE(html.contains(QStringLiteral("<del>removed</del>")));
        REQUIRE(html.contains(QStringLiteral("<a href=\"https://example.com\">https://example.com</a>")));
    }

    SECTION("tables") {
        const auto html = cmark.toHtml(QStringLiteral(
            "| Name | Status |\n"
            "| --- | --- |\n"
            "| Zinc | Ready |"));
        REQUIRE(html.contains(QStringLiteral("<table>")));
        REQUIRE(html.contains(QStringLiteral("<th>Name</th>")));
        REQUIRE(html.contains(QStringLiteral("<td>Ready</td>")));
    }

    SECTION("task lists") {
        const auto html = cmark.toHtml(QStringLiteral("- [x] Done\n- [ ] Next"));
        REQUIRE(html.contains(QStringLiteral("type=\"checkbox\"")));
        REQUIRE(html.contains(QStringLiteral("checked=\"\"")));
        REQUIRE(html.contains(QStringLiteral("disabled=\"\"")));
    }
}

TEST_CASE("Cmark: styles ISO dates as muted text", "[qml][cmark]") {
    zinc::ui::Cmark cmark;
    const auto html = cmark.toHtml(QStringLiteral("Today is 2026-01-16."));
    REQUIRE(html.contains(QStringLiteral("2026-01-16")));
    REQUIRE(html.contains(QStringLiteral("href=\"zinc://date/2026-01-16\"")));
    REQUIRE(html.contains(QStringLiteral("style=\"color:#888888;")));
}

TEST_CASE("Cmark: allows safe inline HTML tags", "[qml][cmark]") {
    zinc::ui::Cmark cmark;
    const auto html = cmark.toHtml(QStringLiteral("A <u>U</u> <span style=\"color:#ff0000; font-size:12pt;\">S</span>."));
    REQUIRE(html.contains(QStringLiteral("<u>U</u>")));
    REQUIRE(html.contains(QStringLiteral("<span style=\"color:#ff0000;font-size:12pt;\">S</span>")));
}

TEST_CASE("Cmark: strips unsafe script tags", "[qml][cmark]") {
    zinc::ui::Cmark cmark;
    const auto html = cmark.toHtml(QStringLiteral("X <script>alert(1)</script> Y"));
    REQUIRE(!html.contains(QStringLiteral("<script")));
    REQUIRE(!html.contains(QStringLiteral("alert(1)")));
    REQUIRE(html.contains(QStringLiteral("X")));
    REQUIRE(html.contains(QStringLiteral("Y")));
}
