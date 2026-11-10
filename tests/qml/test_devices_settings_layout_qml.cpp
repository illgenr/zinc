#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <algorithm>
#include <memory>

#include "ui/DataStore.hpp"
#include "ui/qml_types.hpp"

namespace {

std::unique_ptr<QObject> createDevicesPage(QQmlEngine& engine, int width) {
    zinc::ui::registerQmlTypes();
    QQmlComponent component(&engine);
    component.setData(QByteArray(R"QML(
        import QtQuick
        import QtQuick.Controls
        import zinc
        import "../qml/dialogs/settings" as SettingsPages

        ApplicationWindow {
            width: )QML") + QByteArray::number(width) + R"QML(; height: 1400; visible: true
            color: ThemeManager.background

            ListModel {
                id: available
                ListElement { deviceId: "8c1f6a2e-0000-4000-8000-000000000001"; deviceName: "Raleigh's very long laptop name that keeps going";
                              pairedDeviceName: ""; workspaceName: "Workspace1"; workspaceId: "Workspace1";
                              host: "192.168.100.200"; port: 47888; lastSeen: "" }
                ListElement { deviceId: "8c1f6a2e-0000-4000-8000-000000000002"; deviceName: "Phone";
                              pairedDeviceName: "Phone"; workspaceName: "Workspace1"; workspaceId: "Workspace1";
                              host: "192.168.1.9"; port: 47888; lastSeen: "" }
            }
            ListModel {
                id: paired
                ListElement { deviceId: "8c1f6a2e-0000-4000-8000-000000000002"; deviceName: "Phone";
                              workspaceId: "Workspace1"; host: "192.168.1.9"; port: 47888; lastSeen: "" }
            }

            SettingsPages.DevicesSettingsPage {
                objectName: "devicesPage"
                enabled: true
                anchors.fill: parent
                availableDevicesModel: available
                pairedDevicesModel: paired
            }
        }
    )QML", QUrl("qrc:/qt/qml/zinc/tests/DevicesSettingsLayoutHost.qml"));
    INFO(component.errorString().toStdString());
    REQUIRE(component.isReady());
    auto object = std::unique_ptr<QObject>(component.create());
    REQUIRE(object);
    return object;
}

QRectF rectIn(QQuickItem* item, QQuickItem* ancestor) {
    return item->mapRectToItem(ancestor, QRectF(0, 0, item->width(), item->height()));
}

// Repeater delegates are not QObject children of the window, so walk the visual tree.
void collectNamed(QQuickItem* item, const QString& name, QList<QQuickItem*>& out) {
    if (item->objectName() == name && item->isVisible()) out.append(item);
    for (auto* child : item->childItems()) collectNamed(child, name, out);
}

QQuickItem* namedIn(QQuickItem* item, const QString& name) {
    QList<QQuickItem*> found;
    collectNamed(item, name, found);
    return found.isEmpty() ? nullptr : found.constFirst();
}

// Cards for this file's fake devices; other tests may leave entries in the shared DataStore.
QList<QQuickItem*> visibleCards(QObject* root) {
    QList<QQuickItem*> cards;
    if (auto* window = qobject_cast<QQuickWindow*>(root)) {
        collectNamed(window->contentItem(), QStringLiteral("deviceCard"), cards);
    }
    cards.removeIf([](QQuickItem* card) {
        return !card->property("deviceId").toString().startsWith(QStringLiteral("8c1f6a2e-"));
    });
    return cards;
}

void maybeSave(QObject* root, const char* suffix) {
    const auto path = qEnvironmentVariable("ZINC_SHOT");
    if (path.isEmpty()) return;
    if (auto* window = qobject_cast<QQuickWindow*>(root)) {
        window->grabWindow().save(path + QLatin1String(suffix) + QStringLiteral(".png"));
    }
}

} // namespace

TEST_CASE("Devices settings cards keep names readable on a phone-width screen", "[qml][settings][devices]") {
    QQmlEngine engine;
    auto root = createDevicesPage(engine, 360);
    QTest::qWait(150);
    maybeSave(root.get(), "-narrow");

    const auto cards = visibleCards(root.get());
    REQUIRE(cards.size() == 3);
    for (auto* card : cards) {
        auto* title = namedIn(card, QStringLiteral("deviceCardTitle"));
        auto* actions = namedIn(card, QStringLiteral("deviceCardActions"));
        REQUIRE(title);
        REQUIRE(actions);
        // The devices carry legacy workspace names, but cards never show one.
        CHECK(namedIn(card, QStringLiteral("deviceCardSubtitle")) == nullptr);
        const auto titleRect = rectIn(title, card);
        INFO("title " << title->property("text").toString().toStdString());
        // Short names show in full; long names keep a readable width before eliding.
        CHECK(titleRect.width() >= std::min(title->implicitWidth(), 120.0) - 0.5);
        CHECK(titleRect.left() >= 0);
        CHECK(titleRect.right() <= card->width());

        // Actions sit on their own row below the text and stay inside the card.
        const auto actionsRect = rectIn(actions, card);
        CHECK(actionsRect.top() >= titleRect.bottom());
        CHECK(actionsRect.left() >= 0);
        CHECK(actionsRect.right() <= card->width() + 0.5);
        CHECK(actionsRect.bottom() <= card->height() + 0.5);
        for (auto* button : actions->childItems()) {
            if (!button->isVisible()) continue;
            CHECK(button->width() >= button->implicitWidth() - 0.5);
        }
    }
}

TEST_CASE("Devices settings cards place actions beside the name on wide screens", "[qml][settings][devices]") {
    QQmlEngine engine;
    auto root = createDevicesPage(engine, 900);
    QTest::qWait(150);
    maybeSave(root.get(), "-wide");

    const auto cards = visibleCards(root.get());
    REQUIRE(cards.size() == 3);
    for (auto* card : cards) {
        auto* title = namedIn(card, QStringLiteral("deviceCardTitle"));
        auto* actions = namedIn(card, QStringLiteral("deviceCardActions"));
        REQUIRE(title);
        REQUIRE(actions);
        const auto titleRect = rectIn(title, card);
        const auto actionsRect = rectIn(actions, card);
        CHECK(titleRect.width() >= std::min(title->implicitWidth(), 200.0) - 0.5);
        CHECK(actionsRect.left() >= titleRect.right());
        CHECK(actionsRect.top() < titleRect.bottom());
        CHECK(actionsRect.right() <= card->width() + 0.5);
        for (auto* button : actions->childItems()) {
            if (!button->isVisible()) continue;
            CHECK(button->width() >= button->implicitWidth() - 0.5);
        }
    }
}

TEST_CASE("Devices settings lets a blocked available device be unblocked", "[qml][settings][devices]") {
    auto* store = zinc::ui::DataStore::create(nullptr, nullptr);
    REQUIRE(store != nullptr);
    REQUIRE(store->initialize());
    REQUIRE(store->resetDatabase());
    const auto blockedId = QStringLiteral("8c1f6a2e-0000-4000-8000-000000000001");
    store->addUnpairedDevice(blockedId, QStringLiteral("Laptop"), QStringLiteral("192.168.100.200"));

    QQmlEngine engine;
    auto root = createDevicesPage(engine, 360);
    QTest::qWait(150);
    maybeSave(root.get(), "-blocked");

    QQuickItem* blockedCard = nullptr;
    for (auto* card : visibleCards(root.get())) {
        // The Available Devices card (the Blocked Devices section lists it too, without a pill).
        if (card->property("deviceId").toString() == blockedId
            && card->property("statusText").toString() == QStringLiteral("Blocked")) {
            blockedCard = card;
        }
    }
    REQUIRE(blockedCard);
    CHECK(blockedCard->property("status").toString() == QStringLiteral("blocked"));

    // The Blocked Devices section (hidden until the list loads) still shows its Unblock action.
    QList<QQuickItem*> sectionButtons;
    if (auto* window = qobject_cast<QQuickWindow*>(root.get())) {
        collectNamed(window->contentItem(), QStringLiteral("blockedDeviceUnblockButton"), sectionButtons);
    }
    REQUIRE(sectionButtons.size() == 1);
    CHECK(sectionButtons.constFirst()->width() > 0);
    CHECK(sectionButtons.constFirst()->height() > 0);

    auto* unblock = namedIn(blockedCard, QStringLiteral("deviceUnblockButton"));
    REQUIRE(QMetaObject::invokeMethod(unblock, "clicked"));
    QTest::qWait(50);
    CHECK_FALSE(store->isDeviceUnpaired(blockedId));
    CHECK(blockedCard->property("status").toString() != QStringLiteral("blocked"));
}
