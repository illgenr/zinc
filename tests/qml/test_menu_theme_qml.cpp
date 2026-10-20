#include <catch2/catch_test_macros.hpp>

#include <QColor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <memory>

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

} // namespace

// Fusion paints a Menu's background with palette.base, not palette.window. A menu that themes its
// text but not its base shows ThemeManager.text on the system base color: light grey on white in
// the dark theme on a light desktop.
TEST_CASE("QML: themed menus paint the theme surface behind the theme text", "[qml][menu][theme]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 900\n"
        "    height: 700\n"
        "    visible: true\n"
        "    PageTree { width: 300; height: 700 }\n"
        "    BlockEditor { objectName: \"blockEditor\"; x: 300; width: 300; height: 350 }\n"
        "    MarkdownEditor { objectName: \"markdownEditor\"; x: 300; y: 350; width: 300; height: 350 }\n"
        "    SpellCheckMenu { objectName: \"spellCheckMenu\" }\n"
        "    TableDesignatorsMenu { objectName: \"tableDesignatorsMenu\" }\n"
        "    PageHistoryMenu { objectName: \"pageHistoryMenu\" }\n"
        "    readonly property color surface: ThemeManager.surface\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/MenuThemeHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));

    const auto surface = root->property("surface").value<QColor>();
    for (const auto* name : {"pageTreeContextMenu", "pageTreeFileContextMenu", "textEditContextMenu", "blockSpellingMenu",
                             "markdownContextMenu", "markdownSpellingMenu", "spellCheckMenu",
                             "tableDesignatorsMenu", "pageHistoryMenu"}) {
        CAPTURE(name);
        auto* menu = root->findChild<QObject*>(QString::fromLatin1(name));
        REQUIRE(menu);
        auto* background = qvariant_cast<QQuickItem*>(menu->property("background"));
        REQUIRE(background);
        CHECK(background->property("color").value<QColor>().name(QColor::HexArgb).toStdString() ==
              surface.name(QColor::HexArgb).toStdString());
    }
}
