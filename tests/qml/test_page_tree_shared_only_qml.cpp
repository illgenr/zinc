#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

void registerTypesOnce() {
    static bool registered = false;
    if (registered) return;
    zinc::ui::registerQmlTypes();
    registered = true;
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

} // namespace

TEST_CASE("QML: PageTree shared-only mode hides local pages without deleting them",
          "[qml][pagetree][share]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(QByteArrayLiteral(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 640\n"
        "    height: 420\n"
        "    visible: true\n"
        "    function storedPages() { return DataStore.getAllPages().length }\n"
        "    function rowCount() { return pageTree.indexOfPageId('default-personal') >= 0 ? 1 : 0 }\n"
        "    function setSharedOnly(enabled) { pageTree.sharedOnly = enabled }\n"
        "    function save() { pageTree.savePagesToStorage({ preserveViewport: false }) }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        Component.onCompleted: {\n"
        "            DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            loadPagesFromStorage()\n"
        "        }\n"
        "    }\n"
        "}\n"),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeSharedOnlyHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    QTest::qWait(30);

    const auto call = [&](const char* method, const QVariant& arg = {}) {
        QVariant result;
        if (arg.isValid()) {
            REQUIRE(QMetaObject::invokeMethod(root.get(), method, Q_RETURN_ARG(QVariant, result), Q_ARG(QVariant, arg)));
        } else {
            REQUIRE(QMetaObject::invokeMethod(root.get(), method, Q_RETURN_ARG(QVariant, result)));
        }
        return result;
    };

    const int storedBefore = call("storedPages").toInt();
    REQUIRE(storedBefore > 0);
    REQUIRE(call("rowCount").toInt() == 1);

    call("setSharedOnly", true);
    REQUIRE(call("rowCount").toInt() == 0);

    // A write-back from the filtered tree must keep the hidden local pages.
    call("save");
    REQUIRE(call("storedPages").toInt() == storedBefore);

    call("setSharedOnly", false);
    REQUIRE(call("rowCount").toInt() == 1);
}
