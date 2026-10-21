#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <QVariant>
#include <memory>
#include "ui/qml_types.hpp"

namespace {

std::unique_ptr<QObject> createCatalogHost(QQmlEngine& engine, const QByteArray& body) {
    QQmlComponent component(&engine);
    component.setData(
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/components/PageIconCatalog.js\" as Catalog\n"
        "QtObject {\n" + body + "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageIconCatalogHost.qml")));
    QStringList errors;
    for (const auto& error : component.errors()) errors.append(error.toString());
    INFO(errors.join('\n').toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

} // namespace

TEST_CASE("QML: PageIconCatalog has unique, named icons in every category", "[qml][pageicons]") {
    QQmlEngine engine;
    auto root = createCatalogHost(engine,
        "  property int categoryCount: Catalog.categories.length\n"
        "  property int iconCount: Catalog.allIcons().length\n"
        "  property int uniqueCount: Catalog.allIcons().map(i => i.icon).filter((v, i, a) => a.indexOf(v) === i).length\n"
        "  property bool allNamed: Catalog.allIcons().every(i => i.name.length > 0 && i.keywords.length > 0)\n"
        "  property bool everyCategoryHasGlyph: Catalog.categories.every(c => c.glyph.length > 0 && c.icons.length >= 12)\n"
        "  property string defaultIcon: Catalog.defaultIcon\n");
    REQUIRE(root);
    CHECK(root->property("categoryCount").toInt() >= 6);
    CHECK(root->property("iconCount").toInt() >= 100);
    CHECK(root->property("uniqueCount").toInt() == root->property("iconCount").toInt());
    CHECK(root->property("allNamed").toBool());
    CHECK(root->property("everyCategoryHasGlyph").toBool());
    CHECK(root->property("defaultIcon").toString() == QStringLiteral("📄"));
}

TEST_CASE("QML: PageIconCatalog search matches names and keywords across categories", "[qml][pageicons]") {
    QQmlEngine engine;
    auto root = createCatalogHost(engine,
        "  property var rocket: Catalog.search(\"launch\").map(i => i.icon)\n"
        "  property var calendar: Catalog.search(\"  CALENDAR \").map(i => i.icon)\n"
        "  property int none: Catalog.search(\"zzzz-no-match\").length\n"
        "  property int empty: Catalog.search(\"\").length\n"
        "  property string name: Catalog.iconName(\"🚀\")\n"
        "  property string unknownName: Catalog.iconName(\"🦖🦖\")\n");
    REQUIRE(root);
    CHECK(root->property("rocket").toStringList().contains(QStringLiteral("🚀")));
    CHECK(root->property("calendar").toStringList().contains(QStringLiteral("📅")));
    CHECK(root->property("none").toInt() == 0);
    CHECK(root->property("empty").toInt() == 0);
    CHECK(root->property("name").toString() == QStringLiteral("Rocket"));
    CHECK(root->property("unknownName").toString().isEmpty());
}

TEST_CASE("QML: PageIconCatalog recents are most-recent-first, unique, and capped", "[qml][pageicons]") {
    QQmlEngine engine;
    auto root = createCatalogHost(engine,
        "  property var start: [\"📝\", \"🚀\", \"📅\"]\n"
        "  property var bumped: Catalog.withRecent(start, \"🚀\", 8)\n"
        "  property var added: Catalog.withRecent(start, \"💡\", 3)\n"
        "  property var ignored: Catalog.withRecent(start, \"\", 8)\n"
        "  property var fromJunk: Catalog.parseRecents(\"not json\")\n"
        "  property var fromJson: Catalog.parseRecents('[\"📝\", 4, \"🚀\"]')\n");
    REQUIRE(root);
    CHECK(root->property("start").toStringList() == QStringList({QStringLiteral("📝"), QStringLiteral("🚀"), QStringLiteral("📅")}));
    CHECK(root->property("bumped").toStringList() == QStringList({QStringLiteral("🚀"), QStringLiteral("📝"), QStringLiteral("📅")}));
    CHECK(root->property("added").toStringList() == QStringList({QStringLiteral("💡"), QStringLiteral("📝"), QStringLiteral("🚀")}));
    CHECK(root->property("ignored").toStringList().size() == 3);
    CHECK(root->property("fromJunk").toStringList().isEmpty());
    CHECK(root->property("fromJson").toStringList() == QStringList({QStringLiteral("📝"), QStringLiteral("🚀")}));
}

TEST_CASE("QML: PageIconSelectorPopup searches, selects, and remembers recent icons", "[qml][pageicons]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 800; height: 600; visible: true
            property string chosen: ""
            property alias picker: picker
            Item { id: anchorItem; x: 100; y: 80; width: 36; height: 40 }
            PageIconSelectorPopup {
                id: picker
                currentIcon: "📝"
                onIconSelected: function(icon) { chosen = icon }
            }
            function openPicker() { picker.openNear(anchorItem) }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageIconPickerHost.qml")));
    QStringList errors;
    for (const auto& error : component.errors()) errors.append(error.toString());
    INFO(errors.join('\n').toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* picker = host->property("picker").value<QObject*>();
    REQUIRE(picker);

    QMetaObject::invokeMethod(host.get(), "openPicker");
    QTest::qWait(300);
    CHECK(picker->property("opened").toBool());
    CHECK(picker->property("selectedCategory").toString() == QStringLiteral("essentials"));
    CHECK(picker->property("visibleIcons").toList().size() >= 12);
    // Popup opens beside the anchor, not at the window origin.
    CHECK(picker->property("y").toReal() >= 80);

    picker->setProperty("searchText", QStringLiteral("rocket"));
    const auto results = picker->property("visibleIcons").toList();
    REQUIRE(results.size() >= 1);
    CHECK(results.first().toMap().value(QStringLiteral("icon")).toString() == QStringLiteral("🚀"));

    picker->setProperty("searchText", QStringLiteral("zzzz-none"));
    CHECK(picker->property("visibleIcons").toList().isEmpty());

    QMetaObject::invokeMethod(picker, "choose", Q_ARG(QVariant, QStringLiteral("🚀")));
    QTest::qWait(300);
    CHECK(host->property("chosen").toString() == QStringLiteral("🚀"));
    CHECK_FALSE(picker->property("opened").toBool());
    CHECK(picker->property("recents").toStringList().value(0) == QStringLiteral("🚀"));

    // Reopening with recents present lands on the Recent tab.
    QMetaObject::invokeMethod(host.get(), "openPicker");
    QTest::qWait(300);
    CHECK(picker->property("selectedCategory").toString() == QStringLiteral("recent"));
    CHECK(picker->property("searchText").toString().isEmpty());
}
