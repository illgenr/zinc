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

TEST_CASE("QML: PageTree keeps bottom viewport stable during sync-like reload bursts", "[qml][pagetree][sync][scroll]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 520\n"
        "    height: 560\n"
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
        "            for (let i = 0; i < 120; i++) {\n"
        "                pages.push({\n"
        "                    pageId: \"bulk_\" + i,\n"
        "                    notebookId: \"\",\n"
        "                    title: \"Bulk \" + i,\n"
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
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PageTreeSyncScrollStabilityHost.qml")));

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

    const int initialRevision = pageTree->property("_loadPagesRevision").toInt();
    REQUIRE(waitUntil([&]() {
        return pageTree->property("_loadPagesRevision").toInt() >= initialRevision;
    }));
    QTest::qWait(120);
    const int stabilizedRevision = pageTree->property("_loadPagesRevision").toInt();
    REQUIRE(waitUntil([&]() {
        return pageTree->property("_loadPagesRevision").toInt() == stabilizedRevision;
    }, 400));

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
    const auto lastPageId = pages.back().toMap().value(QStringLiteral("pageId")).toString();
    REQUIRE(!lastPageId.isEmpty());

    for (int i = 0; i < 40; ++i) {
        const QString title = (i % 2 == 0)
            ? QStringLiteral("Long sync title %1 ").arg(i) + QString(90, QLatin1Char('x'))
            : QStringLiteral("Short %1").arg(i);
        REQUIRE(QMetaObject::invokeMethod(pageTree,
            "updatePageTitle",
            Q_ARG(QVariant, QVariant(lastPageId)),
            Q_ARG(QVariant, QVariant(title))));
    }

    REQUIRE(waitUntil([&]() {
        const qreal y = pageList->property("contentY").toReal();
        return y <= maxContentY(pageList) + 0.5;
    }));
    QTest::qWait(80);

    const qreal finalY = pageList->property("contentY").toReal();
    const qreal finalMax = maxContentY(pageList);
    const qreal finalGap = std::max<qreal>(0.0, finalMax - finalY);

    CAPTURE(startY, startGap, finalY, finalMax, finalGap);
    REQUIRE(finalY >= -0.5);
    REQUIRE(finalY <= finalMax + 0.5);
    REQUIRE(finalGap <= 420.0);
}
