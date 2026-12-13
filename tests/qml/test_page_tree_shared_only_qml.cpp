#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <memory>

#include "ui/models/PageTreeModel.hpp"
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
        "    function sharedPagesFirst() { return pageTree.sharedPagesFirst && GeneralPreferences.pageTreeSharedPagesFirst }\n"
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

    // Shared pages are listed above local pages unless the user turns it off.
    REQUIRE(call("sharedPagesFirst").toBool());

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

TEST_CASE("QML: PageTree lists pages you share under Shared by me and opens them",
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
        "    property string pageId: ''\n"
        "    property string openedPageId: ''\n"
        "    function share() {\n"
        "        DataStore.saveSharedContact('contact-alice', 'Alice', 'Alice Phone', 'channel-alice', '127.0.0.1', 47888)\n"
        "        DataStore.setPageShareAccess(pageId, 'contact-alice', 'edit')\n"
        "        pageTree.loadPagesFromStorage()\n"
        "    }\n"
        "    function tap(kind, pageId, notebookId, title) { pageTree.handleRowTap(kind, pageId, notebookId, title) }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        onPageSelected: function(id, title) { openedPageId = id }\n"
        "        Component.onCompleted: {\n"
        "            DataStore.resetDatabase()\n"
        "            pageId = DataStore.createPage('Shared Lists', '', '', 0, 0)\n"
        "            loadPagesFromStorage()\n"
        "        }\n"
        "    }\n"
        "}\n"),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeOutgoingShareHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    QTest::qWait(30);
    auto* model = root->findChild<zinc::ui::PageTreeModel*>();
    REQUIRE(model);

    const auto sharedRows = [&]() {
        QStringList rows;
        for (int i = 0; i < model->count(); ++i) {
            const auto row = model->get(i);
            const auto kind = row.value(QStringLiteral("kind")).toString();
            if (!kind.startsWith(QStringLiteral("shared"))) continue;
            const auto id = row.value(QStringLiteral("pageId")).toString();
            rows.append(QString::number(row.value(QStringLiteral("depth")).toInt()) + QLatin1Char(' ') + kind
                        + QLatin1Char(' ') + (id.isEmpty() ? row.value(QStringLiteral("title")).toString() : id));
        }
        return rows;
    };
    const auto pageId = root->property("pageId").toString();
    REQUIRE_FALSE(pageId.isEmpty());
    REQUIRE(sharedRows().isEmpty());

    QVariant ignored;
    REQUIRE(QMetaObject::invokeMethod(root.get(), "share", Q_RETURN_ARG(QVariant, ignored)));
    REQUIRE(sharedRows() == QStringList{
        QStringLiteral("0 shared-root Shared"),
        QStringLiteral("1 shared-direction Shared by me"),
        QStringLiteral("2 shared-user Alice"),
        QStringLiteral("3 shared-out-page ") + pageId,
    });

    QVariantMap outgoing;
    for (int i = 0; i < model->count(); ++i) {
        if (model->get(i).value(QStringLiteral("kind")).toString() == QStringLiteral("shared-out-page")) {
            outgoing = model->get(i);
        }
    }
    REQUIRE(QMetaObject::invokeMethod(root.get(), "tap", Q_RETURN_ARG(QVariant, ignored),
                                      Q_ARG(QVariant, outgoing.value(QStringLiteral("kind"))),
                                      Q_ARG(QVariant, outgoing.value(QStringLiteral("pageId"))),
                                      Q_ARG(QVariant, outgoing.value(QStringLiteral("notebookId"))),
                                      Q_ARG(QVariant, outgoing.value(QStringLiteral("title")))));
    REQUIRE(root->property("openedPageId").toString() == pageId);
}

TEST_CASE("QML: PageTree expands outgoing shared notebooks to show and open added pages",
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
        "    property string notebookId: ''\n"
        "    property string pageId: ''\n"
        "    property string subPageId: ''\n"
        "    property string openedPageId: ''\n"
        "    function shareNotebook() {\n"
        "        DataStore.saveSharedContact('contact-server', 'Zinc Server', 'Server', 'channel-server', '127.0.0.1', 47888)\n"
        "        DataStore.setNotebookShareAccess(notebookId, 'contact-server', 'edit')\n"
        "        pageTree.loadPagesFromStorage()\n"
        "    }\n"
        "    function addPages() {\n"
        "        pageId = pageTree.createPageWithNotebook('', notebookId, { title: 'Guide', selectAfterCreate: false })\n"
        "        subPageId = pageTree.createPage(pageId, { title: 'Install', selectAfterCreate: false })\n"
        "    }\n"
        "    function tap(kind, pageId, notebookId, title) { pageTree.handleRowTap(kind, pageId, notebookId, title) }\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        onPageSelected: function(id, title) { openedPageId = id }\n"
        "        Component.onCompleted: {\n"
        "            DataStore.resetDatabase()\n"
        "            notebookId = DataStore.createNotebook('ZincDocs', 0)\n"
        "            loadPagesFromStorage()\n"
        "        }\n"
        "    }\n"
        "}\n"),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeOutgoingNotebookShareHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    QTest::qWait(30);
    auto* model = root->findChild<zinc::ui::PageTreeModel*>();
    REQUIRE(model);

    const auto sharedRows = [&]() {
        QStringList rows;
        for (int i = 0; i < model->count(); ++i) {
            const auto row = model->get(i);
            const auto kind = row.value(QStringLiteral("kind")).toString();
            if (!kind.startsWith(QStringLiteral("shared"))) continue;
            const auto id = row.value(QStringLiteral("pageId")).toString();
            rows.append(QString::number(row.value(QStringLiteral("depth")).toInt()) + QLatin1Char(' ') + kind
                        + QLatin1Char(' ') + (id.isEmpty() ? row.value(QStringLiteral("title")).toString() : id));
        }
        return rows;
    };
    const auto findSharedRow = [&](const QString& kind, const QString& pageId = {}) -> int {
        for (int i = 0; i < model->count(); ++i) {
            const auto row = model->get(i);
            if (row.value(QStringLiteral("kind")).toString() != kind) continue;
            if (!pageId.isEmpty() && row.value(QStringLiteral("pageId")).toString() != pageId) continue;
            return i;
        }
        return -1;
    };

    QVariant ignored;
    REQUIRE(QMetaObject::invokeMethod(root.get(), "shareNotebook", Q_RETURN_ARG(QVariant, ignored)));
    REQUIRE(sharedRows() == QStringList{
        QStringLiteral("0 shared-root Shared"),
        QStringLiteral("1 shared-direction Shared by me"),
        QStringLiteral("2 shared-user Zinc Server"),
        QStringLiteral("3 shared-out-notebook ZincDocs"),
    });
    const int emptyNbIdx = findSharedRow(QStringLiteral("shared-out-notebook"));
    REQUIRE(emptyNbIdx >= 0);
    REQUIRE_FALSE(model->get(emptyNbIdx).value(QStringLiteral("hasChildren")).toBool());

    REQUIRE(QMetaObject::invokeMethod(root.get(), "addPages", Q_RETURN_ARG(QVariant, ignored)));
    const auto pageId = root->property("pageId").toString();
    const auto subPageId = root->property("subPageId").toString();
    REQUIRE_FALSE(pageId.isEmpty());
    REQUIRE_FALSE(subPageId.isEmpty());

    REQUIRE(sharedRows() == QStringList{
        QStringLiteral("0 shared-root Shared"),
        QStringLiteral("1 shared-direction Shared by me"),
        QStringLiteral("2 shared-user Zinc Server"),
        QStringLiteral("3 shared-out-notebook ZincDocs"),
        QStringLiteral("4 shared-out-page ") + pageId,
        QStringLiteral("5 shared-out-page ") + subPageId,
    });

    const int nbIdx = findSharedRow(QStringLiteral("shared-out-notebook"));
    const int pageIdx = findSharedRow(QStringLiteral("shared-out-page"), pageId);
    const int subPageIdx = findSharedRow(QStringLiteral("shared-out-page"), subPageId);
    REQUIRE(nbIdx >= 0);
    REQUIRE(pageIdx >= 0);
    REQUIRE(subPageIdx >= 0);
    REQUIRE(model->get(nbIdx).value(QStringLiteral("hasChildren")).toBool());
    REQUIRE(model->get(pageIdx).value(QStringLiteral("hasChildren")).toBool());

    const auto nbRow = model->get(nbIdx);
    // Tap to collapse: child pages hide.
    REQUIRE(QMetaObject::invokeMethod(root.get(), "tap", Q_RETURN_ARG(QVariant, ignored),
                                      Q_ARG(QVariant, nbRow.value(QStringLiteral("kind"))),
                                      Q_ARG(QVariant, nbRow.value(QStringLiteral("pageId"))),
                                      Q_ARG(QVariant, nbRow.value(QStringLiteral("notebookId"))),
                                      Q_ARG(QVariant, nbRow.value(QStringLiteral("title")))));
    REQUIRE_FALSE(model->get(nbIdx).value(QStringLiteral("expanded")).toBool());
    REQUIRE_FALSE(model->get(pageIdx).value(QStringLiteral("rowVisible")).toBool());
    REQUIRE_FALSE(model->get(subPageIdx).value(QStringLiteral("rowVisible")).toBool());

    // Tap again to expand: child pages become visible.
    REQUIRE(QMetaObject::invokeMethod(root.get(), "tap", Q_RETURN_ARG(QVariant, ignored),
                                      Q_ARG(QVariant, nbRow.value(QStringLiteral("kind"))),
                                      Q_ARG(QVariant, nbRow.value(QStringLiteral("pageId"))),
                                      Q_ARG(QVariant, nbRow.value(QStringLiteral("notebookId"))),
                                      Q_ARG(QVariant, nbRow.value(QStringLiteral("title")))));
    REQUIRE(model->get(nbIdx).value(QStringLiteral("expanded")).toBool());
    REQUIRE(model->get(pageIdx).value(QStringLiteral("rowVisible")).toBool());
    REQUIRE(model->get(subPageIdx).value(QStringLiteral("rowVisible")).toBool());

    // Tapping a child shared-out-page opens it.
    const auto pageRow = model->get(pageIdx);
    REQUIRE(QMetaObject::invokeMethod(root.get(), "tap", Q_RETURN_ARG(QVariant, ignored),
                                      Q_ARG(QVariant, pageRow.value(QStringLiteral("kind"))),
                                      Q_ARG(QVariant, pageRow.value(QStringLiteral("pageId"))),
                                      Q_ARG(QVariant, pageRow.value(QStringLiteral("notebookId"))),
                                      Q_ARG(QVariant, pageRow.value(QStringLiteral("title")))));
    REQUIRE(root->property("openedPageId").toString() == pageId);
}
