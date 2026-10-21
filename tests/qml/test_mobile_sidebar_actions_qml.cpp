#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QRegularExpression>
#include <QString>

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

TEST_CASE("QML: Mobile sidebar actions are consolidated", "[qml][sidebar]") {
    const auto actions = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/MobileSidebarActions.qml"));
    REQUIRE(!actions.isEmpty());
    REQUIRE(actions.contains(QStringLiteral("mobileRowTop")));
    REQUIRE(actions.contains(QStringLiteral("mobileRowBottom")));
    REQUIRE(actions.contains(QStringLiteral("mobileNewPageButton")));
    REQUIRE(actions.contains(QStringLiteral("mobileFindButton")));
    REQUIRE(actions.contains(QStringLiteral("mobileNewNotebookButton")));
    REQUIRE(actions.contains(QStringLiteral("mobileSortButton")));
    // Collapse/expand lives in the header bar, not in the actions panel.
    REQUIRE(!actions.contains(QStringLiteral("mobileCollapseButton")));
    REQUIRE(!actions.contains(QStringLiteral("mobileExpandButton")));
    REQUIRE(!actions.contains(QStringLiteral("signal collapseRequested")));
    REQUIRE(actions.contains(QStringLiteral("mobileSharedButton")));
    REQUIRE(actions.contains(QStringLiteral("property bool sharedOnly")));
    REQUIRE(actions.contains(QStringLiteral("signal sharedOnlyToggled")));

    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());
    REQUIRE(main.contains(QStringLiteral("MobileSidebarActions {")));
    REQUIRE(containsRegex(main, QRegularExpression(QStringLiteral(R"(property bool mobileSidebarActionsCollapsed:\s*false)"))));
    REQUIRE(containsRegex(main, QRegularExpression(QStringLiteral(R"(visible:\s*!mobileSidebarActionsCollapsed)"))));
    REQUIRE(containsRegex(main, QRegularExpression(QStringLiteral(R"(property bool mobileSharedOnly:\s*false)"))));
    REQUIRE(containsRegex(main, QRegularExpression(QStringLiteral(R"(onSharedOnlyToggled:\s*mobileSharedOnly\s*=\s*!mobileSharedOnly)"))));
    REQUIRE(containsRegex(main, QRegularExpression(QStringLiteral(R"(sharedOnly:\s*mobileSharedOnly)"))));

    // The collapse toggle sits in the mobile header and uses an up/down chevron icon.
    const auto toggleMarker = QStringLiteral("objectName: \"mobileSidebarActionsToggleButton\"");
    const auto togglePos = main.indexOf(toggleMarker);
    REQUIRE(togglePos >= 0);
    REQUIRE(togglePos < main.indexOf(QStringLiteral("MobileSidebarActions {")));
    const auto toggle = main.mid(togglePos, 2000);
    REQUIRE(toggle.contains(QStringLiteral("direction: mobileSidebarActionsCollapsed ? \"down\" : \"up\"")));
    REQUIRE(containsRegex(toggle, QRegularExpression(QStringLiteral(R"(onClicked:\s*mobileSidebarActionsCollapsed\s*=\s*!mobileSidebarActionsCollapsed)"))));

    // Mobile pageTree should hide its own top controls to avoid duplicating the actions.
    const auto marker = QStringLiteral("objectName: \"mobilePageTree\"");
    const auto pos = main.indexOf(marker);
    REQUIRE(pos >= 0);
    const auto local = main.mid(pos, 1200);
    REQUIRE(containsRegex(local, QRegularExpression(QStringLiteral(R"(showNewNotebookButton:\s*false)"))));
    REQUIRE(containsRegex(local, QRegularExpression(QStringLiteral(R"(showSortButton:\s*false)"))));
}
