#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

std::unique_ptr<QObject> createRow(QQmlEngine& engine, int width) {
    zinc::ui::registerQmlTypes();
    QQmlComponent component(&engine);
    component.setData(QByteArray(R"QML(
        import QtQuick
        import QtQuick.Layouts
        import zinc
        import "../qml/dialogs/settings" as SettingsPages

        Window {
            width: )QML") + QByteArray::number(width) + R"QML(; height: 200; visible: true
            ColumnLayout {
                anchors.fill: parent
                SettingsPages.SettingsRow {
                    objectName: "row"
                    label: "Day page location" // i18n-ignore: test-only text
                    controlWidth: 280
                    Rectangle { objectName: "control"; width: parent.width; height: 36 }
                }
            }
        }
    )QML", QUrl("qrc:/qt/qml/zinc/tests/SettingsRowLayoutHost.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    auto object = std::unique_ptr<QObject>(component.create());
    REQUIRE(object);
    return object;
}

std::unique_ptr<QObject> createPage(QQmlEngine& engine) {
    zinc::ui::registerQmlTypes();
    QQmlComponent component(&engine);
    component.setData(QByteArray(R"QML(
        import QtQuick
        import QtQuick.Layouts
        import zinc
        import "../qml/dialogs/settings" as SettingsPages

        Window {
            width: 320; height: 300; visible: true
            SettingsPages.SettingsPage {
                objectName: "page"
                anchors.fill: parent
                SettingsPages.SettingsSection {
                    title: "Section" // i18n-ignore: test-only text
                    // A child wider than the page must not make the page scroll sideways.
                    Rectangle { implicitWidth: 900; implicitHeight: 40 }
                    Repeater {
                        model: 20
                        SettingsPages.SettingsRow {
                            label: "A rather long setting label " + index // i18n-ignore: test-only text
                            controlWidth: 200
                            Rectangle { width: parent.width; height: 32 }
                        }
                    }
                }
            }
        }
    )QML"), QUrl("qrc:/qt/qml/zinc/tests/SettingsPageLayoutHost.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    auto object = std::unique_ptr<QObject>(component.create());
    REQUIRE(object);
    return object;
}

QQuickItem* named(QObject* root, const char* name) {
    return root->findChild<QQuickItem*>(QString::fromLatin1(name));
}

} // namespace

TEST_CASE("Settings row moves a wide control under its label on a narrow screen", "[qml][settings]") {
    QQmlEngine engine;
    auto root = createRow(engine, 320);
    QTest::qWait(50);
    auto* row = named(root.get(), "row");
    auto* control = named(root.get(), "control");
    REQUIRE(row);
    REQUIRE(control);
    CHECK(row->property("stacked").toBool());
    // The control spans the row, below the one-line label.
    CHECK(control->width() == row->width());
    const QPointF topLeft = control->mapToItem(row, QPointF(0, 0));
    CHECK(topLeft.x() == 0);
    CHECK(topLeft.y() >= 16);
}

TEST_CASE("Settings row keeps the control beside its label when there is room", "[qml][settings]") {
    QQmlEngine engine;
    auto root = createRow(engine, 800);
    QTest::qWait(50);
    auto* row = named(root.get(), "row");
    auto* control = named(root.get(), "control");
    REQUIRE(row);
    REQUIRE(control);
    CHECK_FALSE(row->property("stacked").toBool());
    CHECK(control->width() == 280);
    const QPointF topLeft = control->mapToItem(row, QPointF(0, 0));
    CHECK(topLeft.x() == row->width() - 280);
    CHECK(topLeft.y() == 0);
}

TEST_CASE("Settings page scrolls only vertically", "[qml][settings]") {
    QQmlEngine engine;
    auto root = createPage(engine);
    QTest::qWait(50);
    auto* page = named(root.get(), "page");
    REQUIRE(page);
    auto* flickable = page->property("contentItem").value<QQuickItem*>();
    REQUIRE(flickable);
    CHECK(flickable->property("contentWidth").toDouble() <= flickable->width());
    CHECK(flickable->property("contentHeight").toDouble() > flickable->height());
    // flickableDirection: Flickable.VerticalFlick == 2
    CHECK(flickable->property("flickableDirection").toInt() == 2);
}
