#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QSettings>
#include <QStringList>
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
bool waitUntil(Predicate&& predicate, int timeoutMs = 1800) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) {
            return true;
        }
        QTest::qWait(10);
    }
    return predicate();
}

std::unique_ptr<QObject> createHost(QQmlEngine& engine,
                                    const QString& scope,
                                    bool seedData,
                                    const QUrl& url) {
    const QString qml = QStringLiteral(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 640\n"
        "    height: 420\n"
        "    visible: true\n"
        "    property string notebookId: \"\"\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        expansionStateScope: \"%1\"\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        Component.onCompleted: {\n"
        "            if (%2) {\n"
        "                if (DataStore) DataStore.resetDatabase()\n"
        "                resetToDefaults()\n"
        "                if (DataStore) notebookId = DataStore.createNotebook(\"Persist Notebook\")\n"
        "                const parentId = createPageWithNotebook(\"\", notebookId, { selectAfterCreate: false })\n"
        "                updatePageTitle(parentId, \"Parent\")\n"
        "                const childId = createPage(parentId, { selectAfterCreate: false })\n"
        "                updatePageTitle(childId, \"Child\")\n"
        "                loadPagesFromStorage()\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "}\n").arg(scope, seedData ? QStringLiteral("true") : QStringLiteral("false"));

    QQmlComponent component(&engine);
    component.setData(qml.toUtf8(), url);
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    window->show();
    QTest::qWait(30);
    return root;
}

QObject* requirePageTree(QObject* root) {
    auto* pageTree = root ? root->findChild<QObject*>(QStringLiteral("pageTree")) : nullptr;
    REQUIRE(pageTree);
    return pageTree;
}

int requireNotebookIndex(QObject* pageTree, const QString& notebookId) {
    QVariant notebookIndexVar;
    REQUIRE(QMetaObject::invokeMethod(pageTree,
        "indexOfNotebookId",
        Q_RETURN_ARG(QVariant, notebookIndexVar),
        Q_ARG(QVariant, notebookId)));
    const int index = notebookIndexVar.toInt();
    REQUIRE(index >= 0);
    return index;
}

bool expandedAt(QObject* pageTree, int rowIndex) {
    QVariant expandedVar;
    if (!QMetaObject::invokeMethod(pageTree,
        "expandedAtIndex",
        Q_RETURN_ARG(QVariant, expandedVar),
        Q_ARG(QVariant, rowIndex))) {
        return false;
    }
    return expandedVar.toBool();
}

} // namespace

TEST_CASE("QML: PageTree expansion state persists per client scope", "[qml][pagetree][settings]") {
    registerTypesOnce();

    QSettings settings;
    settings.remove(QStringLiteral("ui/page_tree_expansion_state"));

    QString notebookId;

    {
        QQmlEngine engine;
        auto root = createHost(engine,
                               QStringLiteral("client-a"),
                               true,
                               QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeExpansionClientASeed.qml")));
        REQUIRE(root);

        REQUIRE(waitUntil([&]() { return !root->property("notebookId").toString().isEmpty(); }));
        notebookId = root->property("notebookId").toString();
        REQUIRE(!notebookId.isEmpty());

        QObject* pageTree = requirePageTree(root.get());
        const int notebookIndex = requireNotebookIndex(pageTree, notebookId);

        REQUIRE(expandedAt(pageTree, notebookIndex));

        REQUIRE(QMetaObject::invokeMethod(pageTree,
            "toggleExpandedAtIndex",
            Q_ARG(QVariant, notebookIndex)));

        REQUIRE(waitUntil([&]() { return !expandedAt(pageTree, notebookIndex); }));
    }

    {
        QQmlEngine engine;
        auto root = createHost(engine,
                               QStringLiteral("client-a"),
                               false,
                               QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeExpansionClientARestore.qml")));
        REQUIRE(root);

        QObject* pageTree = requirePageTree(root.get());
        REQUIRE(waitUntil([&]() {
            QVariant idxVar;
            if (!QMetaObject::invokeMethod(pageTree,
                "indexOfNotebookId",
                Q_RETURN_ARG(QVariant, idxVar),
                Q_ARG(QVariant, notebookId))) {
                return false;
            }
            return idxVar.toInt() >= 0;
        }));
        const int notebookIndex = requireNotebookIndex(pageTree, notebookId);
        REQUIRE(!expandedAt(pageTree, notebookIndex));
    }

    {
        QQmlEngine engine;
        auto root = createHost(engine,
                               QStringLiteral("client-b"),
                               false,
                               QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeExpansionClientBFresh.qml")));
        REQUIRE(root);

        QObject* pageTree = requirePageTree(root.get());
        REQUIRE(waitUntil([&]() {
            QVariant idxVar;
            if (!QMetaObject::invokeMethod(pageTree,
                "indexOfNotebookId",
                Q_RETURN_ARG(QVariant, idxVar),
                Q_ARG(QVariant, notebookId))) {
                return false;
            }
            return idxVar.toInt() >= 0;
        }));

        const int notebookIndex = requireNotebookIndex(pageTree, notebookId);
        REQUIRE(expandedAt(pageTree, notebookIndex));
    }
}
