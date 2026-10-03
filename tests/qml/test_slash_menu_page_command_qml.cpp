#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QSignalSpy>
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

} // namespace

TEST_CASE("QML: SlashMenu uses 'Page' command label", "[qml][slashmenu]") {
    const auto contents = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/SlashMenu.qml"));
    REQUIRE(!contents.isEmpty());

    REQUIRE(contents.contains(QStringLiteral("label: \"Page\"")));
    REQUIRE(!contents.contains(QStringLiteral("Link to page")));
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
