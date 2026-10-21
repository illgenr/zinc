#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QRegularExpression>
#include <QStringList>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QUrl>
#include <functional>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

void registerTypesOnce() {
    static bool registered = false;
    if (registered) return;
    zinc::ui::registerQmlTypes();
    registered = true;
}

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    return QString::fromUtf8(file.readAll());
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

std::unique_ptr<QObject> create(QQmlEngine& engine, const QByteArray& qml, const char* name) {
    QQmlComponent component(&engine);
    component.setData(qml, QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/%1.qml").arg(QString::fromLatin1(name))));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    return root;
}

} // namespace

TEST_CASE("QML: Layout padding scales tree rows and mobile controls", "[qml][theme][layout]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto root = create(engine, QByteArrayLiteral(
        "import QtQuick\n"
        "import zinc\n"
        "QtObject {\n"
        "    function sizes(padding, scale) {\n"
        "        ThemeManager.setLayoutPadding(padding)\n"
        "        ThemeManager.setFontScale(scale)\n"
        "        return [ThemeManager.treeRowHeight, ThemeManager.mobileControlHeight]\n"
        "    }\n"
        "    function measure() {\n"
        "        const result = {\n"
        "            defaultPadding: ThemeManager.layoutPadding === ThemeManager.LayoutPadding.Normal,\n"
        "            normal: sizes(ThemeManager.LayoutPadding.Normal, ThemeManager.FontScale.Medium),\n"
        "            compact: sizes(ThemeManager.LayoutPadding.Compact, ThemeManager.FontScale.Medium),\n"
        "            wide: sizes(ThemeManager.LayoutPadding.Wide, ThemeManager.FontScale.Medium),\n"
        "            small: sizes(ThemeManager.LayoutPadding.Normal, ThemeManager.FontScale.ExtraSmall),\n"
        "            large: sizes(ThemeManager.LayoutPadding.Normal, ThemeManager.FontScale.ExtraLarge)\n"
        "        }\n"
        "        sizes(ThemeManager.LayoutPadding.Normal, ThemeManager.FontScale.Medium)\n"
        "        return result\n"
        "    }\n"
        "}\n"), "LayoutPaddingHost");

    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(root.get(), "measure", Q_RETURN_ARG(QVariant, result)));
    const auto map = result.toMap();
    const auto at = [&](const char* key, int i) { return map.value(QString::fromLatin1(key)).toList().value(i).toInt(); };

    REQUIRE(map.value(QStringLiteral("defaultPadding")).toBool());
    // Normal padding at medium size keeps 28px desktop rows; mobile rows are tighter than the old 44px,
    // and wide padding restores roughly that height.
    CHECK(at("normal", 0) == 28);
    CHECK(at("normal", 1) == 36);
    CHECK(at("wide", 1) == 44);
    for (int i = 0; i < 2; ++i) {
        CHECK(at("compact", i) < at("normal", i));
        CHECK(at("wide", i) > at("normal", i));
        CHECK(at("small", i) < at("normal", i));
        CHECK(at("large", i) > at("normal", i));
    }
}

TEST_CASE("QML: ChevronIcon draws without font glyphs", "[qml][theme][layout]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto root = create(engine, QByteArrayLiteral(
        "import QtQuick\n"
        "import zinc\n"
        "Item {\n"
        "    property alias up: upIcon\n"
        "    property alias down: downIcon\n"
        "    ChevronIcon { id: upIcon; direction: \"up\" }\n"
        "    ChevronIcon { id: downIcon; direction: \"down\" }\n"
        "}\n"), "ChevronIconHost");

    auto* up = root->property("up").value<QObject*>();
    auto* down = root->property("down").value<QObject*>();
    REQUIRE(up);
    REQUIRE(down);
    CHECK(up->property("rotation").toReal() == 0.0);
    CHECK(down->property("rotation").toReal() == 180.0);
    CHECK(up->property("source").toUrl().toString().endsWith(QStringLiteral("chevron-up.svg")));
    REQUIRE(QFile::exists(QStringLiteral(":/qt/qml/zinc/src/assets/chevron-up.svg")));
}

TEST_CASE("QML: Mobile layout uses theme-driven sizing", "[qml][theme][layout][sidebar]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());
    const auto togglePos = main.indexOf(QStringLiteral("objectName: \"mobileSidebarActionsToggleButton\""));
    REQUIRE(togglePos >= 0);
    const auto toggle = main.mid(togglePos, 1200);
    CHECK(toggle.contains(QStringLiteral("ChevronIcon {")));
    CHECK(toggle.contains(QStringLiteral("direction: mobileSidebarActionsCollapsed ? \"down\" : \"up\"")));
    CHECK(!toggle.contains(QStringLiteral("▴")));

    const auto treePos = main.indexOf(QStringLiteral("objectName: \"mobilePageTree\""));
    REQUIRE(treePos >= 0);
    CHECK(main.mid(treePos, 1500).contains(QStringLiteral("actionButtonSize: ThemeManager.mobileControlHeight")));

    // The first tree row's inner padding already separates the buttons from the list below,
    // so the actions take no bottom margin and mirror that padding above instead.
    const auto actionsPos = main.indexOf(QStringLiteral("MobileSidebarActions {"));
    REQUIRE(actionsPos >= 0);
    const auto actionsBlock = main.mid(actionsPos, 800);
    CHECK(actionsBlock.contains(QStringLiteral("Layout.bottomMargin: 0")));
    CHECK(!actionsBlock.contains(QStringLiteral("Layout.margins:")));

    const auto actions = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/MobileSidebarActions.qml"));
    CHECK(actions.contains(QStringLiteral("readonly property int _buttonHeight: ThemeManager.mobileControlHeight")));

    const auto tree = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/PageTree.qml"));
    CHECK(!tree.contains(QStringLiteral("Math.max(44, root.actionButtonSize)")));

    const auto general = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/GeneralSettingsPage.qml"));
    CHECK(general.contains(QStringLiteral("label: qsTr(\"Layout Padding\")")));
    CHECK(general.contains(QStringLiteral("ThemeManager.setLayoutPadding(")));
}

TEST_CASE("QML: Tree row contents stay centered in the row highlight", "[qml][theme][layout][pagetree]") {
    registerTypesOnce();
    QQmlEngine engine;
    // Mobile action buttons (mobileControlHeight) are taller than desktop tree rows, as in a narrow window.
    auto root = create(engine, QByteArrayLiteral(
        "import QtQuick\n"
        "import zinc\n"
        "Window {\n"
        "    width: 400; height: 300; visible: true\n"
        "    PageTree { id: tree; anchors.fill: parent; actionsAlwaysVisible: true; actionButtonSize: ThemeManager.mobileControlHeight }\n"
        "    function populate(padding) {\n"
        "        ThemeManager.setLayoutPadding(padding)\n"
        "        tree.rebuildModel([{ pageId: \"a\", notebookId: \"nb\", title: \"Alpha\" }],\n"
        "                          [{ notebookId: \"nb\", name: \"Notebook\" }], { \"notebook:nb\": true })\n"
        "    }\n"
        "}\n"), "TreeRowCenteringHost");
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);

    const auto items = [&]() {
        QList<QQuickItem*> all;
        const std::function<void(QQuickItem*)> walk = [&](QQuickItem* item) {
            all.append(item);
            for (auto* child : item->childItems()) walk(child);
        };
        walk(window->contentItem());
        return all;
    };

    for (const int padding : {0, 1, 2}) {
        INFO("layout padding " << padding);
        REQUIRE(QMetaObject::invokeMethod(root.get(), "populate", Q_ARG(QVariant, padding)));
        QTest::qWait(100);
        int checkedRows = 0;
        for (auto* item : items()) {
            if (!item->objectName().startsWith(QStringLiteral("pageTreeTitleText_")) || !item->isVisible()) continue;
            QQuickItem* background = item->parentItem();
            while (background && background->objectName() != QStringLiteral("pageTree_rowBackground"))
                background = background->parentItem();
            REQUIRE(background);
            const auto top = item->mapToItem(background, QPointF(0, 0)).y();
            CHECK(top == 0.0);
            CHECK(item->height() == background->height());
            ++checkedRows;
        }
        CHECK(checkedRows == 2);
    }
    REQUIRE(QMetaObject::invokeMethod(root.get(), "populate", Q_ARG(QVariant, 1)));
}
