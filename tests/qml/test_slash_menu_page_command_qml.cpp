#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QFile>
#include <QString>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QSignalSpy>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <memory>
#include "ui/qml_types.hpp"

namespace {

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

QQuickItem* findVisualItem(QQuickItem* item, const QString& name) {
    if (item->objectName() == name) return item;
    for (auto* child : item->childItems()) {
        if (auto* found = findVisualItem(child, name)) return found;
    }
    return nullptr;
}

} // namespace

TEST_CASE("QML: Page pickers show full paths only for duplicate titles", "[qml][slashmenu][links][paths]") {
    const auto width = GENERATE(320, 800);
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            id: host
            width: 320; height: 480; visible: true
            property var pages: [
                { pageId: "a", title: "Work", parentId: "" },
                { pageId: "b", title: "Personal", parentId: "" },
                { pageId: "c", title: "Notes", parentId: "a" },
                { pageId: "d", title: "Notes", parentId: "b" },
                { pageId: "e", title: "Unique", parentId: "a" }
            ]
            InlinePagePickerPopup {
                objectName: "inlinePicker"
                availablePages: host.pages
            }
            PagePickerDialog {
                objectName: "dialogPicker"
                pages: host.pages
            }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PagePickerPaths.qml")));
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    root->setProperty("width", width);
    const char* pickerName = "inlinePicker";
    SECTION("Inline slash picker") { pickerName = "inlinePicker"; }
    SECTION("Page link dialog") { pickerName = "dialogPicker"; }
    auto* picker = root->findChild<QObject*>(QString::fromLatin1(pickerName));
    REQUIRE(picker);
    if (QString::fromLatin1(pickerName) == "inlinePicker") {
        REQUIRE(QMetaObject::invokeMethod(picker, "updateMatches"));
    }
    REQUIRE(QMetaObject::invokeMethod(picker, "open"));
    QTest::qWait(100);
    for (auto id : {"c", "d", "e"}) {
        auto* path = findVisualItem(qobject_cast<QQuickWindow*>(root.get())->contentItem(),
            QStringLiteral("pagePath_%1").arg(id));
        REQUIRE(path);
        const auto expected = QString::fromLatin1(id) == "c" ? "Work > Notes"
            : QString::fromLatin1(id) == "d" ? "Personal > Notes" : "";
        REQUIRE(path->property("text").toString() == QString::fromLatin1(expected));
    }
    if (QString::fromLatin1(pickerName) == "inlinePicker") {
        picker->setProperty("currentIndex", 3);
        QSignalSpy selected(picker, SIGNAL(pageSelected(QString,QString)));
        REQUIRE(QMetaObject::invokeMethod(picker, "acceptCurrent"));
        REQUIRE(selected.count() == 1);
        REQUIRE(selected.at(0).at(0).toString() == "d");
        REQUIRE(selected.at(0).at(1).toString() == "Notes");
    }
}

TEST_CASE("QML: SlashMenu uses 'Page' command label", "[qml][slashmenu]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/SlashMenu.qml"));
    REQUIRE(!contents.isEmpty());

    REQUIRE(contents.contains(QStringLiteral("label: QT_TR_NOOP(\"Page\")")));
    REQUIRE(!contents.contains(QStringLiteral("Link to page")));
}

TEST_CASE("QML: Slash picker displays paths from persisted page tree data", "[qml][slashmenu][paths]") {
    const auto width = GENERATE(320, 800);
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 320; height: 480; visible: true
            PageTree { id: tree; visible: false }
            InlinePagePickerPopup { id: picker; availablePages: tree.getAllPages() }
            function showPicker() { picker.openAt(0, 0, "hyper") }
            Component.onCompleted: {
                DataStore.resetDatabase()
                const notebookId = DataStore.createNotebook("Path test")
                const pages = [
                    { pageId: "path_work", title: "Work", parentId: "", depth: 0 },
                    { pageId: "path_personal", title: "Personal", parentId: "", depth: 0 },
                    { pageId: "path_a", title: "Hypersigil", parentId: "path_work", depth: 1 },
                    { pageId: "path_b", title: "Hypersigil", parentId: "path_personal", depth: 1 }
                ]
                pages.forEach(p => {
                    p.notebookId = notebookId
                    p.contentMarkdown = ""
                    DataStore.savePage(p)
                })
                tree.loadPagesFromStorage()
                picker.availablePages = tree.getAllPages()
            }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PersistedPickerPaths.qml")));
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    root->setProperty("width", width);
    REQUIRE(QMetaObject::invokeMethod(root.get(), "showPicker"));
    QTest::qWait(100);
    auto* content = qobject_cast<QQuickWindow*>(root.get())->contentItem();
    for (auto id : {"path_a", "path_b"}) {
        auto* path = findVisualItem(content, QStringLiteral("pagePath_%1").arg(id));
        REQUIRE(path);
        REQUIRE(path->isVisible());
        REQUIRE(path->width() > 0);
        REQUIRE(path->height() > 0);
        const auto parentTitle = QString::fromLatin1(id) == "path_a" ? "Work" : "Personal";
        REQUIRE(path->property("text").toString() ==
            QStringLiteral("Path test > %1 > Hypersigil").arg(parentTitle));
    }
}

TEST_CASE("QML: Page picker create button creates despite a partial existing match", "[qml][slashmenu][links]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            id: host
            property string parentId: ""
            property var createdPage: ({})
            PageTree { id: tree; visible: false }
            InlinePagePickerPopup {
                id: picker
                objectName: "picker"
                parentPageId: host.parentId
                queryText: "Project"
                availablePages: [{ pageId: "existing", title: "Project notes" }]
                onCreatePageRequested: function(title) {
                    const id = tree.createPage(parentPageId, { initialTitle: title, selectAfterCreate: false })
                    host.createdPage = DataStore.getPage(id)
                }
            }
            Component.onCompleted: {
                DataStore.initialize()
                parentId = tree.createPage("", { initialTitle: "Parent", selectAfterCreate: false })
            }
        }
    )", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/PagePickerCreate.qml")));
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    REQUIRE_FALSE(root->property("parentId").toString().isEmpty());
    auto* picker = root->findChild<QObject*>(QStringLiteral("picker"));
    REQUIRE(picker);
    REQUIRE(QMetaObject::invokeMethod(picker, "updateMatches"));
    QSignalSpy created(picker, SIGNAL(createPageRequested(QString)));
    QSignalSpy selected(picker, SIGNAL(pageSelected(QString,QString)));
    QObject* createButton = nullptr;
    for (auto* child : picker->findChildren<QObject*>()) {
        if (child->property("text").toString().startsWith(QStringLiteral("Create \"")) &&
            child->metaObject()->indexOfSignal("clicked()") >= 0) createButton = child;
    }
    REQUIRE(createButton);
    REQUIRE(QMetaObject::invokeMethod(createButton, "clicked"));
    REQUIRE(created.count() == 1);
    REQUIRE(created.at(0).at(0).toString() == QStringLiteral("Project"));
    REQUIRE(selected.count() == 0);
    const auto page = root->property("createdPage").toMap();
    REQUIRE(page.value("parentId").toString() == root->property("parentId").toString());
    REQUIRE_FALSE(page.value("parentId").toString().isEmpty());
    REQUIRE(page.value("title").toString() == QStringLiteral("Project"));
    REQUIRE(page.value("depth").toInt() == 2);
}
