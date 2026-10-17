#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QStringList>
#include <QUrl>
#include <memory>

namespace {

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    lines.reserve(errors.size());
    for (const auto& error : errors) {
        lines.append(error.toString());
    }
    return lines.join('\n');
}

std::unique_ptr<QObject> createLogicHost(QQmlEngine& engine, const QByteArray& body) {
    QQmlComponent component(&engine);
    component.setData(
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/sync/ConflictQueue.js\" as Queue\n"
        "QtObject {\n" + body + "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ConflictQueueHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    auto root = std::unique_ptr<QObject>(component.create());
    REQUIRE(root);
    return root;
}

} // namespace

TEST_CASE("QML: ConflictQueue treats the shown or queued page as pending", "[qml][sync][conflict]") {
    QQmlEngine engine;
    auto root = createLogicHost(engine,
        "  property var queue: [{ pageId: \"b\" }]\n"
        "  property bool shown: Queue.isPending(\"a\", queue, \"a\")\n"
        "  property bool queued: Queue.isPending(\"\", queue, \"b\")\n"
        "  property bool fresh: Queue.isPending(\"a\", queue, \"c\")\n"
        "  property bool empty: Queue.isPending(\"a\", queue, \"\")\n");

    REQUIRE(root->property("shown").toBool());
    REQUIRE(root->property("queued").toBool());
    REQUIRE(!root->property("fresh").toBool());
    REQUIRE(!root->property("empty").toBool());
}

TEST_CASE("QML: ConflictQueue skips conflicts resolved while queued", "[qml][sync][conflict]") {
    QQmlEngine engine;
    auto root = createLogicHost(engine,
        "  property var result: Queue.nextOutstanding(\n"
        "      [{ pageId: \"a\" }, null, { pageId: \"b\" }, { pageId: \"c\" }],\n"
        "      pageId => pageId !== \"a\")\n"
        "  property string nextId: result.next ? result.next.pageId : \"\"\n"
        "  property int remaining: result.remaining.length\n"
        "  property string remainingId: result.remaining.length ? result.remaining[0].pageId : \"\"\n"
        "  property var drained: Queue.nextOutstanding([{ pageId: \"a\" }], pageId => false)\n"
        "  property bool drainedEmpty: drained.next === null && drained.remaining.length === 0\n");

    REQUIRE(root->property("nextId").toString() == QStringLiteral("b"));
    REQUIRE(root->property("remaining").toInt() == 1);
    REQUIRE(root->property("remainingId").toString() == QStringLiteral("c"));
    REQUIRE(root->property("drainedEmpty").toBool());
}
