#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

std::unique_ptr<QObject> createPrompt(QQmlEngine& engine, int width, const QByteArray& userName) {
    zinc::ui::registerQmlTypes();
    QQmlComponent component(&engine);
    component.setData(QByteArray(R"QML(
        import QtQuick
        import QtQuick.Controls
        import zinc
        import "../qml/dialogs"
        import "../qml/dialogs/settings" as SettingsPages

        ApplicationWindow {
            width: )QML") + QByteArray::number(width) + R"QML(; height: 700; visible: true
            color: ThemeManager.background

            PeerRequestDialog {
                id: prompt
                objectName: "prompt"
                heading: "Device Pairing Request"
                message: "Accepting joins this device to their workspace."
                deviceId: "57f5301d-8a35-4902-a23b-dd5bb4d08085"
                deviceName: "thirdStone"
                userName: ")QML" + userName + R"QML("
                host: "::ffff:192.168.1.15"
                port: 47888
                detailLabel: "Workspace"
                detailValue: "Workspace1"

                SettingsPages.DeviceActionButton {
                    objectName: "promptAction"
                    kind: "primary"; text: "Accept"
                    touchSized: prompt.compact; width: prompt.actionWidth(implicitWidth)
                }
                SettingsPages.DeviceActionButton {
                    objectName: "promptAction"
                    text: "Don't Accept"
                    touchSized: prompt.compact; width: prompt.actionWidth(implicitWidth)
                }
                SettingsPages.DeviceActionButton {
                    objectName: "promptAction"
                    kind: "danger"; text: "Block Device"
                    touchSized: prompt.compact; width: prompt.actionWidth(implicitWidth)
                }
            }
            function setLayoutPadding(padding) { ThemeManager.layoutPadding = padding }
            Component.onCompleted: prompt.open()
        }
    )QML", QUrl("qrc:/qt/qml/zinc/tests/PeerRequestDialogHost.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    auto object = std::unique_ptr<QObject>(component.create());
    REQUIRE(object);
    return object;
}

void collectNamed(QQuickItem* item, const QString& name, QList<QQuickItem*>& out) {
    if (item->objectName() == name && item->isVisible()) out.append(item);
    for (auto* child : item->childItems()) collectNamed(child, name, out);
}

QList<QQuickItem*> named(QObject* root, const QString& name) {
    QList<QQuickItem*> found;
    auto* window = qobject_cast<QQuickWindow*>(root);
    if (!window) return found;
    // The dialog lives in the overlay, beside (not under) the window's content item.
    auto* scene = window->contentItem();
    while (scene->parentItem()) scene = scene->parentItem();
    collectNamed(scene, name, found);
    return found;
}

QRectF rectInWindow(QQuickItem* item) {
    return item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
}

void maybeSave(QObject* root, const char* suffix) {
    const auto path = qEnvironmentVariable("ZINC_SHOT");
    if (path.isEmpty()) return;
    if (auto* window = qobject_cast<QQuickWindow*>(root)) {
        window->grabWindow().save(path + QLatin1String(suffix) + QStringLiteral(".png"));
    }
}

} // namespace

TEST_CASE("Peer request prompt names the user and the device", "[qml][sync][pairing]") {
    QQmlEngine engine;
    auto root = createPrompt(engine, 900, "Raleigh");
    QTest::qWait(200);
    maybeSave(root.get(), "-peer-request-wide");

    const auto primary = named(root.get(), QStringLiteral("peerRequestPrimaryName"));
    const auto device = named(root.get(), QStringLiteral("peerRequestDeviceName"));
    REQUIRE(primary.size() == 1);
    REQUIRE(device.size() == 1);
    CHECK(primary.first()->property("text").toString() == QStringLiteral("Raleigh"));
    CHECK(device.first()->property("text").toString() == QStringLiteral("on thirdStone"));

    auto* prompt = root->findChild<QObject*>(QStringLiteral("prompt"));
    REQUIRE(prompt);
    CHECK(prompt->property("endpoint").toString() == QStringLiteral("192.168.1.15:47888"));

    // Wide prompts keep the actions on one row at their natural width.
    const auto actions = named(root.get(), QStringLiteral("promptAction"));
    REQUIRE(actions.size() == 3);
    for (auto* action : actions) {
        CHECK(action->width() >= action->implicitWidth() - 0.5);
        CHECK(rectInWindow(action).top() == rectInWindow(actions.first()).top());
    }
}

TEST_CASE("Peer request prompt falls back to the device name and stacks actions when narrow", "[qml][sync][pairing]") {
    QQmlEngine engine;
    auto root = createPrompt(engine, 360, "");
    QTest::qWait(200);
    maybeSave(root.get(), "-peer-request-narrow");

    const auto primary = named(root.get(), QStringLiteral("peerRequestPrimaryName"));
    REQUIRE(primary.size() == 1);
    CHECK(primary.first()->property("text").toString() == QStringLiteral("thirdStone"));
    CHECK(named(root.get(), QStringLiteral("peerRequestDeviceName")).isEmpty());

    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    const auto actions = named(root.get(), QStringLiteral("promptAction"));
    REQUIRE(actions.size() == 3);
    for (auto* action : actions) {
        const auto rect = rectInWindow(action);
        CHECK(rect.left() >= 0);
        CHECK(rect.right() <= window->width());
        CHECK(action->width() == actions.first()->width());
    }
    CHECK(rectInWindow(actions.at(1)).top() > rectInWindow(actions.at(0)).bottom());
}

TEST_CASE("Peer request actions keep their label inside the pill under any style and padding", "[qml][sync][pairing]") {
    QQmlEngine engine;
    auto root = createPrompt(engine, 360, "Raleigh");
    // Compact layout padding gives the shortest buttons (seen on a phone set to Compact).
    QMetaObject::invokeMethod(root.get(), "setLayoutPadding", Q_ARG(QVariant, 0));
    QTest::qWait(200);
    maybeSave(root.get(), "-peer-request-compact-padding");

    const auto actions = named(root.get(), QStringLiteral("promptAction"));
    REQUIRE(actions.size() == 3);
    for (auto* action : actions) {
        INFO(action->property("text").toString().toStdString());
        // Styles such as Material add insets and padding sized for their own 48px buttons;
        // the action must not inherit them, or a short pill clips its label.
        CHECK(action->property("topInset").toReal() == 0);
        CHECK(action->property("bottomInset").toReal() == 0);
        auto* background = action->property("background").value<QQuickItem*>();
        auto* label = action->property("contentItem").value<QQuickItem*>();
        REQUIRE(background);
        REQUIRE(label);
        CHECK(background->height() == action->height());
        CHECK(label->height() >= label->implicitHeight());
    }

    QMetaObject::invokeMethod(root.get(), "setLayoutPadding", Q_ARG(QVariant, 1));
}
