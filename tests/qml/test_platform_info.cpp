#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <memory>

#include "ui/PlatformInfo.hpp"
#include "ui/qml_types.hpp"

using zinc::ui::nativeQmlPlatformOs;
using zinc::ui::uiPlatformOs;

TEST_CASE("PlatformInfo.os uses ZINC_UI_PLATFORM when set", "[platform]") {
    CHECK(uiPlatformOs(QString(), QStringLiteral("osx")) == QStringLiteral("osx"));
    CHECK(uiPlatformOs(QStringLiteral("  "), QStringLiteral("linux")) == QStringLiteral("linux"));
    CHECK(uiPlatformOs(QStringLiteral("ios"), QStringLiteral("osx")) == QStringLiteral("ios"));
    CHECK(uiPlatformOs(QStringLiteral(" android\n"), QStringLiteral("windows")) == QStringLiteral("android"));
}

TEST_CASE("PlatformInfo native os matches PlatformInfo.os", "[platform]") {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData("import QtQml\nQtObject { readonly property string os: Qt.platform.os }", QUrl());
    std::unique_ptr<QObject> object(component.create());
    REQUIRE(object);
    CHECK(object->property("os").toString() == nativeQmlPlatformOs());
}

TEST_CASE("PlatformInfo is available to QML from the zinc module", "[platform]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData("import QtQml\nimport zinc\nQtObject { readonly property string os: PlatformInfo.os }", QUrl());
    std::unique_ptr<QObject> object(component.create());
    INFO(component.errorString().toStdString());
    REQUIRE(object);
    CHECK(object->property("os").toString() == uiPlatformOs(qEnvironmentVariable("ZINC_UI_PLATFORM"), nativeQmlPlatformOs()));
}
