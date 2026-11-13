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
#include <cmath>
#include <memory>

#include "ui/qml_types.hpp"

// SettingsComboBox draws its own popup and rows from ThemeManager, so the open list
// follows the app theme. Styles that draw the popup from the system appearance (iOS)
// otherwise show a white list with the theme's light text in dark mode.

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

std::unique_ptr<Host> openHost(const char* mode) {
    static bool registered = false;
    if (!registered) {
        zinc::ui::registerQmlTypes();
        registered = true;
    }
    auto host = std::make_unique<Host>();
    QQmlComponent component(&host->engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "  width: 400\n"
        "  height: 400\n"
        "  visible: true\n"
        "  color: ThemeManager.background\n"
        "  SettingsComboBox {\n"
        "    objectName: \"combo\"\n"
        "    model: [\"Light\", \"Dark\", \"System\"]\n"
        "  }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SettingsComboBoxThemeHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    host->root.reset(component.create());
    REQUIRE(host->root);
    host->window = qobject_cast<QQuickWindow*>(host->root.get());
    REQUIRE(host->window);
    evaluate(*host, host->root.get(), QStringLiteral("ThemeManager.setMode(ThemeManager.Mode.%1)").arg(mode));
    REQUIRE(QTest::qWaitForWindowExposed(host->window));
    return host;
}

void settle() {
    for (int i = 0; i < 5; ++i) {
        QCoreApplication::processEvents();
        QTest::qWait(20);
    }
}

void checkPopupFollowsTheme(const char* mode) {
    auto host = openHost(mode);
    auto* combo = host->root->findChild<QQuickItem*>(QStringLiteral("combo"));
    REQUIRE(combo);
    auto* popup = combo->property("popup").value<QObject*>();
    REQUIRE(popup);
    QMetaObject::invokeMethod(popup, "open");
    REQUIRE(QTest::qWaitFor([&] { return popup->property("opened").toBool(); }));
    settle();

    const auto surface = evaluate(*host, host->root.get(), QStringLiteral("ThemeManager.surface")).value<QColor>();
    auto* background = popup->property("background").value<QQuickItem*>();
    REQUIRE(background);
    const auto popupColor = background->property("color").value<QColor>();
    CHECK(popupColor == surface);

    for (int i = 0; i < 3; ++i) {
        const auto textColor =
            evaluate(*host, combo, QStringLiteral("popup.contentItem.itemAtIndex(%1).contentItem.color").arg(i))
                .value<QColor>();
        INFO("row " << i << " text " << textColor.name().toStdString() << " on "
                    << popupColor.name().toStdString());
        CHECK(contrast(textColor, popupColor) >= 4.5);
    }
}

} // namespace

TEST_CASE("QML: SettingsComboBox popup follows the dark theme", "[qml][settings][theme]") {
    checkPopupFollowsTheme("Dark");
}

TEST_CASE("QML: SettingsComboBox popup follows the light theme", "[qml][settings][theme]") {
    checkPopupFollowsTheme("Light");
}
