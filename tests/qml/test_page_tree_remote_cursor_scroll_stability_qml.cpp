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

QQuickWindow* requireWindow(QObject* root) {
    auto* window = qobject_cast<QQuickWindow*>(root);
    REQUIRE(window);
    return window;
}

QObject* findOrNull(QObject* root, const char* objectName) {
    if (!root) return nullptr;
    return root->findChild<QObject*>(QString::fromLatin1(objectName));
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

qreal maxContentY(QObject* pageList) {
    const qreal contentHeight = pageList->property("contentHeight").toReal();
    const qreal height = pageList->property("height").toReal();
    return std::max<qreal>(0.0, contentHeight - height);
}

} // namespace

TEST_CASE("QML: PageTree scroll stays stable under remote cursor position churn", "[qml][pagetree][sync][cursor][scroll]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 420\n"
        "    height: 520\n"
        "    visible: true\n"
        "    PageTree {\n"
        "        id: pageTree\n"
        "        objectName: \"pageTree\"\n"
        "        anchors.fill: parent\n"
        "        showNewPageButton: false\n"
        "        showNewNotebookButton: false\n"
        "        showSortButton: false\n"
        "        Component.onCompleted: {\n"
        "            if (DataStore) DataStore.resetDatabase()\n"
        "            resetToDefaults()\n"
        "            let pages = getAllPages()\n"
        "            let baseOrder = pages.length\n"
        "            for (let i = 0; i < 110; i++) {\n"
        "                pages.push({\n"
        "                    pageId: \"cursor_bulk_\" + i,\n"
        "                    notebookId: \"\",\n"
        "                    title: \"Page with long title around wrap threshold \" + i,\n"
        "                    parentId: \"\",\n"
        "                    depth: 0,\n"
        "                    sortOrder: baseOrder + i\n"
        "                })\n"
        "            }\n"
        "            if (DataStore) DataStore.saveAllPages(pages)\n"
        "            loadPagesFromStorage()\n"
        "        }\n"
        "    }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeRemoteCursorScrollStabilityHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* window = requireWindow(root.get());
    window->show();
    QTest::qWait(80);

    auto* pageTree = findOrNull(root.get(), "pageTree");
    REQUIRE(pageTree);
    auto* pageList = findOrNull(pageTree, "pageTree_list");
    REQUIRE(pageList);

    REQUIRE(waitUntil([&]() {
        return pageList->property("contentHeight").toReal() > pageList->property("height").toReal() + 400.0;
    }));

    REQUIRE(QMetaObject::invokeMethod(pageList, "positionViewAtEnd"));
    QTest::qWait(30);

    REQUIRE(waitUntil([&]() {
        const qreal initialMax = maxContentY(pageList);
        const qreal initialTarget = std::max<qreal>(0.0, initialMax - 24.0);
        pageList->setProperty("contentY", initialTarget);
        return pageList->property("contentY").toReal() > 100.0;
    }));
    const qreal startY = pageList->property("contentY").toReal();
    const qreal startGap = std::max<qreal>(0.0, maxContentY(pageList) - startY);

    QVariant pagesVariant;
    REQUIRE(QMetaObject::invokeMethod(pageTree, "getAllPages", Q_RETURN_ARG(QVariant, pagesVariant)));
    const auto pages = pagesVariant.toList();
    REQUIRE(!pages.empty());
    const auto targetPageId = pages.back().toMap().value(QStringLiteral("pageId")).toString();
    REQUIRE(!targetPageId.isEmpty());

    for (int i = 0; i < 120; ++i) {
        QVariantMap cursor;
        cursor.insert(QStringLiteral("pageId"), targetPageId);
        cursor.insert(QStringLiteral("deviceId"), QStringLiteral("peer-a"));
        cursor.insert(QStringLiteral("blockIndex"), 0);
        cursor.insert(QStringLiteral("cursorPos"), i % 200);
        QVariantList cursors;
        cursors.push_back(cursor);
        pageTree->setProperty("remoteCursors", cursors);
        if ((i % 12) == 0) {
            QTest::qWait(5);
        }
    }

    REQUIRE(waitUntil([&]() {
        const qreal y = pageList->property("contentY").toReal();
        return y <= maxContentY(pageList) + 0.5;
    }));

    const qreal finalY = pageList->property("contentY").toReal();
    const qreal finalMax = maxContentY(pageList);
    const qreal finalGap = std::max<qreal>(0.0, finalMax - finalY);

    CAPTURE(startY, startGap, finalY, finalMax, finalGap);
    REQUIRE(finalY >= -0.5);
    REQUIRE(finalY <= finalMax + 0.5);
    REQUIRE(finalGap <= 260.0);
}
