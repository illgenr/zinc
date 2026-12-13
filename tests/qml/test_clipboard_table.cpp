#include <catch2/catch_test_macros.hpp>

#include <QClipboard>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QUrl>

#include <memory>

#include "ui/Clipboard.hpp"
#include "ui/ClipboardTable.hpp"
#include "ui/qml_types.hpp"

namespace {

using zinc::ui::clipboard_table::HtmlTableKind;
using zinc::ui::clipboard_table::format_html_table;
using zinc::ui::clipboard_table::format_tsv_table;
using zinc::ui::clipboard_table::parse_html_table;
using zinc::ui::clipboard_table::parse_tsv_table;
using zinc::ui::clipboard_table::table_rows_to_json;

void registerTypesOnce() {
    static bool registered = false;
    if (registered) return;
    zinc::ui::registerQmlTypes();
    registered = true;
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

QImage makeTestImage() {
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::red);
    return image;
}

QList<QStringList> parseRowsJson(const QString& json) {
    QList<QStringList> out;
    const auto doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isObject()) return out;
    const auto rows = doc.object().value(QStringLiteral("rows")).toArray();
    for (const auto& rowVal : rows) {
        QStringList row;
        for (const auto& cellVal : rowVal.toArray()) {
            row.append(cellVal.toString());
        }
        out.append(row);
    }
    return out;
}

QString realisticCalcHtml() {
    return QStringLiteral(
        "<!DOCTYPE html>\n"
        "<html>\n"
        "<head>\n"
        "<meta http-equiv=\"content-type\" content=\"text/html; charset=utf-8\"/>\n"
        "<title>Calc</title>\n"
        "<style type=\"text/css\">body { font-size: 10pt; }</style>\n"
        "</head>\n"
        "<body>\n"
        "<table cellspacing=\"0\" border=\"0\">\n"
        "<colgroup width=\"85\"></colgroup>\n"
        "<colgroup width=\"85\"></colgroup>\n"
        "<tr>\n"
        "  <td><b>Item &amp; Co</b></td>\n"
        "  <td>Price (&euro;)</td>\n"
        "</tr>\n"
        "<tr>\n"
        "  <td>Line 1<br>Line 2</td>\n"
        "  <td sdval=\"42.5\" sdnum=\"1033;\"><font color=\"#000000\">42.5&nbsp;&#x20AC;</font></td>\n"
        "</tr>\n"
        "<tr>\n"
        "  <td><br></td>\n"
        "  <td>&lt;tag&gt; &quot;ok&quot; &#39;hi&#39;<br></td>\n"
        "</tr>\n"
        "</table>\n"
        "</body>\n"
        "</html>\n");
}

void setCalcClipboard(const QString& html, const QString& tsv, bool includeImage = true) {
    auto* mime = new QMimeData();
    mime->setHtml(html);
    mime->setText(tsv);
    if (includeImage) {
        mime->setImageData(makeTestImage());
    }
    QGuiApplication::clipboard()->setMimeData(mime);
}

std::unique_ptr<QObject> createBlockEditorHost(QQmlEngine& engine) {
    registerTypesOnce();
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import zinc\n"
        "import \"qrc:/qt/qml/zinc/qml/components\"\n"
        "Item {\n"
        "  width: 800; height: 600\n"
        "  property alias editor: ed\n"
        "  property alias model: ed.blocksModel\n"
        "  BlockEditor {\n"
        "    id: ed\n"
        "    anchors.fill: parent\n"
        "    pageId: \"test-page\"\n"
        "    readOnly: false\n"
        "  }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ClipboardTableEditorHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

std::unique_ptr<QQuickWindow> createTableWindow(QQmlEngine& engine, const QString& contentJson) {
    registerTypesOnce();
    QQmlComponent component(&engine);
    const QByteArray qml =
        QByteArray("import QtQuick\n"
                   "import zinc\n"
                   "import \"qrc:/qt/qml/zinc/qml/components/blocks\"\n"
                   "Window {\n"
                   "  id: win\n"
                   "  width: 800; height: 600\n"
                   "  visible: true\n"
                   "  property alias table: tbl\n"
                   "  TableBlock {\n"
                   "    id: tbl\n"
                   "    objectName: \"tableBlock\"\n"
                   "    width: 600\n"
                   "    content: ") +
        QJsonDocument(QJsonArray{contentJson}).toJson(QJsonDocument::Compact).mid(1).chopped(1) +
        QByteArray("\n"
                   "    onContentEdited: function(value) { content = value }\n"
                   "  }\n"
                   "}\n");
    component.setData(qml, QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ClipboardTableWindow.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    auto window = std::unique_ptr<QQuickWindow>(qobject_cast<QQuickWindow*>(component.create()));
    REQUIRE(window);
    window->show();
    REQUIRE(QTest::qWaitForWindowExposed(window.get()));
    return window;
}

QVariant invoke(QObject* object, const char* method, const QVariantList& args = {}) {
    QVariant result;
    bool invoked = false;
    if (args.size() == 3) {
        invoked = QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, result),
                                            Q_ARG(QVariant, args[0]), Q_ARG(QVariant, args[1]),
                                            Q_ARG(QVariant, args[2]));
    } else if (args.size() == 2) {
        invoked = QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, result),
                                            Q_ARG(QVariant, args[0]), Q_ARG(QVariant, args[1]));
    } else if (args.size() == 1) {
        invoked = QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, result),
                                            Q_ARG(QVariant, args[0]));
    } else {
        invoked = QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, result));
    }
    REQUIRE(invoked);
    return result;
}

} // namespace

TEST_CASE("ClipboardTable: parses realistic LibreOffice Calc HTML", "[clipboard][table]") {
    const auto res = parse_html_table(realisticCalcHtml());
    REQUIRE(res.kind == HtmlTableKind::MultiCell);
    REQUIRE(res.rows.size() == 3);
    CHECK(res.rows[0] == QStringList{QStringLiteral("Item & Co"), QStringLiteral("Price (\u20AC)")});
    CHECK(res.rows[1] == QStringList{QStringLiteral("Line 1\nLine 2"), QStringLiteral("42.5 \u20AC")});
    CHECK(res.rows[2] == QStringList{QString(), QStringLiteral("<tag> \"ok\" 'hi'")});
}

TEST_CASE("ClipboardTable: handles thead/tbody, th, colspan, rowspan, implicit close, attrs with >",
          "[clipboard][table]") {
    const QString html = QStringLiteral(
        "<table>"
        "<thead><tr><th colspan=\"2\" data-x=\"a>b\">Header<th>Extra</thead>"
        "<tbody>"
        "<tr><td rowspan=2>Span<td>B1<td>C1"
        "<tr><td>B2<td>C2</tr>"
        "<tr></tr>"
        "</tbody>"
        "</table>");
    const auto res = parse_html_table(html);
    REQUIRE(res.kind == HtmlTableKind::MultiCell);
    REQUIRE(res.rows.size() == 3);
    CHECK(res.rows[0] == QStringList{QStringLiteral("Header"), QString(), QStringLiteral("Extra")});
    CHECK(res.rows[1] == QStringList{QStringLiteral("Span"), QStringLiteral("B1"), QStringLiteral("C1")});
    CHECK(res.rows[2] == QStringList{QString(), QStringLiteral("B2"), QStringLiteral("C2")});
}

TEST_CASE("ClipboardTable: handles nested tables and CF_HTML prefix", "[clipboard][table]") {
    const QString html = QStringLiteral(
        "Version:0.9\r\nStartHTML:00000105\r\nEndHTML:00000300\r\n"
        "<table><tr><td><table><tr><td>In1</td><td>In2</td></tr><tr><td>In3</td></tr></table></td>"
        "<td>Outer</td></tr></table>");
    const auto res = parse_html_table(html);
    REQUIRE(res.kind == HtmlTableKind::MultiCell);
    REQUIRE(res.rows.size() == 1);
    REQUIRE(res.rows[0].size() == 2);
    CHECK(res.rows[0][0] == QStringLiteral("In1 In2\nIn3"));
    CHECK(res.rows[0][1] == QStringLiteral("Outer"));
}

TEST_CASE("ClipboardTable: distinguishes MultiCell, SingleCell, image wrapper, and prose+table HTML",
          "[clipboard][table]") {
    CHECK(parse_html_table(QStringLiteral("<table><tr><td>A</td><td>B</td></tr></table>")).kind ==
          HtmlTableKind::MultiCell);
    CHECK(parse_html_table(QStringLiteral("<table><tr><td>A</td></tr><tr><td>B</td></tr></table>")).kind ==
          HtmlTableKind::MultiCell);

    const auto single = parse_html_table(QStringLiteral("<table><tr><td>42</td></tr></table>"));
    CHECK(single.kind == HtmlTableKind::SingleCell);
    CHECK(single.rows == QList<QStringList>{{QStringLiteral("42")}});

    const auto singleEmpty = parse_html_table(QStringLiteral("<table><tr><td><br></td></tr></table>"));
    CHECK(singleEmpty.kind == HtmlTableKind::SingleCell);
    CHECK(singleEmpty.rows == QList<QStringList>{{QString()}});

    CHECK(parse_html_table(QStringLiteral("<table><tr><td><img src=\"x.png\"></td></tr></table>")).kind ==
          HtmlTableKind::None);
    CHECK(parse_html_table(QStringLiteral("<p>Intro</p><table><tr><td>A</td><td>B</td></tr></table>")).kind ==
          HtmlTableKind::None);
    CHECK(parse_html_table(QStringLiteral(
                               "<table><tr><td>A</td></tr></table><table><tr><td>B</td></tr></table>"))
              .kind == HtmlTableKind::None);
}

TEST_CASE("ClipboardTable: preserves internal blank lines and drops single trailing <br>",
          "[clipboard][table]") {
    const auto res = parse_html_table(
        QStringLiteral("<table><tr><td>a<br><br>b</td><td>hello<br></td></tr></table>"));
    REQUIRE(res.kind == HtmlTableKind::MultiCell);
    CHECK(res.rows[0] == QStringList{QStringLiteral("a\n\nb"), QStringLiteral("hello")});
}

TEST_CASE("ClipboardTable: parses TSV with CRLF, empty cells, quoting, and fallback",
          "[clipboard][table]") {
    SECTION("2x2 with CRLF and trailing newline") {
        const auto rows = parse_tsv_table(QStringLiteral("A\tB\r\n1\t2\r\n"));
        REQUIRE(rows.has_value());
        CHECK(*rows == QList<QStringList>{{QStringLiteral("A"), QStringLiteral("B")},
                                          {QStringLiteral("1"), QStringLiteral("2")}});
    }
    SECTION("empty cells and trailing empty row") {
        const auto rows = parse_tsv_table(QStringLiteral("A\tB\n\t42\n\t\n"));
        REQUIRE(rows.has_value());
        CHECK(*rows == QList<QStringList>{{QStringLiteral("A"), QStringLiteral("B")},
                                          {QString(), QStringLiteral("42")},
                                          {QString(), QString()}});
    }
    SECTION("RFC-4180 quoted multiline cell and escaped quotes") {
        const auto rows = parse_tsv_table(
            QStringLiteral("\"line1\nline2\"\t\"say \"\"hi\"\"\"\nnext\t99\n"));
        REQUIRE(rows.has_value());
        CHECK(*rows == QList<QStringList>{{QStringLiteral("line1\nline2"), QStringLiteral("say \"hi\"")},
                                          {QStringLiteral("next"), QStringLiteral("99")}});
    }
    SECTION("unclosed literal quote falls back to unquoted") {
        const auto rows = parse_tsv_table(QStringLiteral("\"inch\t42\nnext\t99\n"));
        REQUIRE(rows.has_value());
        CHECK(*rows == QList<QStringList>{{QStringLiteral("\"inch"), QStringLiteral("42")},
                                          {QStringLiteral("next"), QStringLiteral("99")}});
    }
    SECTION("single row with 3 columns is accepted") {
        const auto rows = parse_tsv_table(QStringLiteral("A\tB\tC"));
        REQUIRE(rows.has_value());
        CHECK(*rows == QList<QStringList>{{QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")}});
    }
    SECTION("ragged rows padded when minCols >= 2") {
        const auto rows = parse_tsv_table(QStringLiteral("A\tB\tC\n1\t2"));
        REQUIRE(rows.has_value());
        CHECK(*rows == QList<QStringList>{{QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")},
                                          {QStringLiteral("1"), QStringLiteral("2"), QString()}});
    }
}

TEST_CASE("ClipboardTable: rejects non-table TSV when allowSmallSingleRow is false",
          "[clipboard][table]") {
    CHECK_FALSE(parse_tsv_table(QStringLiteral("1.\tFirst item"), false).has_value());
    CHECK_FALSE(parse_tsv_table(QStringLiteral("\tfoo();\n\tbar();"), false).has_value());
    CHECK_FALSE(parse_tsv_table(QStringLiteral("fn() {\n\treturn 1;\n}"), false).has_value());
    CHECK_FALSE(parse_tsv_table(QStringLiteral("plain text without tabs"), false).has_value());

    CHECK(parse_tsv_table(QStringLiteral("1.\tFirst item"), true).has_value());
    CHECK(parse_tsv_table(QStringLiteral("A\nB"), true).has_value());
    CHECK(parse_tsv_table(QStringLiteral("42"), true).has_value());
}

TEST_CASE("ClipboardTable: format TSV and HTML round-trip", "[clipboard][table]") {
    const QList<QStringList> rows = {
        {QStringLiteral("a\tb"), QStringLiteral("line1\nline2")},
        {QStringLiteral("say \"hi\""), QStringLiteral("<x> & y")},
    };
    const QString tsv = format_tsv_table(rows);
    const auto reparsedTsv = parse_tsv_table(tsv);
    REQUIRE(reparsedTsv.has_value());
    CHECK(*reparsedTsv == rows);

    const QString html = format_html_table(rows);
    const auto reparsedHtml = parse_html_table(html);
    REQUIRE(reparsedHtml.kind == HtmlTableKind::MultiCell);
    const QList<QStringList> expectedHtmlRows = {
        {QStringLiteral("a b"), QStringLiteral("line1\nline2")},
        {QStringLiteral("say \"hi\""), QStringLiteral("<x> & y")},
    };
    CHECK(reparsedHtml.rows == expectedHtmlRows);

    const QString json = table_rows_to_json(rows);
    CHECK(parseRowsJson(json) == rows);
}

TEST_CASE("Clipboard: suppresses spreadsheet image preview and exposes table APIs",
          "[clipboard][table]") {
    zinc::ui::Clipboard clipboard;

    SECTION("Calc multi-cell HTML + TSV + QImage") {
        setCalcClipboard(realisticCalcHtml(), QStringLiteral("Item & Co\tPrice\nLine 1\t42.5"), true);
        CHECK_FALSE(clipboard.hasImage());
        const auto rows = parseRowsJson(clipboard.tableJson());
        REQUIRE(rows.size() == 3);
        CHECK(rows[0][0] == QStringLiteral("Item & Co"));
    }

    SECTION("Calc single-cell HTML + text + QImage") {
        setCalcClipboard(QStringLiteral("<table><tr><td>42</td></tr></table>"), QStringLiteral("42"), true);
        CHECK_FALSE(clipboard.hasImage());
        CHECK(clipboard.tableJson().isEmpty());
        const auto cellRows = clipboard.tableRowsForCellPaste();
        REQUIRE(cellRows.size() == 1);
        CHECK(cellRows[0].toStringList() == QStringList{QStringLiteral("42")});
    }

    SECTION("pure image and browser Copy Image keep hasImage true") {
        auto* pureImg = new QMimeData();
        pureImg->setImageData(makeTestImage());
        QGuiApplication::clipboard()->setMimeData(pureImg);
        CHECK(clipboard.hasImage());
        CHECK(clipboard.tableJson().isEmpty());

        auto* browserImg = new QMimeData();
        browserImg->setImageData(makeTestImage());
        browserImg->setHtml(QStringLiteral("<img src=\"https://example.com/a.png\">"));
        QGuiApplication::clipboard()->setMimeData(browserImg);
        CHECK(clipboard.hasImage());
        CHECK(clipboard.tableJson().isEmpty());
    }

    SECTION("plain TSV only") {
        auto* mime = new QMimeData();
        mime->setText(QStringLiteral("A\tB\n1\t2\n"));
        QGuiApplication::clipboard()->setMimeData(mime);
        CHECK_FALSE(clipboard.hasImage());
        CHECK(parseRowsJson(clipboard.tableJson()) ==
              QList<QStringList>{{QStringLiteral("A"), QStringLiteral("B")},
                                 {QStringLiteral("1"), QStringLiteral("2")}});
    }

    SECTION("setTableCells round-trip") {
        clipboard.setTableCells({QStringList{QStringLiteral("solo")}});
        CHECK(QGuiApplication::clipboard()->mimeData()->text() == QStringLiteral("solo"));
        CHECK_FALSE(QGuiApplication::clipboard()->mimeData()->hasHtml());

        clipboard.setTableCells({QStringList{QStringLiteral("A"), QStringLiteral("B")},
                                 QStringList{QStringLiteral("1"), QStringLiteral("2")}});
        CHECK(QGuiApplication::clipboard()->mimeData()->hasHtml());
        CHECK(parseRowsJson(clipboard.tableJson()) ==
              QList<QStringList>{{QStringLiteral("A"), QStringLiteral("B")},
                                 {QStringLiteral("1"), QStringLiteral("2")}});
    }
}

TEST_CASE("BlockEditor: pastes Calc HTML and TSV as table blocks and respects code blocks",
          "[qml][clipboard][table]") {
    QQmlEngine engine;
    auto host = createBlockEditorHost(engine);
    auto* editor = host->property("editor").value<QObject*>();
    auto* model = host->property("model").value<QObject*>();
    REQUIRE(editor);
    REQUIRE(model);

    auto appendBlock = [&](const QString& type, const QString& content) {
        QVariantMap row;
        row[QStringLiteral("blockId")] = QStringLiteral("id-%1").arg(model->property("count").toInt());
        row[QStringLiteral("blockType")] = type;
        row[QStringLiteral("content")] = content;
        row[QStringLiteral("depth")] = 0;
        row[QStringLiteral("checked")] = false;
        row[QStringLiteral("collapsed")] = false;
        row[QStringLiteral("language")] = QString();
        row[QStringLiteral("headingLevel")] = 0;
        REQUIRE(QMetaObject::invokeMethod(model, "append", Q_ARG(QVariantMap, row)));
    };

    auto blockAt = [&](int idx) -> QVariantMap {
        QVariantMap result;
        REQUIRE(QMetaObject::invokeMethod(model, "get", Q_RETURN_ARG(QVariantMap, result),
                                          Q_ARG(int, idx)));
        return result;
    };

    SECTION("replaces empty paragraph with Calc table block and undo restores it") {
        appendBlock(QStringLiteral("paragraph"), QString());
        setCalcClipboard(realisticCalcHtml(), QStringLiteral("Item & Co\tPrice\nLine 1\t42.5"), true);

        REQUIRE(invoke(editor, "pasteFromClipboard", {0}).toBool());
        REQUIRE(model->property("count").toInt() == 1);
        const auto blk = blockAt(0);
        CHECK(blk.value(QStringLiteral("blockType")).toString() == QStringLiteral("table"));
        const auto rows = parseRowsJson(blk.value(QStringLiteral("content")).toString());
        REQUIRE(rows.size() == 3);
        CHECK(rows[0][0] == QStringLiteral("Item & Co"));

        REQUIRE(QMetaObject::invokeMethod(model, "undo"));
        REQUIRE(model->property("count").toInt() == 1);
        CHECK(blockAt(0).value(QStringLiteral("blockType")).toString() == QStringLiteral("paragraph"));
        CHECK(blockAt(0).value(QStringLiteral("content")).toString().isEmpty());
    }

    SECTION("inserts table block after non-empty paragraph") {
        appendBlock(QStringLiteral("paragraph"), QStringLiteral("Intro"));
        setCalcClipboard(QStringLiteral("<table><tr><td>A</td><td>B</td></tr><tr><td>1</td><td>2</td></tr></table>"),
                         QStringLiteral("A\tB\n1\t2"), true);

        REQUIRE(invoke(editor, "pasteFromClipboard", {0}).toBool());
        REQUIRE(model->property("count").toInt() == 2);
        CHECK(blockAt(0).value(QStringLiteral("content")).toString() == QStringLiteral("Intro"));
        CHECK(blockAt(1).value(QStringLiteral("blockType")).toString() == QStringLiteral("table"));
    }

    SECTION("plain TSV creates table block") {
        appendBlock(QStringLiteral("paragraph"), QString());
        auto* mime = new QMimeData();
        mime->setText(QStringLiteral("H1\tH2\nV1\tV2\n"));
        QGuiApplication::clipboard()->setMimeData(mime);

        REQUIRE(invoke(editor, "pasteFromClipboard", {0}).toBool());
        CHECK(blockAt(0).value(QStringLiteral("blockType")).toString() == QStringLiteral("table"));
        CHECK(parseRowsJson(blockAt(0).value(QStringLiteral("content")).toString()) ==
              QList<QStringList>{{QStringLiteral("H1"), QStringLiteral("H2")},
                                 {QStringLiteral("V1"), QStringLiteral("V2")}});
    }

    SECTION("single-cell Calc clipboard does not paste image or table block") {
        appendBlock(QStringLiteral("paragraph"), QString());
        setCalcClipboard(QStringLiteral("<table><tr><td>42</td></tr></table>"), QStringLiteral("42"), true);

        CHECK_FALSE(invoke(editor, "pasteFromClipboard", {0}).toBool());
        CHECK(model->property("count").toInt() == 1);
        CHECK(blockAt(0).value(QStringLiteral("blockType")).toString() == QStringLiteral("paragraph"));
    }

    SECTION("Calc HTML and TSV return false inside code block") {
        appendBlock(QStringLiteral("code"), QStringLiteral("let x = 1;"));
        setCalcClipboard(realisticCalcHtml(), QStringLiteral("A\tB\n1\t2"), true);
        CHECK_FALSE(invoke(editor, "pasteFromClipboard", {0}).toBool());
        CHECK(model->property("count").toInt() == 1);
        CHECK(blockAt(0).value(QStringLiteral("blockType")).toString() == QStringLiteral("code"));

        auto* tsvOnly = new QMimeData();
        tsvOnly->setText(QStringLiteral("A\tB\n1\t2\n"));
        QGuiApplication::clipboard()->setMimeData(tsvOnly);
        CHECK_FALSE(invoke(editor, "pasteFromClipboard", {0}).toBool());
        CHECK(model->property("count").toInt() == 1);
        CHECK(blockAt(0).value(QStringLiteral("blockType")).toString() == QStringLiteral("code"));
    }
}

TEST_CASE("TableBlock: Ctrl+V pastes and expands cells, Ctrl+C copies selection",
          "[qml][clipboard][table]") {
    QQmlEngine engine;
    auto window = createTableWindow(engine, QStringLiteral("{\"rows\":[[\"A\",\"B\"],[\"C\",\"D\"]]}"));
    auto* table = window->property("table").value<QObject*>();
    REQUIRE(table);

    invoke(table, "selectCell", {1, 1, false});
    QTest::qWait(20);
    setCalcClipboard(
        QStringLiteral("<table><tr><td>1</td><td>2</td><td>3</td></tr>"
                       "<tr><td>4</td><td>5</td><td>6</td></tr></table>"),
        QStringLiteral("1\t2\t3\n4\t5\t6"), true);

    QTest::keyClick(window.get(), Qt::Key_V, Qt::ControlModifier);
    QTest::qWait(20);

    CHECK(table->property("rowCount").toInt() == 3);
    CHECK(table->property("columnCount").toInt() == 4);
    CHECK(invoke(table, "cellText", {0, 0}).toString() == QStringLiteral("A"));
    CHECK(invoke(table, "cellText", {1, 1}).toString() == QStringLiteral("1"));
    CHECK(invoke(table, "cellText", {1, 3}).toString() == QStringLiteral("3"));
    CHECK(invoke(table, "cellText", {2, 1}).toString() == QStringLiteral("4"));
    CHECK(invoke(table, "cellText", {2, 3}).toString() == QStringLiteral("6"));

    invoke(table, "selectCell", {1, 1, false});
    invoke(table, "selectCell", {2, 2, true});
    QTest::keyClick(window.get(), Qt::Key_C, Qt::ControlModifier);
    QTest::qWait(20);

    CHECK(QGuiApplication::clipboard()->text() == QStringLiteral("1\t2\n4\t5"));

    invoke(table, "selectCell", {0, 2, false});
    QTest::keyClick(window.get(), Qt::Key_V, Qt::ControlModifier);
    QTest::qWait(20);

    CHECK(invoke(table, "cellText", {0, 2}).toString() == QStringLiteral("1"));
    CHECK(invoke(table, "cellText", {0, 3}).toString() == QStringLiteral("2"));
    CHECK(invoke(table, "cellText", {1, 2}).toString() == QStringLiteral("4"));
    CHECK(invoke(table, "cellText", {1, 3}).toString() == QStringLiteral("5"));
}

namespace {

QQuickItem* findVisualItem(QQuickItem* parent, const QString& name) {
    if (!parent) return nullptr;
    if (parent->objectName() == name) return parent;
    for (auto* child : parent->childItems()) {
        if (auto* found = findVisualItem(child, name)) return found;
    }
    return nullptr;
}

} // namespace

TEST_CASE("TableBlock: Shift-selected cells support right-click Cut, Copy, Paste, Delete and keep focus",
          "[qml][clipboard][table]") {
    QQmlEngine engine;
    auto window = createTableWindow(
        engine, QStringLiteral("{\"rows\":[[\"A\",\"B\",\"C\"],[\"D\",\"E\",\"F\"]]}"));
    auto* table = window->property("table").value<QObject*>();
    REQUIRE(table);

    auto* menu = table->findChild<QObject*>(QStringLiteral("tableDesignatorsMenu"));
    REQUIRE(menu);
    auto* cutItem = menu->findChild<QObject*>(QStringLiteral("tableCellCut"));
    auto* copyItem = menu->findChild<QObject*>(QStringLiteral("tableCellCopy"));
    auto* pasteItem = menu->findChild<QObject*>(QStringLiteral("tableCellPaste"));
    auto* deleteItem = menu->findChild<QObject*>(QStringLiteral("tableCellDelete"));
    REQUIRE(cutItem);
    REQUIRE(copyItem);
    REQUIRE(pasteItem);
    REQUIRE(deleteItem);

    // Shift+click selects 2x2 range (0,0)..(1,1).
    auto* c00 = findVisualItem(window->contentItem(), QStringLiteral("tableCell_0_0"));
    auto* c11 = findVisualItem(window->contentItem(), QStringLiteral("tableCell_1_1"));
    REQUIRE(c00);
    REQUIRE(c11);
    QTest::mouseClick(window.get(), Qt::LeftButton, Qt::NoModifier,
                      c00->mapToScene(QPointF(c00->width() / 2, c00->height() / 2)).toPoint());
    QTest::mouseClick(window.get(), Qt::LeftButton, Qt::ShiftModifier,
                      c11->mapToScene(QPointF(c11->width() / 2, c11->height() / 2)).toPoint());
    QTest::qWait(20);
    CHECK(table->property("selectionTop").toInt() == 0);
    CHECK(table->property("selectionBottom").toInt() == 1);
    CHECK(table->property("selectionLeft").toInt() == 0);
    CHECK(table->property("selectionRight").toInt() == 1);

    // Right-click inside selection preserves the 2x2 selection and opens menu.
    QTest::mouseClick(window.get(), Qt::RightButton, Qt::NoModifier,
                      c11->mapToScene(QPointF(c11->width() / 2, c11->height() / 2)).toPoint());
    QTest::qWait(20);
    CHECK(menu->property("visible").toBool());
    CHECK(table->property("selectionTop").toInt() == 0);
    CHECK(table->property("selectionBottom").toInt() == 1);
    CHECK(table->property("selectionLeft").toInt() == 0);
    CHECK(table->property("selectionRight").toInt() == 1);

    // Copy via menu.
    REQUIRE(QMetaObject::invokeMethod(copyItem, "triggered"));
    QTest::qWait(20);
    CHECK(QGuiApplication::clipboard()->text() == QStringLiteral("A\tB\nD\tE"));

    // Delete via menu leaves unselected column intact.
    REQUIRE(QMetaObject::invokeMethod(deleteItem, "triggered"));
    QTest::qWait(20);
    CHECK(invoke(table, "cellText", {0, 0}).toString().isEmpty());
    CHECK(invoke(table, "cellText", {0, 1}).toString().isEmpty());
    CHECK(invoke(table, "cellText", {1, 0}).toString().isEmpty());
    CHECK(invoke(table, "cellText", {1, 1}).toString().isEmpty());
    CHECK(invoke(table, "cellText", {0, 2}).toString() == QStringLiteral("C"));
    CHECK(invoke(table, "cellText", {1, 2}).toString() == QStringLiteral("F"));

    // Paste via menu restores the 2x2 selection.
    invoke(table, "selectCell", {0, 0, false});
    REQUIRE(QMetaObject::invokeMethod(pasteItem, "triggered"));
    QTest::qWait(20);
    CHECK(invoke(table, "cellText", {0, 0}).toString() == QStringLiteral("A"));
    CHECK(invoke(table, "cellText", {0, 1}).toString() == QStringLiteral("B"));
    CHECK(invoke(table, "cellText", {1, 0}).toString() == QStringLiteral("D"));
    CHECK(invoke(table, "cellText", {1, 1}).toString() == QStringLiteral("E"));

    // Cut via menu copies and clears.
    QGuiApplication::clipboard()->clear();
    REQUIRE(QMetaObject::invokeMethod(cutItem, "triggered"));
    QTest::qWait(20);
    CHECK(QGuiApplication::clipboard()->text() == QStringLiteral("A\tB\nD\tE"));
    CHECK(invoke(table, "cellText", {0, 0}).toString().isEmpty());
    CHECK(invoke(table, "cellText", {1, 1}).toString().isEmpty());

    // Restore values, open & dismiss right-click menu via Escape, then Ctrl+C and Ctrl+X.
    invoke(table, "selectCell", {0, 0, false});
    QTest::keyClick(window.get(), Qt::Key_V, Qt::ControlModifier);
    QTest::qWait(20);
    QGuiApplication::clipboard()->clear();
    QTest::mouseClick(window.get(), Qt::RightButton, Qt::NoModifier,
                      c11->mapToScene(QPointF(c11->width() / 2, c11->height() / 2)).toPoint());
    QTest::qWait(20);
    REQUIRE(menu->property("visible").toBool());
    QTest::keyClick(window.get(), Qt::Key_Escape);
    QTest::qWait(30);
    CHECK_FALSE(menu->property("visible").toBool());

    QTest::keyClick(window.get(), Qt::Key_C, Qt::ControlModifier);
    QTest::qWait(20);
    CHECK(QGuiApplication::clipboard()->text() == QStringLiteral("A\tB\nD\tE"));

    QGuiApplication::clipboard()->clear();
    QTest::keyClick(window.get(), Qt::Key_X, Qt::ControlModifier);
    QTest::qWait(20);
    CHECK(QGuiApplication::clipboard()->text() == QStringLiteral("A\tB\nD\tE"));
    CHECK(invoke(table, "cellText", {0, 0}).toString().isEmpty());
    CHECK(invoke(table, "cellText", {1, 1}).toString().isEmpty());
}

TEST_CASE("BlockEditor: Shift+Arrow past table edge keeps selection inside table for Ctrl+C/Ctrl+X",
          "[qml][clipboard][table]") {
    QQmlEngine engine;
    registerTypesOnce();
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import zinc\n"
        "import \"qrc:/qt/qml/zinc/qml/components\"\n"
        "Window {\n"
        "  width: 800; height: 600; visible: true\n"
        "  property alias editor: ed\n"
        "  property alias model: ed.blocksModel\n"
        "  BlockEditor {\n"
        "    id: ed\n"
        "    anchors.fill: parent\n"
        "    pageId: \"test-page\"\n"
        "    readOnly: false\n"
        "  }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/TableEdgeSelectionHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    auto window = std::unique_ptr<QQuickWindow>(qobject_cast<QQuickWindow*>(component.create()));
    REQUIRE(window);
    window->show();
    REQUIRE(QTest::qWaitForWindowExposed(window.get()));

    auto* editor = window->property("editor").value<QObject*>();
    auto* model = window->property("model").value<QObject*>();
    REQUIRE(editor);
    REQUIRE(model);

    QVariantMap tableRow;
    tableRow[QStringLiteral("blockId")] = QStringLiteral("tbl-1");
    tableRow[QStringLiteral("blockType")] = QStringLiteral("table");
    tableRow[QStringLiteral("content")] = QStringLiteral("{\"rows\":[[\"A\",\"B\"],[\"C\",\"D\"]]}");
    tableRow[QStringLiteral("depth")] = 0;
    tableRow[QStringLiteral("checked")] = false;
    tableRow[QStringLiteral("collapsed")] = false;
    tableRow[QStringLiteral("language")] = QString();
    tableRow[QStringLiteral("headingLevel")] = 0;
    REQUIRE(QMetaObject::invokeMethod(model, "append", Q_ARG(QVariantMap, tableRow)));

    QVariantMap paraRow;
    paraRow[QStringLiteral("blockId")] = QStringLiteral("p-1");
    paraRow[QStringLiteral("blockType")] = QStringLiteral("paragraph");
    paraRow[QStringLiteral("content")] = QStringLiteral("After table");
    paraRow[QStringLiteral("depth")] = 0;
    paraRow[QStringLiteral("checked")] = false;
    paraRow[QStringLiteral("collapsed")] = false;
    paraRow[QStringLiteral("language")] = QString();
    paraRow[QStringLiteral("headingLevel")] = 0;
    REQUIRE(QMetaObject::invokeMethod(model, "append", Q_ARG(QVariantMap, paraRow)));
    QTest::qWait(50);

    auto* tableItem = findVisualItem(window->contentItem(), QStringLiteral("tableCell_0_0"));
    REQUIRE(tableItem);
    QTest::mouseClick(window.get(), Qt::LeftButton, Qt::NoModifier,
                      tableItem->mapToScene(QPointF(tableItem->width() / 2, tableItem->height() / 2)).toPoint());
    QTest::qWait(30);

    // Shift+Right, then Shift+Down multiple times past bottom row.
    QTest::keyClick(window.get(), Qt::Key_Right, Qt::ShiftModifier);
    QTest::keyClick(window.get(), Qt::Key_Down, Qt::ShiftModifier);
    QTest::keyClick(window.get(), Qt::Key_Down, Qt::ShiftModifier);
    QTest::keyClick(window.get(), Qt::Key_Down, Qt::ShiftModifier);
    QTest::qWait(30);

    CHECK_FALSE(editor->property("hasCrossBlockSelection").toBool());

    QGuiApplication::clipboard()->clear();
    QTest::keyClick(window.get(), Qt::Key_C, Qt::ControlModifier);
    QTest::qWait(20);
    CHECK(QGuiApplication::clipboard()->text() == QStringLiteral("A\tB\nC\tD"));

    QGuiApplication::clipboard()->clear();
    QTest::keyClick(window.get(), Qt::Key_X, Qt::ControlModifier);
    QTest::qWait(20);
    CHECK(QGuiApplication::clipboard()->text() == QStringLiteral("A\tB\nC\tD"));
}
