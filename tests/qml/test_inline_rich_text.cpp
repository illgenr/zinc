#include <catch2/catch_test_macros.hpp>

#include "ui/InlineRichText.hpp"

namespace {

QVariantList runsFrom(const QVariantMap& parsed) {
    return parsed.value(QStringLiteral("runs")).toList();
}

QString textFrom(const QVariantMap& parsed) {
    return parsed.value(QStringLiteral("text")).toString();
}

QVariantMap formatBoldToggle() {
    QVariantMap m;
    m.insert(QStringLiteral("type"), QStringLiteral("bold"));
    m.insert(QStringLiteral("toggle"), true);
    return m;
}

QVariantMap formatFontFamily(const QString& family) {
    QVariantMap m;
    m.insert(QStringLiteral("type"), QStringLiteral("fontFamily"));
    m.insert(QStringLiteral("value"), family);
    return m;
}

QString hrefFrom(const QVariantMap& run) {
    return run.value(QStringLiteral("attrs")).toMap().value(QStringLiteral("href")).toString();
}

} // namespace

TEST_CASE("InlineRichText: page labels resolve by ID without changing stored markup", "[qml][formatting][links]") {
    zinc::ui::InlineRichText rt;
    const auto markup = QStringLiteral("See <a href='zinc://page/child'>Old</a> and <a href='https://example.com'>Web</a>.");
    const QVariantMap titles{{"child", "Longer & <new> title"}};
    const auto parsed = rt.parse(markup, titles);
    REQUIRE(textFrom(parsed) == QStringLiteral("See Longer & <new> title and Web."));
    REQUIRE(rt.linkAt(runsFrom(parsed), 8).value("href").toString() == QStringLiteral("zinc://page/child"));
    REQUIRE(rt.linkAt(runsFrom(parsed), textFrom(parsed).indexOf("Web") + 1).value("href").toString() ==
            QStringLiteral("https://example.com"));
    REQUIRE(textFrom(rt.parse(markup)) == QStringLiteral("See Old and Web."));
    REQUIRE(textFrom(rt.parse(markup, {{"child", ""}})) == QStringLiteral("See Untitled and Web."));
}

TEST_CASE("InlineRichText: newline exits page link formatting", "[qml][formatting][links]") {
    zinc::ui::InlineRichText rt;
    const auto parsed = rt.parse(QStringLiteral("<a href='zinc://page/child'>Child</a>"));
    const auto newline = rt.reconcileTextChange(QStringLiteral("Child"), QStringLiteral("Child\n"),
                                               runsFrom(parsed), rt.attrsAt(runsFrom(parsed), 4), 6);
    const auto typed = rt.reconcileTextChange(QStringLiteral("Child\n"), QStringLiteral("Child\nPlain"),
                                             runsFrom(newline), newline.value("typingAttrs").toMap(), 11);
    REQUIRE(rt.serialize(QStringLiteral("Child\nPlain"), runsFrom(typed)) ==
            QStringLiteral("<a href='zinc://page/child'>Child</a>\nPlain"));
}

TEST_CASE("InlineRichText: two spaces after a link exit link formatting", "[qml][formatting][links]") {
    zinc::ui::InlineRichText rt;
    const auto parsed = rt.parse(QStringLiteral("See <a href='zinc://page/child'>Child</a>"));
    const auto reconcile = [&](const QString& before, const QString& after, const QVariantMap& state) {
        return rt.reconcileTextChange(before, after, runsFrom(state), state.value("typingAttrs").toMap(), after.size());
    };
    QVariantMap start = parsed;
    start.insert(QStringLiteral("typingAttrs"), rt.attrsAt(runsFrom(parsed), 9));

    // One space still belongs to the title, since page titles can contain spaces.
    const auto oneSpace = reconcile(QStringLiteral("See Child"), QStringLiteral("See Child "), start);
    REQUIRE(rt.serialize(QStringLiteral("See Child "), runsFrom(oneSpace)) ==
            QStringLiteral("See <a href='zinc://page/child'>Child </a>"));

    // The second space ends the link: both spaces and everything typed after are plain text.
    const auto twoSpaces = reconcile(QStringLiteral("See Child "), QStringLiteral("See Child  "), oneSpace);
    const auto typed = reconcile(QStringLiteral("See Child  "), QStringLiteral("See Child  more"), twoSpaces);
    REQUIRE(rt.serialize(QStringLiteral("See Child  more"), runsFrom(typed)) ==
            QStringLiteral("See <a href='zinc://page/child'>Child</a>  more"));
    REQUIRE(twoSpaces.value("typingAttrs").toMap().value("href").toString().isEmpty());
}

TEST_CASE("InlineRichText: two spaces inside a link title keep the link", "[qml][formatting][links]") {
    zinc::ui::InlineRichText rt;
    const auto parsed = rt.parse(QStringLiteral("<a href='zinc://page/child'>Ab cd</a>"));
    // Typing a second space next to the existing one in the middle of the title.
    const auto midTitle = rt.reconcileTextChange(QStringLiteral("Ab cd"), QStringLiteral("Ab  cd"),
                                                 runsFrom(parsed), rt.attrsAt(runsFrom(parsed), 3), 4);
    REQUIRE(rt.serialize(QStringLiteral("Ab  cd"), runsFrom(midTitle)) ==
            QStringLiteral("<a href='zinc://page/child'>Ab  cd</a>"));
}

TEST_CASE("InlineRichText: parse strips supported tags and returns runs", "[qml][formatting]") {
    zinc::ui::InlineRichText rt;

    const auto parsed =
        rt.parse(QStringLiteral("<span style='font-family: \"DejaVu Sans\"; font-size: 12pt;'>Hi</span> there"));

    REQUIRE(textFrom(parsed) == QStringLiteral("Hi there"));

    const auto runs = runsFrom(parsed);
    REQUIRE(runs.size() >= 2);

    const auto first = runs[0].toMap();
    REQUIRE(first.value("start").toInt() == 0);
    REQUIRE(first.value("end").toInt() == 2);
    const auto attrs = first.value("attrs").toMap();
    REQUIRE(attrs.value("fontFamily").toString() == QStringLiteral("DejaVu Sans"));
    REQUIRE(attrs.value("fontPointSize").toInt() == 12);
}

TEST_CASE("InlineRichText: serialize preserves spans via HTML tags", "[qml][formatting]") {
    zinc::ui::InlineRichText rt;

    const auto parsed = rt.parse(QStringLiteral("<span style='font-family: \"DejaVu Sans\";'>Hi</span>"));
    const auto out = rt.serialize(textFrom(parsed), runsFrom(parsed));

    REQUIRE(out.contains(QStringLiteral("<span style='")));
    REQUIRE(out.contains(QStringLiteral("font-family:")));
    REQUIRE(out.contains(QStringLiteral("Hi")));
    REQUIRE(out.contains(QStringLiteral("</span>")));
}

TEST_CASE("InlineRichText: reconcileTextChange keeps formatting on insertion", "[qml][formatting]") {
    zinc::ui::InlineRichText rt;

    const auto parsed = rt.parse(QStringLiteral("<span style='font-family: \"DejaVu Sans\";'>Hi</span>"));
    const auto beforeText = textFrom(parsed);
    const auto beforeRuns = runsFrom(parsed);

    const auto afterText = QStringLiteral("Hi!");
    const auto reconciled =
        rt.reconcileTextChange(beforeText, afterText, beforeRuns, /*typingAttrs=*/{}, /*cursorPosition=*/3);

    const auto outRuns = runsFrom(reconciled);
    const auto out = rt.serialize(afterText, outRuns);
    REQUIRE(out.contains(QStringLiteral("Hi!")));
    REQUIRE(out.contains(QStringLiteral("font-family")));
}

TEST_CASE("InlineRichText: applyFormat toggles bold for selection", "[qml][formatting]") {
    zinc::ui::InlineRichText rt;

    const auto parsed = rt.parse(QStringLiteral("hello"));
    const auto out = rt.applyFormat(textFrom(parsed),
                                    runsFrom(parsed),
                                    /*selectionStart=*/0,
                                    /*selectionEnd=*/5,
                                    /*cursorPosition=*/5,
                                    formatBoldToggle(),
                                    /*typingAttrs=*/{});

    const auto s = rt.serialize(out.value("text").toString(), out.value("runs").toList());
    REQUIRE(s == QStringLiteral("**hello**"));
}

TEST_CASE("InlineRichText: applyFormat toggles italic for selection", "[qml][formatting]") {
    zinc::ui::InlineRichText rt;

    QVariantMap italicToggle;
    italicToggle.insert(QStringLiteral("type"), QStringLiteral("italic"));
    italicToggle.insert(QStringLiteral("toggle"), true);

    const auto parsed = rt.parse(QStringLiteral("hello"));
    const auto out = rt.applyFormat(textFrom(parsed),
                                    runsFrom(parsed),
                                    /*selectionStart=*/0,
                                    /*selectionEnd=*/5,
                                    /*cursorPosition=*/5,
                                    italicToggle,
                                    /*typingAttrs=*/{});

    const auto s = rt.serialize(out.value("text").toString(), out.value("runs").toList());
    REQUIRE(s == QStringLiteral("*hello*"));
}

TEST_CASE("InlineRichText: applyFormat updates typing attrs without selection", "[qml][formatting]") {
    zinc::ui::InlineRichText rt;

    const auto parsed = rt.parse(QStringLiteral("hello"));
    const auto out = rt.applyFormat(textFrom(parsed),
                                    runsFrom(parsed),
                                    /*selectionStart=*/2,
                                    /*selectionEnd=*/2,
                                    /*cursorPosition=*/2,
                                    formatFontFamily(QStringLiteral("DejaVu Sans")),
                                    /*typingAttrs=*/{});

    const auto typing = out.value(QStringLiteral("typingAttrs")).toMap();
    REQUIRE(typing.value(QStringLiteral("fontFamily")).toString() == QStringLiteral("DejaVu Sans"));
}

TEST_CASE("InlineRichText: serialize and parse preserve anchor href runs", "[qml][formatting][links]") {
    zinc::ui::InlineRichText rt;

    QVariantMap attrs;
    attrs.insert(QStringLiteral("href"), QStringLiteral("zinc://page/page-1"));

    QVariantMap run;
    run.insert(QStringLiteral("start"), 0);
    run.insert(QStringLiteral("end"), 5);
    run.insert(QStringLiteral("attrs"), attrs);

    QVariantList runs;
    runs.append(run);

    const auto markup = rt.serialize(QStringLiteral("Child"), runs);
    REQUIRE(markup.contains(QStringLiteral("<a href='zinc://page/page-1'>")));

    const auto parsed = rt.parse(markup);
    REQUIRE(textFrom(parsed) == QStringLiteral("Child"));

    const auto parsedRuns = runsFrom(parsed);
    REQUIRE(parsedRuns.size() == 1);
    REQUIRE(hrefFrom(parsedRuns[0].toMap()) == QStringLiteral("zinc://page/page-1"));
}

TEST_CASE("InlineRichText: parse understands markdown bold and italic", "[qml][formatting]") {
    zinc::ui::InlineRichText rt;

    const auto parsed = rt.parse(QStringLiteral("**Bold** and *italic*"));
    REQUIRE(textFrom(parsed) == QStringLiteral("Bold and italic"));

    const auto runs = runsFrom(parsed);
    REQUIRE(runs.size() >= 3);

    const auto boldRun = runs[0].toMap();
    REQUIRE(boldRun.value(QStringLiteral("start")).toInt() == 0);
    REQUIRE(boldRun.value(QStringLiteral("end")).toInt() == 4);
    REQUIRE(boldRun.value(QStringLiteral("attrs")).toMap().value(QStringLiteral("bold")).toBool());

    const auto italicRun = runs[2].toMap();
    REQUIRE(italicRun.value(QStringLiteral("start")).toInt() == 9);
    REQUIRE(italicRun.value(QStringLiteral("end")).toInt() == 15);
    REQUIRE(italicRun.value(QStringLiteral("attrs")).toMap().value(QStringLiteral("italic")).toBool());
}

TEST_CASE("InlineRichText: insertLink returns label text with href run", "[qml][formatting][links]") {
    zinc::ui::InlineRichText rt;

    const auto out = rt.insertLink(QStringLiteral("Parent "), QVariantList{}, 7, 7,
                                   QStringLiteral("Child"), QStringLiteral("zinc://page/page-2"));

    REQUIRE(out.value(QStringLiteral("text")).toString() == QStringLiteral("Parent Child"));

    const auto runs = out.value(QStringLiteral("runs")).toList();
    REQUIRE(runs.size() >= 2);

    bool foundLink = false;
    for (const auto& entry : runs) {
        const auto run = entry.toMap();
        if (hrefFrom(run) == QStringLiteral("zinc://page/page-2")) {
            REQUIRE(run.value(QStringLiteral("start")).toInt() == 7);
            REQUIRE(run.value(QStringLiteral("end")).toInt() == 12);
            foundLink = true;
        }
    }
    REQUIRE(foundLink);
}

TEST_CASE("InlineRichText: replaceLinkWithMarkdown expands a live link back to markdown", "[qml][formatting][links]") {
    zinc::ui::InlineRichText rt;

    const auto linked = rt.insertLink(QStringLiteral("Parent "), QVariantList{}, 7, 7,
                                      QStringLiteral("Child"), QStringLiteral("zinc://page/page-3"));
    const auto out = rt.replaceLinkWithMarkdown(linked.value(QStringLiteral("text")).toString(),
                                                linked.value(QStringLiteral("runs")).toList(),
                                                9);

    REQUIRE(out.value(QStringLiteral("text")).toString() ==
            QStringLiteral("Parent [Child](zinc://page/page-3)"));

    const auto link = rt.linkAt(out.value(QStringLiteral("runs")).toList(), 10);
    REQUIRE(link.value(QStringLiteral("href")).toString().isEmpty());
}

TEST_CASE("InlineRichText: imported Markdown links stay live in editable text", "[qml][formatting][links][importedlinks]") {
    zinc::ui::InlineRichText rt;
    QString markup, expected, href;
    SECTION("Notion page link") {
        markup = "See [Child](zinc://page/child) next";
        expected = "See Child next";
        href = "zinc://page/child";
    }
    SECTION("URL with parentheses and a title") {
        markup = "See [Child](https://example.com/a_(b) \"Title\") next";
        expected = "See Child next";
        href = "https://example.com/a_(b)";
    }
    SECTION("Unicode and entities") {
        markup = QString::fromUtf8("前 [Child & **bold**](https://example.com/?a=1&b=2) 後");
        expected = QString::fromUtf8("前 Child & bold 後");
        href = "https://example.com/?a=1&b=2";
    }
    SECTION("Multiple links across lines") {
        markup = "See [Child](https://example.com)\n[Other](https://other.example)";
        expected = "See Child\nOther";
        href = "https://example.com";
    }
    const auto parsed = rt.parse(markup);
    REQUIRE(textFrom(parsed) == expected);
    const int pos = expected.indexOf("Child") + 1;
    REQUIRE(rt.linkAt(runsFrom(parsed), pos).value("href").toString() == href);
    const auto saved = rt.serialize(expected, runsFrom(parsed));
    INFO(saved.toStdString());
    INFO(textFrom(rt.parse(saved)).toStdString());
    REQUIRE(textFrom(rt.parse(saved)) == expected);
    REQUIRE(rt.linkAt(runsFrom(rt.parse(saved)), pos).value("href").toString() == href);
    const auto editable = rt.replaceLinkWithMarkdown(expected, runsFrom(parsed), pos);
    REQUIRE(textFrom(editable).contains("[Child"));
    REQUIRE(rt.linkAt(runsFrom(editable), pos).value("href").toString().isEmpty());
}

TEST_CASE("InlineRichText: incomplete and escaped Markdown links stay literal", "[qml][formatting][links][importedlinks]") {
    zinc::ui::InlineRichText rt;
    for (const auto& markup : {QStringLiteral("[unfinished](https://example.com"),
                              QStringLiteral("\\[example](https://example.com)"),
                              QStringLiteral("![image](https://example.com/image.png)")}) {
        REQUIRE(textFrom(rt.parse(markup)) == markup);
    }
}
