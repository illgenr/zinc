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

TEST_CASE("Cmark: toInlineHtml renders inline markdown without block wrappers", "[qml][cmark]") {
    zinc::ui::Cmark cmark;

    SECTION("inline formatting, links, dates, and sanitization") {
        const auto html = cmark.toInlineHtml(
            QStringLiteral("**Stdio JSON-RPC 2.0:** **`zinc_search_pages`** `stdin`/`stdout` *em* ~~old~~ "
                           "https://example.com [Old](zinc://page/child) 2026-01-16 "
                           "<u>U</u> <span style=\"color:#ff0000;\">S</span> <script>alert(1)</script>"),
            {{QStringLiteral("child"), QStringLiteral("Resolved Title")}});

        REQUIRE(html.contains(QStringLiteral("<strong>Stdio JSON-RPC 2.0:</strong>")));
        REQUIRE(html.contains(QStringLiteral("<strong><code>zinc_search_pages</code></strong>")));
        REQUIRE(html.contains(QStringLiteral("<code>stdin</code>/<code>stdout</code>")));
        REQUIRE(html.contains(QStringLiteral("<em>em</em>")));
        REQUIRE(html.contains(QStringLiteral("<del>old</del>")));
        REQUIRE(html.contains(QStringLiteral("<a href=\"https://example.com\">https://example.com</a>")));
        REQUIRE(html.contains(QStringLiteral("<a href=\"zinc://page/child\">Resolved Title</a>")));
        REQUIRE(html.contains(QStringLiteral("href=\"zinc://date/2026-01-16\"")));
        REQUIRE(html.contains(QStringLiteral("<u>U</u>")));
        REQUIRE(html.contains(QStringLiteral("<span style=\"color:#ff0000;\">S</span>")));
        REQUIRE(!html.contains(QStringLiteral("<script")));
        REQUIRE(!html.contains(QStringLiteral("alert(1)")));
        REQUIRE(!html.contains(QStringLiteral("<p>")));
        REQUIRE(!html.contains(QStringLiteral("</p>")));
    }

    SECTION("leading block-like syntax stays inline") {
        for (const auto& line : {
                 QStringLiteral("# **Heading**"),
                 QStringLiteral("1. **Ordered**"),
                 QStringLiteral("- **Bullet**"),
                 QStringLiteral("> **Quote**"),
                 QStringLiteral("---"),
                 QStringLiteral("[ref]: https://example.com"),
             }) {
            const auto html = cmark.toInlineHtml(line);
            REQUIRE(!html.contains(QStringLiteral("<h1")));
            REQUIRE(!html.contains(QStringLiteral("<ol")));
            REQUIRE(!html.contains(QStringLiteral("<ul")));
            REQUIRE(!html.contains(QStringLiteral("<li")));
            REQUIRE(!html.contains(QStringLiteral("<blockquote")));
            REQUIRE(!html.contains(QStringLiteral("<hr")));
            REQUIRE(!html.contains(QStringLiteral("<p")));
        }
        REQUIRE(cmark.toInlineHtml(QStringLiteral("# **Heading**")) ==
                QStringLiteral("# <strong>Heading</strong>"));
    }

    SECTION("empty, whitespace-only, and stripped-only inputs return empty") {
        REQUIRE(cmark.toInlineHtml(QString()).isEmpty());
        REQUIRE(cmark.toInlineHtml(QStringLiteral("   \t  ")).isEmpty());
        REQUIRE(cmark.toInlineHtml(QStringLiteral("<script>alert(1)</script>")).isEmpty());
        REQUIRE(cmark.toInlineHtml(QStringLiteral("<!-- comment -->")).isEmpty());
    }

    SECTION("multi-line input joins rendered lines with br") {
        const auto html = cmark.toInlineHtml(QStringLiteral("**First**\n*Second*"));
        REQUIRE(html == QStringLiteral("<strong>First</strong><br /><em>Second</em>"));
        REQUIRE(!html.contains(QStringLiteral("<p")));
    }
}
