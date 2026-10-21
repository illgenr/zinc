#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <chrono>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

QStringList* gTraceLines = nullptr;
QtMessageHandler gPreviousHandler = nullptr;

void messageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    if (gTraceLines && msg.contains(QStringLiteral("DEBUG_UI: BlockEditor loadTrace"))) {
        gTraceLines->append(msg);
    }
    if (gPreviousHandler) {
        gPreviousHandler(type, ctx, msg);
    }
}

struct TraceCapture {
    QStringList lines;
    TraceCapture() {
        gTraceLines = &lines;
        gPreviousHandler = qInstallMessageHandler(messageHandler);
    }
    ~TraceCapture() {
        qInstallMessageHandler(gPreviousHandler);
        gPreviousHandler = nullptr;
        gTraceLines = nullptr;
    }
    bool has(const QString& eventName) const {
        const QString needle = QStringLiteral("loadTrace ") + eventName + QStringLiteral(" ");
        for (const auto& line : lines) {
            if (line.contains(needle)) return true;
        }
        return false;
    }
};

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

std::unique_ptr<QObject> createHost(QQmlEngine& engine, bool debugUi) {
    QQmlComponent component(&engine);
    component.setData(
        QByteArray("import QtQuick\n"
                   "import QtQuick.Controls\n"
                   "import zinc\n"
                   "ApplicationWindow {\n"
                   "    width: 480\n"
                   "    height: 640\n"
                   "    visible: true\n"
                   "    Component.onCompleted: {\n"
                   "        DataStore.resetDatabase()\n"
                   "        DataStore.applyPageUpdates([{ pageId: \"p1\", title: \"Page\", parentId: \"\",\n"
                   "            depth: 0, sortOrder: 0, updatedAt: \"2026-01-01 00:00:00\",\n"
                   "            contentMarkdown: \"First\\n\\nSecond\" }])\n"
                   "        editor.loadPage(\"p1\")\n"
                   "    }\n"
                   "    BlockEditor {\n"
                   "        id: editor\n"
                   "        anchors.fill: parent\n"
                   "        debugUi: ") +
            (debugUi ? "true" : "false") +
            "\n"
            "    }\n"
            "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorLoadTraceHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    window->show();
    return root;
}

} // namespace

TEST_CASE("QML: BlockEditor traces page load visibility under debug-ui", "[qml][blockeditor][debug]") {
    registerTypesOnce();
    TraceCapture capture;
    QQmlEngine engine;
    auto root = createHost(engine, true);

    REQUIRE(waitUntil([&]() { return capture.has(QStringLiteral("loaded")); }));
    REQUIRE(waitUntil([&]() { return capture.has(QStringLiteral("frame")); }));
    REQUIRE(waitUntil([&]() { return capture.has(QStringLiteral("tick")); }));
    const QString loaded = capture.lines.filter(QStringLiteral("loadTrace loaded ")).first();
    REQUIRE(loaded.contains(QStringLiteral("\"pageId\":\"p1\"")));
    REQUIRE(loaded.contains(QStringLiteral("\"blocks\":2")));
    REQUIRE(loaded.contains(QStringLiteral("\"contentY\":")));
}

TEST_CASE("QML: BlockEditor load trace is silent without debug-ui", "[qml][blockeditor][debug]") {
    registerTypesOnce();
    TraceCapture capture;
    QQmlEngine engine;
    auto root = createHost(engine, false);

    QTest::qWait(800);
    REQUIRE(capture.lines.isEmpty());
}
