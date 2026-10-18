#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QUrl>
#include <chrono>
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

template <typename Predicate>
bool waitUntil(Predicate&& predicate, int timeoutMs = 2000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) {
            return true;
        }
        QTest::qWait(10);
    }
    return predicate();
}

struct Host {
    std::unique_ptr<QObject> root;
    QObject* editor = nullptr;
    QQuickItem* indicator = nullptr;

    bool indicatorShown() const { return indicator->isVisible() && indicator->opacity() > 0.99; }
};

Host createHost(QQmlEngine& engine, const QString& markdown) {
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 480\n"
        "    height: 640\n"
        "    visible: true\n"
        "    property alias editor: editor\n"
        "    property string initialMarkdown: \"\"\n"
        "    function load() {\n"
        "        DataStore.resetDatabase()\n"
        "        DataStore.applyPageUpdates([{ pageId: \"p1\", title: \"Page\", parentId: \"\",\n"
        "            depth: 0, sortOrder: 0, updatedAt: \"2026-01-01 00:00:00\",\n"
        "            contentMarkdown: initialMarkdown }])\n"
        "        editor.loadPage(\"p1\")\n"
        "    }\n"
        "    function applyRemote(markdown) {\n"
        "        DataStore.applyPageUpdates([{ pageId: \"p1\", title: \"Page\", parentId: \"\",\n"
        "            depth: 0, sortOrder: 0, updatedAt: \"2026-01-01 00:00:05\",\n"
        "            contentMarkdown: markdown }])\n"
        "    }\n"
        "    BlockEditor {\n"
        "        id: editor\n"
        "        anchors.fill: parent\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorSyncLoadingHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    Host host;
    host.root.reset(component.create());
    REQUIRE(host.root);
    auto* window = qobject_cast<QQuickWindow*>(host.root.get());
    REQUIRE(window);
    window->show();
    host.root->setProperty("initialMarkdown", markdown);
    REQUIRE(QMetaObject::invokeMethod(host.root.get(), "load"));
    host.editor = host.root->property("editor").value<QObject*>();
    REQUIRE(host.editor);
    host.indicator = host.editor->findChild<QQuickItem*>(QStringLiteral("pageSyncLoadingIndicator"));
    REQUIRE(host.indicator);
    return host;
}

} // namespace

TEST_CASE("QML: BlockEditor shows a sync loading indicator for an empty page while sync is pending",
          "[qml][blockeditor][sync]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine, QString());

    REQUIRE_FALSE(host.indicatorShown());
    host.editor->setProperty("contentLoadingHint", true);
    REQUIRE(waitUntil([&]() { return host.indicatorShown(); }));

    // Content arriving from sync replaces the indicator even while the hint is still set.
    REQUIRE(QMetaObject::invokeMethod(host.root.get(), "applyRemote",
                                      Q_ARG(QVariant, QStringLiteral("Synced body"))));
    REQUIRE(waitUntil([&]() { return !host.indicator->isVisible(); }));
}

TEST_CASE("QML: BlockEditor hides the sync loading indicator when the hint clears",
          "[qml][blockeditor][sync]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine, QString());

    host.editor->setProperty("contentLoadingHint", true);
    REQUIRE(waitUntil([&]() { return host.indicatorShown(); }));
    host.editor->setProperty("contentLoadingHint", false);
    REQUIRE(waitUntil([&]() { return !host.indicator->isVisible(); }));
}

TEST_CASE("QML: BlockEditor never shows the sync loading indicator over existing content",
          "[qml][blockeditor][sync]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine, QStringLiteral("Local body"));

    host.editor->setProperty("contentLoadingHint", true);
    QTest::qWait(800);
    REQUIRE_FALSE(host.indicator->isVisible());
}

TEST_CASE("QML: BlockEditor saves sooner while a sync peer is connected", "[qml][blockeditor][sync][perf]") {
    registerTypesOnce();
    QQmlEngine engine;
    auto host = createHost(engine, QStringLiteral("Body"));

    const auto debounce = [&]() { return host.editor->property("autosaveDebounceMs").toInt(); };
    const auto maxFlush = [&]() { return host.editor->property("autosaveMaxFlushMs").toInt(); };

    // Offline: no peer to deliver to, so keep disk writes infrequent.
    REQUIRE(debounce() == 1000);
    REQUIRE(maxFlush() == 2000);

    // A peer is connected but has not confirmed realtime sync (or has it off).
    host.editor->setProperty("peerSyncConnected", true);
    REQUIRE(debounce() <= 250);
    REQUIRE(maxFlush() <= 500);

    host.editor->setProperty("realtimeSyncEnabled", true);
    REQUIRE(debounce() == 1);
    REQUIRE(maxFlush() == 50);
}
