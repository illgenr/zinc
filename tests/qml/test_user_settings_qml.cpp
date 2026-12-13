#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

} // namespace

TEST_CASE("QML: Settings viewport follows keyboard focus", "[qml][settings][focus-scroll]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import QtQuick.Layouts
        import "../qml/dialogs/settings" as Settings
        ApplicationWindow {
            width: 400; height: 240; visible: true
            Settings.SettingsPage {
                objectName: "page"
                anchors.fill: parent
                Button { objectName: "first"; text: "First" }
                Item { Layout.preferredHeight: 500 }
                Button { objectName: "last"; text: "Last" }
            }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/SettingsFocusHost.qml"));
    INFO(component.errorString().toStdString());
    std::unique_ptr<QObject> host(component.create());
    REQUIRE(host);
    auto* window = qobject_cast<QQuickWindow*>(host.get());
    auto* first = host->findChild<QQuickItem*>("first");
    auto* last = host->findChild<QQuickItem*>("last");
    REQUIRE(window);
    REQUIRE(first);
    REQUIRE(last);
    window->requestActivate();
    QTest::qWait(50);
    first->forceActiveFocus(Qt::TabFocusReason);
    QTest::keyClick(window, Qt::Key_Tab);
    QTest::qWait(50);
    REQUIRE(last->hasActiveFocus());
    REQUIRE(last->mapToScene(QPointF()).y() >= 0);
    REQUIRE(last->mapToScene(QPointF(0, last->height())).y() <= window->height());
    QTest::keyClick(window, Qt::Key_Backtab);
    QTest::qWait(50);
    REQUIRE(first->hasActiveFocus());
    REQUIRE(first->mapToScene(QPointF()).y() >= 0);
}

TEST_CASE("QML: SettingsDialog exposes user settings page", "[qml][settings][user]") {
    const auto dialog = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/SettingsDialog.qml"));
    const auto page = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/UserSettingsPage.qml"));

    REQUIRE(!dialog.isEmpty());
    REQUIRE(!page.isEmpty());
    REQUIRE(dialog.contains(QStringLiteral("label: qsTr(\"User\"), icon:")));
    REQUIRE(dialog.contains(QStringLiteral("SettingsPages.UserSettingsPage")));
    REQUIRE(page.contains(QStringLiteral("id: userNameField")));
    REQUIRE(page.contains(QStringLiteral("DataStore.currentUserName()")));
    REQUIRE(page.contains(QStringLiteral("DataStore.setCurrentUserName(name)")));
    REQUIRE(page.contains(QStringLiteral("text: qsTr(\"Save Username\")")));
    REQUIRE_FALSE(page.contains(QStringLiteral("signal pairUser()")));
    REQUIRE_FALSE(page.contains(QStringLiteral("title: qsTr(\"Shared Users\")")));
    REQUIRE_FALSE(page.contains(QStringLiteral("Pairing Code")));
    REQUIRE(dialog.contains(QStringLiteral("signal pairUserRequested()")));
    REQUIRE(dialog.contains(QStringLiteral("root.pairUserRequested()")));
    REQUIRE(dialog.contains(QStringLiteral("onAddShareContact:")));
}
