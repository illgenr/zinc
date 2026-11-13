#include <catch2/catch_test_macros.hpp>

#include <QColor>
#include <QCoreApplication>
#include <QDirIterator>
#include <QFile>
#include <QRegularExpression>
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

std::unique_ptr<Host> openHost(const char* mode, const QByteArray& body = "SettingsComboBox { objectName: \"combo\"; model: [\"Light\", \"Dark\", \"System\"] }") {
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
        "  width: 400\n"
        "  height: 400\n"
        "  visible: true\n"
        "  color: ThemeManager.background\n")
        + body + "\n"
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

// Opens the popup of every combo box under `scope` and checks it is drawn from the theme
// and fits in the window (the font list is long).
void checkCombosFollowTheme(Host& host, QObject* scope) {
    const auto surface = evaluate(host, host.root.get(), QStringLiteral("ThemeManager.surface")).value<QColor>();
    int checked = 0;
    for (auto* combo : scope->findChildren<QQuickItem*>()) {
        if (!combo->inherits("QQuickComboBox") || !combo->isVisible()) continue;
        ++checked;
        auto* popup = combo->property("popup").value<QObject*>();
        REQUIRE(popup);
        QMetaObject::invokeMethod(popup, "open");
        REQUIRE(QTest::qWaitFor([&] { return popup->property("opened").toBool(); }));
        settle();

        auto* background = popup->property("background").value<QQuickItem*>();
        REQUIRE(background);
        const auto popupColor = background->property("color").value<QColor>();
        INFO("combo " << combo->objectName().toStdString() << " popup " << popupColor.name().toStdString());
        CHECK(popupColor == surface);
        CHECK(popup->property("height").toReal() <= host.window->height());

        const int rows = std::min(3, combo->property("count").toInt());
        for (int i = 0; i < rows; ++i) {
            const auto textColor =
                evaluate(host, combo, QStringLiteral("popup.contentItem.itemAtIndex(%1).contentItem.color").arg(i))
                    .value<QColor>();
            INFO("row " << i << " text " << textColor.name().toStdString());
            CHECK(contrast(textColor, popupColor) >= 4.5);
        }
        QMetaObject::invokeMethod(popup, "close");
        settle();
    }
    CHECK(checked > 0);
}

void checkPopupFollowsTheme(const char* mode) {
    auto host = openHost(mode);
    checkCombosFollowTheme(*host, host->root.get());
}

} // namespace

TEST_CASE("QML: SettingsComboBox popup follows the dark theme", "[qml][settings][theme]") {
    checkPopupFollowsTheme("Dark");
}

TEST_CASE("QML: SettingsComboBox popup follows the light theme", "[qml][settings][theme]") {
    checkPopupFollowsTheme("Light");
}

TEST_CASE("QML: every dropdown uses the themed SettingsComboBox", "[qml][settings][theme]") {
    // A plain ComboBox takes its popup from the style, which on iOS ignores the app theme.
    const QRegularExpression plainCombo(QStringLiteral(R"(^\s*ComboBox\s*\{)"),
                                        QRegularExpression::MultilineOption);
    QStringList offenders;
    int scanned = 0;
    QDirIterator it(QStringLiteral(":/qt/qml/zinc/qml"), {QStringLiteral("*.qml")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (path.endsWith(QLatin1String("/SettingsComboBox.qml"))) continue;
        QFile file(path);
        REQUIRE(file.open(QIODevice::ReadOnly | QIODevice::Text));
        ++scanned;
        if (plainCombo.match(QString::fromUtf8(file.readAll())).hasMatch()) offenders.append(path);
    }
    CHECK(scanned > 50);
    INFO(offenders.join(QLatin1Char('\n')).toStdString());
    CHECK(offenders.isEmpty());
}

TEST_CASE("QML: formatting bar dropdowns follow the dark theme", "[qml][formatting][theme]") {
    auto host = openHost("Dark", "InlineFormatBar { objectName: \"bar\"; width: parent.width }");
    auto* bar = host->root->findChild<QObject*>(QStringLiteral("bar"));
    REQUIRE(bar);
    checkCombosFollowTheme(*host, bar);
}

TEST_CASE("QML: About dialog license dropdown follows the dark theme", "[qml][settings][theme]") {
    auto host = openHost("Dark", "AboutDialog { objectName: \"about\"; parent: Overlay.overlay }");
    auto* dialog = host->root->findChild<QObject*>(QStringLiteral("about"));
    REQUIRE(dialog);
    QMetaObject::invokeMethod(dialog, "open");
    REQUIRE(QTest::qWaitFor([&] { return dialog->property("opened").toBool(); }));
    settle();
    checkCombosFollowTheme(*host, dialog);
}
