#include <catch2/catch_test_macros.hpp>

#include <QColor>
#include <QCoreApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <memory>

#include "ui/qml_types.hpp"

// The date picker with "Include time" on must fit a phone-width window (the OK button
// stays on screen), and its hour/minute fields are drawn from ThemeManager so dark mode
// does not show the style's dark text on a grey field.

namespace {

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

double channel(double c) {
    return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double luminance(const QColor& color) {
    return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF())
           + 0.0722 * channel(color.blueF());
}

double contrast(const QColor& a, const QColor& b) {
    const double la = luminance(a);
    const double lb = luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

struct Host {
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QQuickWindow* window = nullptr;
};

QVariant evaluate(Host& host, QObject* scope, const QString& expression) {
    QQmlExpression expr(qmlContext(host.root.get()), scope, expression);
    const auto value = expr.evaluate();
    INFO(expr.error().toString().toStdString());
    REQUIRE_FALSE(expr.hasError());
    return value;
}

void settle() {
    for (int i = 0; i < 5; ++i) {
        QCoreApplication::processEvents();
        QTest::qWait(20);
    }
}

// The picker is declared inside a narrower item, as in a Kanban card or an indented editor.
std::unique_ptr<Host> openPicker(const char* mode, int windowWidth) {
    static bool registered = false;
    if (!registered) {
        zinc::ui::registerQmlTypes();
        registered = true;
    }
    auto host = std::make_unique<Host>();
    QQmlComponent component(&host->engine);
    component.setData(
        QByteArray("import QtQuick\n"
                   "import QtQuick.Controls\n"
                   "import zinc\n"
                   "ApplicationWindow {\n"
                   "  width: ") + QByteArray::number(windowWidth) + "\n"
        "  height: 720\n"
        "  visible: true\n"
        "  color: ThemeManager.background\n"
        "  Item {\n"
        "    x: 40; width: parent.width - 60; height: parent.height\n"
        "    DatePickerPopup { objectName: \"picker\"; includeTime: true }\n"
        "  }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/DatePickerPopupHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    host->root.reset(component.create());
    REQUIRE(host->root);
    host->window = qobject_cast<QQuickWindow*>(host->root.get());
    REQUIRE(host->window);
    evaluate(*host, host->root.get(), QStringLiteral("ThemeManager.setMode(ThemeManager.Mode.%1)").arg(mode));
    REQUIRE(QTest::qWaitForWindowExposed(host->window));

    auto* picker = host->root->findChild<QObject*>(QStringLiteral("picker"));
    REQUIRE(picker);
    QMetaObject::invokeMethod(picker, "open");
    REQUIRE(QTest::qWaitFor([&] { return picker->property("opened").toBool(); }));
    settle();
    return host;
}

QQuickItem* findItem(Host& host, const char* name) {
    auto* item = host.root->findChild<QQuickItem*>(QString::fromLatin1(name));
    INFO("missing " << name);
    REQUIRE(item);
    return item;
}

QRectF sceneRect(QQuickItem* item) {
    return item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
}

} // namespace

TEST_CASE("QML: date picker with time fits a phone-width window", "[qml][datepicker]") {
    for (const int width : {320, 360, 412}) {
        auto host = openPicker("Dark", width);
        INFO("window width " << width);
        const qreal windowWidth = host->window->width();
        for (const char* name : {"datePickerContent", "datePickerHourSpin", "datePickerMinuteSpin",
                                 "datePickerCancelButton", "datePickerOkButton"}) {
            const QRectF rect = sceneRect(findItem(*host, name));
            INFO(name << " x=" << rect.x() << " right=" << rect.right());
            CHECK(rect.x() >= 0);
            CHECK(rect.right() <= windowWidth);
        }
        const QRectF content = sceneRect(findItem(*host, "datePickerContent"));
        const QRectF ok = sceneRect(findItem(*host, "datePickerOkButton"));
        CHECK(ok.right() <= content.right() + 0.5);
    }
}

TEST_CASE("QML: date picker time fields follow the theme", "[qml][datepicker][theme]") {
    for (const char* mode : {"Dark", "Light"}) {
        auto host = openPicker(mode, 360);
        INFO("mode " << mode);
        for (const char* name : {"datePickerHourSpin", "datePickerMinuteSpin"}) {
            auto* spin = findItem(*host, name);
            const auto fieldColor = evaluate(*host, spin, QStringLiteral("background.color")).value<QColor>();
            const auto textColor = evaluate(*host, spin, QStringLiteral("contentItem.color")).value<QColor>();
            const auto upColor = evaluate(*host, spin, QStringLiteral("up.indicator.children[0].color")).value<QColor>();
            INFO(name << " field " << fieldColor.name().toStdString() << " text "
                      << textColor.name().toStdString() << " up " << upColor.name().toStdString());
            CHECK(contrast(textColor, fieldColor) >= 4.5);
            CHECK(contrast(upColor, fieldColor) >= 3.0);
        }
    }
}

TEST_CASE("QML: date picker checkbox and buttons follow the theme", "[qml][datepicker][theme]") {
    for (const char* mode : {"Dark", "Light"}) {
        auto host = openPicker(mode, 360);
        INFO("mode " << mode);
        const auto surface = evaluate(*host, host->root.get(), QStringLiteral("ThemeManager.surface")).value<QColor>();
        auto* check = findItem(*host, "datePickerIncludeTimeCheckBox");
        const auto checkText = evaluate(*host, check, QStringLiteral("contentItem.color")).value<QColor>();
        INFO("checkbox text " << checkText.name().toStdString());
        CHECK(contrast(checkText, surface) >= 4.5);

        for (const char* name : {"datePickerCancelButton", "datePickerOkButton"}) {
            auto* button = findItem(*host, name);
            const auto fill = evaluate(*host, button, QStringLiteral("background.color")).value<QColor>();
            const auto text = evaluate(*host, button, QStringLiteral("contentItem.color")).value<QColor>();
            INFO(name << " fill " << fill.name().toStdString() << " text " << text.name().toStdString());
            CHECK(contrast(text, fill) >= 4.5);
        }
    }
}

TEST_CASE("QML: date picker buttons are touch-sized", "[qml][datepicker]") {
    auto host = openPicker("Dark", 360);
    for (const char* name : {"datePickerCancelButton", "datePickerOkButton"}) {
        auto* button = findItem(*host, name);
        INFO(name << " " << button->width() << "x" << button->height());
        CHECK(button->height() >= 40);
        CHECK(button->width() >= 88);
    }
}
