#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <memory>
#include "ui/qml_types.hpp"

TEST_CASE("QML: LazyPopup creates its popup only when first opened", "[qml][startup]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            property int created: 0
            LazyPopup {
                id: lazy
                objectName: "lazy"
                parentItem: contentItem
                component: Component { Popup { Component.onCompleted: created++ } }
            }
        }
    )", QUrl("qrc:/qt/qml/zinc/tests/LazyPopupHost.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* lazy = root->findChild<QObject*>("lazy");
    REQUIRE(lazy);
    REQUIRE(root->property("created").toInt() == 0);
    REQUIRE_FALSE(lazy->property("visible").toBool());

    REQUIRE(QMetaObject::invokeMethod(lazy, "open"));
    REQUIRE(root->property("created").toInt() == 1);
    REQUIRE(lazy->property("visible").toBool());

    REQUIRE(QMetaObject::invokeMethod(lazy, "close"));
    REQUIRE(QMetaObject::invokeMethod(lazy, "open"));
    REQUIRE(root->property("created").toInt() == 1);
}
