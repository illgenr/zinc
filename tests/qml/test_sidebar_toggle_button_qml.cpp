#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QRegularExpression>
#include <QString>
#include <QJSEngine>

namespace {

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

bool containsRegex(const QString& text, const QRegularExpression& re) {
    return re.match(text).hasMatch();
}

} // namespace

TEST_CASE("QML: Page tree autohide follows sidebar focus", "[qml][sidebar][autohide]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    const auto prefs = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/GeneralPreferences.qml"));
    const auto settings = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/GeneralSettingsPage.qml"));
    REQUIRE(prefs.count(QStringLiteral("property bool autoHidePageTree: false")) == 2);
    REQUIRE(prefs.contains(QStringLiteral("root.autoHidePageTree = item.autoHidePageTree")));
    REQUIRE(prefs.count(QStringLiteral("function onAutoHidePageTreeChanged()")) == 2);
    REQUIRE(settings.contains(QStringLiteral("checked: GeneralPreferences.autoHidePageTree")));
    REQUIRE(settings.contains(QStringLiteral("onToggled: GeneralPreferences.autoHidePageTree = checked")));
    REQUIRE(main.contains(QStringLiteral("onActiveFocusItemChanged: root.scheduleLater(root.autoHideUnfocusedPageTree)")));
    REQUIRE(main.contains(QStringLiteral("function onAutoHidePageTreeChanged() { root.scheduleLater(root.autoHideUnfocusedPageTree) }")));

    const auto function = QRegularExpression(QStringLiteral(
        R"(function autoHideUnfocusedPageTree\(\) \{[\s\S]*?\n    \})")).match(main);
    REQUIRE(function.hasMatch());
    QJSEngine engine;
    engine.evaluate(QStringLiteral(
        "var GeneralPreferences = { autoHidePageTree: false };"
        "var sidebar = {}; var child = { parent: sidebar };"
        "var root = { isMobile: false, sidebarCollapsed: false, activeFocusItem: child };"));
    REQUIRE(!engine.evaluate(function.captured()).isError());
    const auto run = [&](const QString& setup) {
        engine.evaluate(setup);
        REQUIRE(!engine.evaluate(QStringLiteral("autoHideUnfocusedPageTree()")).isError());
        return engine.evaluate(QStringLiteral("root.sidebarCollapsed")).toBool();
    };
    REQUIRE_FALSE(run(QStringLiteral("root.activeFocusItem = {};")));
    REQUIRE_FALSE(run(QStringLiteral("GeneralPreferences.autoHidePageTree = true; root.activeFocusItem = child;")));
    REQUIRE(run(QStringLiteral("root.activeFocusItem = {};")));
    REQUIRE_FALSE(run(QStringLiteral("root.sidebarCollapsed = false; root.isMobile = true;")));
    REQUIRE(run(QStringLiteral("root.isMobile = false; root.activeFocusItem = null;")));
}

TEST_CASE("QML: Desktop sidebar toggle button collapses left panel", "[qml][sidebar]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!contents.isEmpty());

    const auto marker = QStringLiteral("objectName: \"sidebarToggleButton\"");
    const auto markerPos = contents.indexOf(marker);
    REQUIRE(markerPos >= 0);

    // Keep this intentionally local to the specific button, since other parts of Main.qml
    // still use newNotebookDialog.open() (e.g. mobile header).
    const auto local = contents.mid(markerPos, 2500);
    REQUIRE(containsRegex(local, QRegularExpression(QStringLiteral(R"(onClicked:\s*sidebarCollapsed\s*=\s*!sidebarCollapsed)"))));
    REQUIRE(containsRegex(
        local,
        QRegularExpression(QStringLiteral(R"(text:\s*sidebarCollapsed\s*\?\s*"⟩"\s*:\s*"⟨")"))));
    REQUIRE(contents.contains(QStringLiteral("objectName: \"sidebarActionsToggleButton\"")));
    REQUIRE(containsRegex(
        contents,
        QRegularExpression(QStringLiteral(R"(onClicked:\s*sidebarActionsCollapsed\s*=\s*!sidebarActionsCollapsed)"))));
    REQUIRE(!local.contains(QStringLiteral("newNotebookDialog.open")));
}
