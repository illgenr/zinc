#include <catch2/catch_test_macros.hpp>

#include <QColor>
#include <QCoreApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <QWheelEvent>
#include <QGuiApplication>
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

template <typename T = QObject>
T* requireChild(QObject& root, const QString& name) {
    auto* child = root.findChild<T*>(name);
    REQUIRE(child != nullptr);
    return child;
}

QList<QQuickItem*> findVisualItems(QQuickItem* item, const QString& name) {
    QList<QQuickItem*> found;
    if (item->objectName() == name) {
        found.append(item);
    }
    for (auto* child : item->childItems()) {
        found.append(findVisualItems(child, name));
    }
    return found;
}

QPoint sceneCenter(QQuickItem* item) {
    return item->mapToScene(QPointF(item->width() / 2.0, item->height() / 2.0)).toPoint();
}

void drag(QQuickWindow* window, QPoint from, QPoint delta) {
    QTest::mousePress(window, Qt::LeftButton, {}, from);
    constexpr int steps = 5;
    for (int i = 1; i <= steps; ++i) {
        QTest::mouseMove(window, from + delta * i / steps);
    }
    QTest::mouseRelease(window, Qt::LeftButton, {}, from + delta);
    QCoreApplication::processEvents();
}

struct Host {
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QQuickWindow* window = nullptr;
    QObject* dialog = nullptr;
};

std::unique_ptr<Host> openHost() {
    registerTypesOnce();
    auto host = std::make_unique<Host>();
    QQmlComponent component(&host->engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "  width: 1000\n"
        "  height: 800\n"
        "  visible: true\n"
        "  SettingsDialog {\n"
        "    id: dialog\n"
        "    objectName: \"settingsDialog\"\n"
        "    parent: Overlay.overlay\n"
        "    Component.onCompleted: dialog.open()\n"
        "  }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SettingsDialogGeometryHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    host->root.reset(component.create());
    REQUIRE(host->root);
    host->window = qobject_cast<QQuickWindow*>(host->root.get());
    REQUIRE(host->window);
    host->window->show();
    REQUIRE(QTest::qWaitForWindowExposed(host->window));
    host->dialog = requireChild(*host->root, QStringLiteral("settingsDialog"));
    REQUIRE(QTest::qWaitFor([&] { return host->dialog->property("opened").toBool(); }));
    REQUIRE_FALSE(host->dialog->property("isMobile").toBool());
    return host;
}

} // namespace

TEST_CASE("QML: SettingsDialog can be moved by dragging its title bar", "[qml][settings]") {
    auto host = openHost();
    const double startX = host->dialog->property("x").toDouble();
    const double startY = host->dialog->property("y").toDouble();

    auto* titleBar = requireChild<QQuickItem>(*host->root, QStringLiteral("settingsTitleDragArea"));
    drag(host->window, sceneCenter(titleBar), QPoint(-120, -60));

    CHECK(host->dialog->property("x").toDouble() == startX - 120);
    CHECK(host->dialog->property("y").toDouble() == startY - 60);

    // Dragging far past the window edge keeps the dialog inside the window.
    drag(host->window, sceneCenter(titleBar), QPoint(-2000, -2000));
    CHECK(host->dialog->property("x").toDouble() == 0);
    CHECK(host->dialog->property("y").toDouble() == 0);
}

TEST_CASE("QML: SettingsDialog can be resized from its bottom-right grip", "[qml][settings]") {
    auto host = openHost();
    const double startWidth = host->dialog->property("width").toDouble();
    const double startHeight = host->dialog->property("height").toDouble();

    auto* grip = requireChild<QQuickItem>(*host->root, QStringLiteral("settingsResizeBottomRight"));
    drag(host->window, sceneCenter(grip), QPoint(100, 80));

    CHECK(host->dialog->property("width").toDouble() == startWidth + 100);
    CHECK(host->dialog->property("height").toDouble() == startHeight + 80);

    // Shrinking stops at the minimum size.
    drag(host->window, sceneCenter(grip), QPoint(-2000, -2000));
    CHECK(host->dialog->property("width").toDouble()
          == host->dialog->property("minimumDesktopWidth").toDouble());
    CHECK(host->dialog->property("height").toDouble()
          == host->dialog->property("minimumDesktopHeight").toDouble());
}

TEST_CASE("QML: SettingsDialog sidebar can be widened and its tab labels wrap", "[qml][settings]") {
    auto host = openHost();
    const double startSidebar = host->dialog->property("sidebarWidth").toDouble();

    auto* splitter = requireChild<QQuickItem>(*host->root, QStringLiteral("settingsSidebarSplitter"));
    drag(host->window, sceneCenter(splitter), QPoint(60, 0));
    CHECK(host->dialog->property("sidebarWidth").toDouble() == startSidebar + 60);

    // At the narrowest sidebar, labels wrap onto extra lines instead of overflowing.
    drag(host->window, sceneCenter(splitter), QPoint(-1000, 0));
    CHECK(host->dialog->property("sidebarWidth").toDouble()
          == host->dialog->property("minimumSidebarWidth").toDouble());
    QCoreApplication::processEvents();

    const auto labels = findVisualItems(host->window->contentItem(), QStringLiteral("settingsTabLabel"));
    const auto tabCount = host->dialog->property("tabModel").toList().size();
    REQUIRE(tabCount >= 11);
    REQUIRE(labels.size() == tabCount);
    // English labels fit at the minimum width; a long translation must wrap.
    labels.first()->setProperty("text", QStringLiteral("キーボードショートカットの設定"));
    QCoreApplication::processEvents();
    bool anyWrapped = false;
    for (auto* label : labels) {
        INFO(label->property("text").toString().toStdString());
        CHECK(label->property("contentWidth").toDouble() <= label->width() + 0.5);
        CHECK(label->parentItem()->parentItem()->height() >= label->height());
        anyWrapped = anyWrapped || label->property("lineCount").toInt() > 1;
    }
    CHECK(anyWrapped);
}

TEST_CASE("QML: SettingsDialog tab icons use the theme text color", "[qml][settings][theme]") {
    auto host = openHost();
    // Dark mode: a text icon such as "AI" must not fall back to black.
    QQmlExpression setMode(qmlContext(host->root.get()), host->root.get(), QStringLiteral("ThemeManager.setMode(ThemeManager.Mode.Dark)"));
    setMode.evaluate();
    REQUIRE_FALSE(setMode.hasError());
    QQmlExpression expected(qmlContext(host->root.get()), host->root.get(), QStringLiteral("ThemeManager.text"));
    const auto expectedColor = expected.evaluate().value<QColor>();
    QCoreApplication::processEvents();

    const auto icons = findVisualItems(host->window->contentItem(), QStringLiteral("settingsTabIcon"));
    // Desktop sidebar and mobile menu list each have one icon per tab.
    REQUIRE(icons.size() == 2 * host->dialog->property("tabModel").toList().size());
    for (auto* icon : icons) {
        INFO(icon->property("text").toString().toStdString());
        CHECK(icon->property("color").value<QColor>() == expectedColor);
    }
}

TEST_CASE("QML: SettingsDialog tab list is clipped, scrollable and follows keyboard selection",
          "[qml][settings]") {
    auto host = openHost();
    auto* flick = requireChild<QQuickItem>(*host->root, QStringLiteral("settingsTabFlickable"));
    // A window too short for every tab.
    host->dialog->setProperty("height", 260);
    QCoreApplication::processEvents();

    CHECK(flick->property("clip").toBool());
    const double viewport = flick->height();
    const double content = flick->property("contentHeight").toDouble();
    REQUIRE(content > viewport);
    CHECK(flick->property("contentY").toDouble() == 0);

    // Wheel scrolling reaches the end of the list.
    const QPoint at = sceneCenter(flick);
    QTest::mouseMove(host->window, at);
    QWheelEvent ev(QPointF(at), QPointF(host->window->mapToGlobal(at)), QPoint(),
                   QPoint(0, -1200), Qt::LeftButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QGuiApplication::sendEvent(host->window, &ev);
    QTest::qWait(100);
    CHECK(flick->property("contentY").toDouble() > 0);

    // Keyboard selection of the first and last tab scrolls it into view.
    const int last = host->dialog->property("tabModel").toList().size() - 1;
    auto* stack = requireChild<QQuickItem>(*host->root, QStringLiteral("settingsPageStack"));
    stack->setProperty("currentIndex", 0);
    QCoreApplication::processEvents();
    CHECK(flick->property("contentY").toDouble() == 0);
    stack->setProperty("currentIndex", last);
    QCoreApplication::processEvents();
    // Last tab fully visible (the layout's trailing 2px spacing may stay below it).
    CHECK(flick->property("contentY").toDouble() >= content - viewport - 4);
}
