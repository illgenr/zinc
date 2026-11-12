#include <catch2/catch_test_macros.hpp>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>

#include "ui/DataStore.hpp"
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QUrl>
#include <QtTest/QTest>
#include <functional>
#include <memory>

#include "ui/MarkdownBlocks.hpp"
#include "ui/qml_types.hpp"

namespace {

void registerTypesOnce() {
    static bool registered = false;
    if (registered) {
        return;
    }
    zinc::ui::registerQmlTypes();
    registered = true;
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    lines.reserve(errors.size());
    for (const auto& error : errors) {
        lines.append(error.toString());
    }
    return lines.join('\n');
}

QJsonObject jsonObject(const QString& text) {
    return QJsonDocument::fromJson(text.toUtf8()).object();
}

// Runs `expression` with Calendar.js imported as `Cal` and returns its JSON-encoded value.
QString evalCalendar(const QString& expression) {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        (QStringLiteral(
             "import QtQuick\n"
             "import \"qrc:/qt/qml/zinc/qml/components/blocks/Calendar.js\" as Cal\n"
             "QtObject {\n"
             "    function run() { return JSON.stringify(") + expression + QStringLiteral(") }\n"
             "}\n")).toUtf8(),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/CalendarJsHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(host.get(), "run", Q_RETURN_ARG(QVariant, result)));
    return result.toString();
}

const char* kOctober =
    R"({"view":"month","year":2026,"month":10,"days":{"2026-10-03":["Dentist","Gym"],"2026-10-31":["Party"]}})";

std::unique_ptr<QObject> createHost(QQmlEngine& engine, const QByteArray& content) {
    QQmlComponent component(&engine);
    component.setData(
        QByteArray(
            "import QtQuick\n"
            "import QtQuick.Controls\n"
            "import zinc\n"
            "import \"qrc:/qt/qml/zinc/qml/components/blocks\"\n"
            "Window {\n"
            "    width: 760; height: 720; visible: true\n"
            "    property alias block: calendar\n"
            "    property int edits: 0\n"
            "    property alias editorStub: editorStub\n"
            "    QtObject {\n"
            "        id: editorStub\n"
            "        property string pageId: \"\"\n"
            "        property string openedPage: \"\"\n"
            "        property string openedDay: \"\"\n"
            "        function navigateToPage(id) { openedPage = id }\n"
            "        function openDatePage(iso) { openedDay = iso }\n"
            "    }\n"
            "    CalendarBlock {\n"
            "        id: calendar\n"
            "        objectName: \"calendar\"\n"
            "        editor: editorStub\n"
            "        width: 720\n"
            "        todayIso: \"2026-10-15\"\n"
            "        content: '") + content + QByteArray("'\n"
            "        onContentEdited: (newContent) => { content = newContent; edits++ }\n"
            "    }\n"
            "}\n"),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/CalendarBlockHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

QObject* blockOf(QObject* host) {
    auto* block = host->findChild<QObject*>(QStringLiteral("calendar"));
    REQUIRE(block);
    return block;
}

QJsonObject blockContent(QObject* block) {
    return jsonObject(block->property("content").toString());
}

void typeText(QWindow* window, const char* text) {
    for (const char* c = text; *c; ++c) QTest::keyClick(window, *c);
}

QQuickItem* findItem(QQuickItem* item, const QString& name) {
    if (!item) return nullptr;
    if (item->objectName() == name) return item;
    for (auto* child : item->childItems()) {
        if (auto* found = findItem(child, name)) return found;
    }
    return nullptr;
}

QQuickItem* requireItem(QObject* root, const QString& name) {
    auto* item = findItem(qobject_cast<QQuickItem*>(root), name);
    INFO(name.toStdString());
    REQUIRE(item);
    return item;
}

} // namespace

TEST_CASE("Calendar.js: month grids match the Markdown tables", "[qml][calendar]") {
    // October 2026 starts on a Thursday: five rows either way, ISO weeks 40-44.
    const auto sunday = QJsonDocument::fromJson(evalCalendar(QStringLiteral(
        "Cal.periods(Cal.create('month', '2026-10-15'))")).toUtf8()).array();
    REQUIRE(sunday.size() == 1);
    const auto weeks = sunday[0].toObject().value("weeks").toArray();
    REQUIRE(weeks.size() == 5);
    const auto firstWeek = weeks[0].toObject();
    REQUIRE(firstWeek.value("number").toInt() == 40);
    REQUIRE(firstWeek.value("days").toArray()[0].toObject().value("iso").toString() == QStringLiteral("2026-09-27"));
    REQUIRE_FALSE(firstWeek.value("days").toArray()[0].toObject().value("inPeriod").toBool());
    REQUIRE(firstWeek.value("days").toArray()[4].toObject().value("day").toInt() == 1);
    REQUIRE(weeks[4].toObject().value("number").toInt() == 44);

    const auto monday = QJsonDocument::fromJson(evalCalendar(QStringLiteral(
        "Cal.periods(Cal.setMondayFirst(Cal.create('month', '2026-10-15'), true))[0].weeks.map(w => w.days[0].iso)"))
        .toUtf8()).array();
    REQUIRE(monday == (QJsonArray{"2026-09-28", "2026-10-05", "2026-10-12", "2026-10-19", "2026-10-26"}));

    // February 2026 starts on Sunday and fills exactly four rows; a year has twelve months.
    REQUIRE(evalCalendar(QStringLiteral("Cal.periods(Cal.create('year', '2026-10-15')).map(p => p.weeks.length)"))
            == QStringLiteral("[5,4,5,5,6,5,5,6,5,5,5,5]"));
    // ISO weeks across the year boundary.
    REQUIRE(evalCalendar(QStringLiteral("[Cal.isoWeekNumber('2026-12-28'), Cal.isoWeekNumber('2027-01-01'), Cal.isoWeekNumber('2027-01-04')]"))
            == QStringLiteral("[53,53,1]"));
}

TEST_CASE("Calendar.js: new calendars cover the current period", "[qml][calendar]") {
    REQUIRE(jsonObject(evalCalendar(QStringLiteral("JSON.parse(Cal.serialize(Cal.create('month', '2026-10-29')))")))
            == jsonObject(R"({"view":"month","year":2026,"month":10,"days":{}})"));
    REQUIRE(jsonObject(evalCalendar(QStringLiteral("JSON.parse(Cal.serialize(Cal.create('week', '2026-10-29')))")))
            == jsonObject(R"({"view":"week","start":"2026-10-25","days":{}})"));
    REQUIRE(jsonObject(evalCalendar(QStringLiteral("JSON.parse(Cal.serialize(Cal.create('year', '2026-10-29')))")))
            == jsonObject(R"({"view":"year","year":2026,"days":{}})"));
}

TEST_CASE("Calendar.js: journal calendars keep their source and scope", "[qml][calendar][journal]") {
    REQUIRE(jsonObject(evalCalendar(QStringLiteral("JSON.parse(Cal.serialize(Cal.create('week', '2026-10-29', 'journal')))")))
            == jsonObject(R"({"view":"week","start":"2026-10-25","source":"journal","days":{}})"));
    REQUIRE(jsonObject(evalCalendar(QStringLiteral(
                "JSON.parse(Cal.serialize(Cal.parse('{\"view\":\"month\",\"year\":2026,\"month\":10,"
                "\"source\":\"journal\",\"scope\":\"page\"}', '2026-10-15')))")))
            == jsonObject(R"({"view":"month","year":2026,"month":10,"source":"journal","scope":"page","days":{}})"));
    // A scope needs the journal; unknown sources keep the items in the calendar.
    REQUIRE(evalCalendar(QStringLiteral(
                "(function() { const c = Cal.parse('{\"source\":\"x\",\"scope\":\"page\"}', '2026-10-15');"
                " return [c.source, c.scope, Cal.isJournal(c)] })()"))
            == QStringLiteral("[\"calendar\",\"all\",false]"));

    // A journal calendar holds no items of its own, so it always browses and changes its week start.
    REQUIRE(evalCalendar(QStringLiteral(
                "(function() {"
                "  const c = Cal.withFields(Cal.insertItem(Cal.create('week', '2026-10-29'), '2026-10-25', 0, 'Brunch').calendar,"
                "                           { source: 'journal' });"
                "  return [Cal.canShift(c), Cal.canSetMondayFirst(c, true), Cal.itemCount(c)];"
                "})()"))
            == QStringLiteral("[true,true,0]"));
}

TEST_CASE("Calendar.js: switching to the journal hands over the calendar's items", "[qml][calendar][journal]") {
    const auto result = jsonObject(evalCalendar(QStringLiteral(
        "(function() {"
        "  let c = Cal.parse('" ) + QString::fromLatin1(R"({"view":"month","year":2026,"month":10,"days":{"2026-10-03":["Dentist","Gym"],"2026-10-31":["Party"]}})")
        + QStringLiteral("', '2026-10-15');"
        "  c = Cal.insertItem(c, '2026-10-04', 0, ' ').calendar;"
        "  const toJournal = Cal.setSource(c, 'journal');"
        "  const back = Cal.setSource(Cal.withFields(toJournal.calendar, { scope: 'page' }), 'calendar');"
        "  return { journal: JSON.parse(Cal.serialize(toJournal.calendar)), moved: toJournal.moved,"
        "           back: JSON.parse(Cal.serialize(back.calendar)), backMoved: back.moved };"
        "})()")));
    REQUIRE(result.value("journal").toObject()
            == jsonObject(R"({"view":"month","year":2026,"month":10,"source":"journal","days":{}})"));
    REQUIRE(result.value("moved").toArray() == QJsonDocument::fromJson(
        R"([{"date":"2026-10-03","text":"Dentist"},{"date":"2026-10-03","text":"Gym"},{"date":"2026-10-31","text":"Party"}])").array());
    REQUIRE(result.value("back").toObject() == jsonObject(R"({"view":"month","year":2026,"month":10,"days":{}})"));
    REQUIRE(result.value("backMoved").toArray().isEmpty());
}

TEST_CASE("Calendar.js: journal entries are grouped by day", "[qml][calendar][journal]") {
    REQUIRE(evalCalendar(QStringLiteral(
                "(function() {"
                "  const byDay = Cal.journalByDay({ pages: { '2026-10-03': 'p1' }, items: ["
                "    { date: '2026-10-03', text: 'A' }, { date: '2026-10-05', text: 'B' }, { date: '2026-10-03', text: 'C' }] });"
                "  return [byDay['2026-10-03'].map(i => i.text), byDay['2026-10-05'].length, Cal.journalByDay(null)];"
                "})()"))
            == QStringLiteral("[[\"A\",\"C\"],1,{}]"));
}

TEST_CASE("Calendar.js: items are added, edited and removed per day", "[qml][calendar]") {
    const auto result = jsonObject(evalCalendar(QStringLiteral(
        "(function() {"
        "  let c = Cal.create('month', '2026-10-15');"
        "  c = Cal.insertItem(c, '2026-10-03', 0, 'Dentist').calendar;"
        "  const second = Cal.insertItem(c, '2026-10-03', 9, 'Gym');"
        "  c = Cal.setItem(second.calendar, '2026-10-03', 1, 'Gym | pool');"
        "  c = Cal.insertItem(c, '2026-10-20', 0, 'Gone').calendar;"
        "  c = Cal.removeItem(c, '2026-10-20', 0);"
        "  const outside = Cal.insertItem(c, '2026-11-01', 0, 'Nope');"
        "  return { content: JSON.parse(Cal.serialize(c)), clamped: second.index, outside: outside.index,"
        "           count: Cal.itemCount(c), canShift: Cal.canShift(c) };"
        "})()")));
    REQUIRE(result.value("content").toObject().value("days").toObject()
            == jsonObject(R"({"2026-10-03":["Dentist","Gym | pool"]})"));
    REQUIRE(result.value("clamped").toInt() == 1);
    REQUIRE(result.value("outside").toInt() == -1);
    REQUIRE(result.value("count").toInt() == 2);
    REQUIRE_FALSE(result.value("canShift").toBool());
}

TEST_CASE("Calendar.js: periods shift only while empty and week starts keep the items", "[qml][calendar]") {
    REQUIRE(evalCalendar(QStringLiteral(
        "[Cal.shift(Cal.create('month', '2026-12-01'), 1), Cal.shift(Cal.create('month', '2026-01-01'), -1)]"
        ".map(c => [c.year, c.month])")) == QStringLiteral("[[2027,1],[2025,12]]"));
    REQUIRE(evalCalendar(QStringLiteral("Cal.shift(Cal.create('week', '2026-10-29'), -1).start"))
            == QStringLiteral("\"2026-10-18\""));
    REQUIRE(evalCalendar(QStringLiteral("Cal.shift(Cal.create('year', '2026-10-29'), 1).year")) == QStringLiteral("2027"));

    // Week views move to the week that starts on the new first day.
    REQUIRE(evalCalendar(QStringLiteral("Cal.setMondayFirst(Cal.create('week', '2026-10-29'), true).start"))
            == QStringLiteral("\"2026-10-26\""));
    REQUIRE(evalCalendar(QStringLiteral(
        "Cal.setMondayFirst(Cal.setMondayFirst(Cal.create('week', '2026-10-29'), true), false).start"))
            == QStringLiteral("\"2026-10-25\""));
    // ... but not when that would drop a day that has items.
    REQUIRE(evalCalendar(QStringLiteral(
        "(function() {"
        "  const c = Cal.insertItem(Cal.create('week', '2026-10-29'), '2026-10-25', 0, 'Brunch').calendar;"
        "  return [Cal.canSetMondayFirst(c, true), Cal.setMondayFirst(c, true).start,"
        "          Cal.canSetMondayFirst(Cal.create('month', '2026-10-29'), true)];"
        "})()")) == QStringLiteral("[false,\"2026-10-25\",true]"));
}

TEST_CASE("Calendar.js: parse falls back to safe defaults", "[qml][calendar]") {
    const auto parsed = jsonObject(evalCalendar(QStringLiteral(
        "Cal.parse('{\"view\":\"decade\",\"year\":-4,\"month\":13,\"start\":\"2026-02-30\","
        "\"days\":{\"bad\":[\"x\"],\"2026-10-02\":[],\"2026-10-03\":[\"A\",7]}}', '2026-10-15')")));
    REQUIRE(parsed.value("view").toString() == QStringLiteral("month"));
    REQUIRE(parsed.value("year").toInt() == 2026);
    REQUIRE(parsed.value("month").toInt() == 10);
    REQUIRE(parsed.value("start").toString() == QStringLiteral("2026-10-11"));
    REQUIRE(parsed.value("days").toObject() == jsonObject(R"({"2026-10-03":["A","7"]})"));
    REQUIRE(evalCalendar(QStringLiteral("Cal.parse('not json', '2026-10-15').view")) == QStringLiteral("\"month\""));
}

TEST_CASE("Calendar.js and MarkdownBlocks agree on the stored calendar", "[qml][calendar][markdown]") {
    // What the block writes survives the Markdown round trip unchanged.
    const auto content = evalCalendar(QStringLiteral(
        "JSON.parse(Cal.serialize(Cal.withFields(Cal.insertItem(Cal.setMondayFirst(Cal.create('week', '2026-10-29'), true),"
        " '2026-11-01', 0, 'Run').calendar, { weekNumbers: true, crossPast: true })))"));
    const auto stored = QString::fromUtf8(QJsonDocument::fromJson(content.toUtf8()).toJson(QJsonDocument::Compact));
    zinc::ui::MarkdownBlocks codec;
    QVariantMap block{{"blockType", "calendar"}, {"content", stored}, {"depth", 0}, {"checked", false},
                      {"collapsed", false}, {"language", QString()}, {"headingLevel", 0}};
    const auto md = codec.serializeContent(QVariantList{block});
    REQUIRE(md.contains(QStringLiteral("| 44 | 26 | 27 | 28 | 29 | 30 | 31 | 1<br>- Run |")));
    const auto parsed = codec.parse(md);
    REQUIRE(parsed.size() == 1);
    REQUIRE(jsonObject(parsed[0].toMap().value("content").toString()) == jsonObject(stored));
}

TEST_CASE("QML: CalendarBlock shows items, crosses out past days and persists options", "[qml][calendar]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine, kOctober);
    REQUIRE(host);
    auto* block = blockOf(host.get());
    QTest::qWait(50);

    REQUIRE(requireItem(block, QStringLiteral("calendarItem_2026-10-03_1"))->property("text").toString() == QStringLiteral("Gym"));
    // Days before today (2026-10-15) are crossed out only once the option is on.
    auto* cross = requireItem(block, QStringLiteral("calendarCross_2026-10-14"));
    REQUIRE_FALSE(cross->isVisible());
    REQUIRE(QMetaObject::invokeMethod(block, "setOption", Q_ARG(QVariant, QStringLiteral("crossPast")), Q_ARG(QVariant, true)));
    REQUIRE(cross->isVisible());
    REQUIRE_FALSE(requireItem(block, QStringLiteral("calendarCross_2026-10-15"))->isVisible());
    REQUIRE(blockContent(block).value("crossPast").toBool());

    // Week numbers add a column; Monday start re-flows the grid.
    REQUIRE(QMetaObject::invokeMethod(block, "setOption", Q_ARG(QVariant, QStringLiteral("weekNumbers")), Q_ARG(QVariant, true)));
    REQUIRE(requireItem(block, QStringLiteral("calendarWeekNumber_0_0"))->property("text").toString() == QStringLiteral("40"));
    REQUIRE(QMetaObject::invokeMethod(block, "setOption", Q_ARG(QVariant, QStringLiteral("mondayFirst")), Q_ARG(QVariant, true)));
    REQUIRE(requireItem(block, QStringLiteral("calendarWeekday_0"))->property("weekday").toInt() == 1);
    const auto content = blockContent(block);
    REQUIRE(content.value("weekNumbers").toBool());
    REQUIRE(content.value("mondayFirst").toBool());
    REQUIRE(content.value("days").toObject() == jsonObject(R"({"2026-10-03":["Dentist","Gym"],"2026-10-31":["Party"]})"));

    // The period cannot change while it holds items.
    REQUIRE_FALSE(requireItem(block, QStringLiteral("calendarNext"))->isVisible());
}

TEST_CASE("QML: CalendarBlock adds and edits day items from the keyboard", "[qml][calendar]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine, kOctober);
    REQUIRE(host);
    auto* block = blockOf(host.get());
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    REQUIRE(window);
    QTest::qWait(50);

    // Add an item to an empty day and type into it.
    REQUIRE(QMetaObject::invokeMethod(block, "addItem", Q_ARG(QVariant, QStringLiteral("2026-10-20"))));
    QTest::qWait(50);
    auto* field = requireItem(block, QStringLiteral("calendarItem_2026-10-20_0"));
    REQUIRE(field->hasActiveFocus());
    typeText(window, "Lunch");
    // Enter on a filled item starts the next one; Enter on an empty one ends the list.
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(50);
    REQUIRE(requireItem(block, QStringLiteral("calendarItem_2026-10-20_1"))->hasActiveFocus());
    typeText(window, "Call");
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(50);
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(50);
    REQUIRE(blockContent(block).value("days").toObject().value("2026-10-20").toArray()
            == (QJsonArray{"Lunch", "Call"}));

    // Backspace on an emptied item removes it and returns to the previous one.
    REQUIRE(QMetaObject::invokeMethod(block, "focusItem", Q_ARG(QVariant, QStringLiteral("2026-10-20")),
                                      Q_ARG(QVariant, 1), Q_ARG(QVariant, true)));
    REQUIRE(requireItem(block, QStringLiteral("calendarItem_2026-10-20_1"))->hasActiveFocus());
    for (int k = 0; k < 4; ++k) QTest::keyClick(window, Qt::Key_Backspace);
    QTest::keyClick(window, Qt::Key_Backspace);
    QTest::qWait(50);
    REQUIRE(blockContent(block).value("days").toObject().value("2026-10-20").toArray() == QJsonArray{"Lunch"});
    REQUIRE(requireItem(block, QStringLiteral("calendarItem_2026-10-20_0"))->hasActiveFocus());
}

TEST_CASE("QML: empty CalendarBlock browses periods", "[qml][calendar]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine, R"({"view":"week","start":"2026-10-25","days":{}})");
    REQUIRE(host);
    auto* block = blockOf(host.get());
    QTest::qWait(50);
    REQUIRE(requireItem(block, QStringLiteral("calendarNext"))->isVisible());
    REQUIRE(QMetaObject::invokeMethod(block, "shiftPeriod", Q_ARG(QVariant, 1)));
    REQUIRE(blockContent(block).value("start").toString() == QStringLiteral("2026-11-01"));
    REQUIRE(requireItem(block, QStringLiteral("calendarDay_2026-11-07")));
}

namespace {

zinc::ui::DataStore* freshStore(QQmlEngine& engine) {
    auto* store = qobject_cast<zinc::ui::DataStore*>(engine.singletonInstance<QObject*>("zinc", "DataStore"));
    REQUIRE(store);
    REQUIRE(store->initialize());
    REQUIRE(store->resetDatabase());
    store->setJournalPathPattern(QString());
    return store;
}

void clickItem(QQuickWindow* window, QQuickItem* item) {
    const auto center = item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center);
}

} // namespace

TEST_CASE("QML: journal CalendarBlock shows day pages and dated notes", "[qml][calendar][journal]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto* store = freshStore(engine);
    REQUIRE(store->appendDailyItem(QStringLiteral("2026-10-20"), QStringLiteral("Dentist")));
    const auto health = store->createPage(QStringLiteral("Health"), QString(), store->defaultNotebookId(), 1, 50);
    REQUIRE(store->savePageContentMarkdown(health, QStringLiteral("- [ ] Blood test 2026-10-21\n")));

    auto host = createHost(engine, R"({"view":"month","year":2026,"month":10,"source":"journal","days":{}})");
    REQUIRE(host);
    auto* block = blockOf(host.get());
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    auto* editor = host->property("editorStub").value<QObject*>();
    REQUIRE(editor);
    QTest::qWait(50);

    REQUIRE(requireItem(block, QStringLiteral("calendarJournalItem_2026-10-20_0"))->property("text").toString()
            == QStringLiteral("Dentist"));
    auto* reference = requireItem(block, QStringLiteral("calendarJournalItem_2026-10-21_0"));
    REQUIRE(reference->property("text").toString() == QStringLiteral("Blood test"));
    // Journal calendars can always browse: the items belong to the notes.
    REQUIRE(requireItem(block, QStringLiteral("calendarNext"))->isVisible());

    // A click on an item opens its page; a click on a day number opens the day's page.
    clickItem(window, reference);
    REQUIRE(editor->property("openedPage").toString() == health);
    clickItem(window, requireItem(block, QStringLiteral("calendarDayLink_2026-10-24")));
    REQUIRE(editor->property("openedDay").toString() == QStringLiteral("2026-10-24"));

    // Typed items go to the day's page; Enter keeps the field open, Enter on an empty field closes it.
    REQUIRE(QMetaObject::invokeMethod(block, "addItem", Q_ARG(QVariant, QStringLiteral("2026-10-22"))));
    QTest::qWait(50);
    auto* field = requireItem(block, QStringLiteral("calendarNewItem_2026-10-22"));
    REQUIRE(field->hasActiveFocus());
    typeText(window, "Gym");
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(50);
    REQUIRE(store->getPageContentMarkdown(store->dailyPageId(QStringLiteral("2026-10-22"))) == QStringLiteral("- Gym\n"));
    REQUIRE(requireItem(block, QStringLiteral("calendarJournalItem_2026-10-22_0"))->property("text").toString()
            == QStringLiteral("Gym"));
    REQUIRE(field->hasActiveFocus());
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(50);
    REQUIRE_FALSE(field->isVisible());
    // The notes changed, not the calendar block.
    REQUIRE(host->property("edits").toInt() == 0);

    // Notes edited elsewhere show up after a short pause.
    REQUIRE(store->savePageContentMarkdown(health, QStringLiteral("- Blood test 2026-10-23\n")));
    QTest::qWait(450);
    REQUIRE(requireItem(block, QStringLiteral("calendarJournalItem_2026-10-23_0")));
    REQUIRE_FALSE(findItem(qobject_cast<QQuickItem*>(block), QStringLiteral("calendarJournalItem_2026-10-21_0")));
}

TEST_CASE("QML: switching a CalendarBlock to the journal moves its items to day pages", "[qml][calendar][journal]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto* store = freshStore(engine);
    auto host = createHost(engine, kOctober);
    REQUIRE(host);
    auto* block = blockOf(host.get());
    QTest::qWait(50);

    REQUIRE(QMetaObject::invokeMethod(block, "setSource", Q_ARG(QVariant, QStringLiteral("journal"))));
    QTest::qWait(50);
    REQUIRE(store->getPageContentMarkdown(store->dailyPageId(QStringLiteral("2026-10-03")))
            == QStringLiteral("- Dentist\n- Gym\n"));
    REQUIRE(store->getPageContentMarkdown(store->dailyPageId(QStringLiteral("2026-10-31"))) == QStringLiteral("- Party\n"));
    const auto content = blockContent(block);
    REQUIRE(content.value("source").toString() == QStringLiteral("journal"));
    REQUIRE(content.value("days").toObject().isEmpty());
    REQUIRE(requireItem(block, QStringLiteral("calendarJournalItem_2026-10-03_1"))->property("text").toString()
            == QStringLiteral("Gym"));
}

namespace {

// A BlockEditor holding `blocks`, given as "type:content" (calendar blocks get kOctober).
std::unique_ptr<QObject> createEditorHost(QQmlEngine& engine, const QStringList& blocks) {
    QByteArray rows;
    for (int i = 0; i < blocks.size(); ++i) {
        const auto type = blocks.at(i).section(QLatin1Char(':'), 0, 0);
        const auto text = blocks.at(i).section(QLatin1Char(':'), 1);
        const QByteArray content = type == QStringLiteral("calendar") ? QByteArray(kOctober) : text.toUtf8();
        rows += QByteArray("        editor.blocksModel.append({ blockId: \"b") + QByteArray::number(i)
                + "\", blockType: \"" + type.toUtf8() + "\", content: '" + content
                + "', depth: 0, checked: false, collapsed: false, language: \"\", headingLevel: 0 })\n";
    }
    QQmlComponent component(&engine);
    component.setData(
        QByteArray("import QtQuick\n"
                   "import QtQuick.Controls\n"
                   "import zinc\n"
                   "ApplicationWindow {\n"
                   "    width: 900; height: 900; visible: true\n"
                   "    BlockEditor { id: editor; objectName: \"blockEditor\"; anchors.fill: parent }\n"
                   "    Component.onCompleted: {\n"
                   "        editor.blocksModel.clear()\n")
            + rows + QByteArray("    }\n}\n"),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/CalendarEditorHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    QTest::qWait(150);
    return root;
}

QVariantMap rowAt(QObject* model, int index) {
    QVariantMap row;
    REQUIRE(QMetaObject::invokeMethod(model, "get", Q_RETURN_ARG(QVariantMap, row), Q_ARG(int, index)));
    return row;
}

QStringList blockTypes(QObject* model) {
    QStringList types;
    const int count = model->property("count").toInt();
    for (int i = 0; i < count; ++i) types.append(rowAt(model, i).value(QStringLiteral("blockType")).toString());
    return types;
}

void focusEditorBlock(QObject* editor, int index, int pos) {
    REQUIRE(QMetaObject::invokeMethod(editor, "focusBlockAt", Q_ARG(QVariant, index), Q_ARG(QVariant, pos)));
    QTest::qWait(50);
}

} // namespace

TEST_CASE("QML: inserting a calendar block can be undone with Ctrl+Z", "[qml][calendar][undo]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto root = createEditorHost(engine, {QStringLiteral("paragraph:")});
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    auto* model = root->findChild<QObject*>(QStringLiteral("blockModel"));
    auto* slashMenu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(editor);
    REQUIRE(model);
    REQUIRE(slashMenu);
    focusEditorBlock(editor, 0, 0);
    editor->setProperty("pendingSlashInline", false);
    editor->setProperty("pendingSlashBlockIndex", 0);
    slashMenu->setProperty("currentBlockIndex", 0);
    const QVariantMap command{{QStringLiteral("type"), QStringLiteral("calendar")},
                              {QStringLiteral("view"), QStringLiteral("month")},
                              {QStringLiteral("label"), QStringLiteral("Calendar")}};
    REQUIRE(QMetaObject::invokeMethod(slashMenu, "commandSelected", Q_ARG(QVariant, command)));
    QTest::qWait(150);
    REQUIRE(blockTypes(model) == QStringList{QStringLiteral("calendar")});

    QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
    QTest::qWait(100);
    REQUIRE(blockTypes(model) == QStringList{QStringLiteral("paragraph")});

    QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
    QTest::qWait(100);
    REQUIRE(blockTypes(model) == QStringList{QStringLiteral("calendar")});
}

TEST_CASE("QML: Backspace at the start of the block below a calendar deletes the calendar", "[qml][calendar][backspace]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto root = createEditorHost(engine, {QStringLiteral("paragraph:Before"), QStringLiteral("calendar"),
                                          QStringLiteral("paragraph:After")});
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    auto* model = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(editor);
    REQUIRE(model);

    SECTION("from a block with text") {
        focusEditorBlock(editor, 2, 0);
        QTest::keyClick(window, Qt::Key_Backspace);
        QTest::qWait(100);
        REQUIRE(blockTypes(model) == QStringList({QStringLiteral("paragraph"), QStringLiteral("paragraph")}));
        REQUIRE(rowAt(model, 1).value(QStringLiteral("content")).toString() == QStringLiteral("After"));
        REQUIRE(rowAt(model, 0).value(QStringLiteral("content")).toString() == QStringLiteral("Before"));

        QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
        QTest::qWait(100);
        REQUIRE(blockTypes(model)
                == QStringList({QStringLiteral("paragraph"), QStringLiteral("calendar"), QStringLiteral("paragraph")}));
    }

    SECTION("from an empty block, which goes first, then the focused calendar") {
        REQUIRE(QMetaObject::invokeMethod(model, "setProperty", Q_ARG(int, 2), Q_ARG(QString, QStringLiteral("content")),
                                          Q_ARG(QVariant, QString())));
        QTest::qWait(50);
        focusEditorBlock(editor, 2, 0);
        QTest::keyClick(window, Qt::Key_Backspace);
        QTest::qWait(150);
        REQUIRE(blockTypes(model) == QStringList({QStringLiteral("paragraph"), QStringLiteral("calendar")}));
        REQUIRE(editor->property("currentBlockIndex").toInt() == 1);

        QTest::keyClick(window, Qt::Key_Backspace);
        QTest::qWait(150);
        REQUIRE(blockTypes(model) == QStringList{QStringLiteral("paragraph")});
    }
}

TEST_CASE("QML: Shift+arrow selection moves past a calendar block", "[qml][calendar][selection]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto root = createEditorHost(engine, {QStringLiteral("paragraph:Before"), QStringLiteral("calendar"),
                                          QStringLiteral("paragraph:After")});
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    auto* editor = root->findChild<QObject*>(QStringLiteral("blockEditor"));
    REQUIRE(editor);

    focusEditorBlock(editor, 0, 0);
    for (int i = 0; i < 4; ++i) {
        QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
        QTest::qWait(50);
    }
    REQUIRE(editor->property("selectionAnchorBlockIndex").toInt() == 0);
    REQUIRE(editor->property("selectionFocusBlockIndex").toInt() == 2);

    for (int i = 0; i < 2; ++i) {
        QTest::keyClick(window, Qt::Key_Up, Qt::ShiftModifier);
        QTest::qWait(50);
    }
    REQUIRE(editor->property("selectionFocusBlockIndex").toInt() == 0);

    // Upwards from below the calendar too.
    REQUIRE(QMetaObject::invokeMethod(editor, "clearCrossBlockSelection"));
    focusEditorBlock(editor, 2, -1);
    for (int i = 0; i < 4; ++i) {
        QTest::keyClick(window, Qt::Key_Up, Qt::ShiftModifier);
        QTest::qWait(50);
    }
    REQUIRE(editor->property("selectionAnchorBlockIndex").toInt() == 2);
    REQUIRE(editor->property("selectionFocusBlockIndex").toInt() == 0);
}

TEST_CASE("QML: the calendar menu deletes the calendar block", "[qml][calendar]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto root = createEditorHost(engine, {QStringLiteral("paragraph:Before"), QStringLiteral("calendar"),
                                          QStringLiteral("paragraph:After")});
    auto* model = root->findChild<QObject*>(QStringLiteral("blockModel"));
    REQUIRE(model);
    // Block delegates aren't QObject children of the editor, so walk the visual tree.
    const std::function<QObject*(QQuickItem*)> findMenu = [&](QQuickItem* item) -> QObject* {
        if (!item) return nullptr;
        if (auto* found = item->findChild<QObject*>(QStringLiteral("calendarMenu"), Qt::FindDirectChildrenOnly)) return found;
        for (auto* child : item->childItems()) {
            if (auto* found = findMenu(child)) return found;
        }
        return nullptr;
    };
    auto* menu = findMenu(qobject_cast<QQuickWindow*>(root.get())->contentItem());
    REQUIRE(menu);
    QObject* deleteItem = nullptr;
    for (int i = 0; i < menu->property("count").toInt() && !deleteItem; ++i) {
        QQuickItem* item = nullptr;
        REQUIRE(QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem*, item), Q_ARG(int, i)));
        if (item && item->objectName() == QStringLiteral("calendarDeleteItem")) deleteItem = item;
    }
    REQUIRE(deleteItem);
    REQUIRE(QMetaObject::invokeMethod(deleteItem, "triggered"));
    QTest::qWait(100);
    REQUIRE(blockTypes(model) == QStringList({QStringLiteral("paragraph"), QStringLiteral("paragraph")}));

    auto* window = qobject_cast<QQuickWindow*>(root.get());
    QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
    QTest::qWait(100);
    REQUIRE(blockTypes(model)
            == QStringList({QStringLiteral("paragraph"), QStringLiteral("calendar"), QStringLiteral("paragraph")}));
}
