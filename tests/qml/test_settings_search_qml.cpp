#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <QVariantMap>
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

template <typename T = QObject>
T* requireChild(QObject& root, const QString& name) {
    auto* child = root.findChild<T*>(name);
    REQUIRE(child != nullptr);
    return child;
}

QList<QQuickItem*> findVisualItems(QQuickItem* item, const QString& name) {
    QList<QQuickItem*> found;
    if (item->objectName() == name) {
        found.append(item);
    }
    for (auto* child : item->childItems()) {
        found.append(findVisualItems(child, name));
    }
    return found;
}

struct Host {
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QQuickWindow* window = nullptr;
    QObject* dialog = nullptr;
};

std::unique_ptr<Host> openHost() {
    registerTypesOnce();
    auto host = std::make_unique<Host>();
    QQmlComponent component(&host->engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "  width: 1000\n"
        "  height: 800\n"
        "  visible: true\n"
        "  SettingsDialog {\n"
        "    id: dialog\n"
        "    objectName: \"settingsDialog\"\n"
        "    parent: Overlay.overlay\n"
        "    Component.onCompleted: dialog.open()\n"
        "  }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SettingsDialogSearchHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);
    host->root.reset(component.create());
    REQUIRE(host->root);
    host->window = qobject_cast<QQuickWindow*>(host->root.get());
    REQUIRE(host->window);
    host->window->show();
    REQUIRE(QTest::qWaitForWindowExposed(host->window));
    host->dialog = requireChild(*host->root, QStringLiteral("settingsDialog"));
    REQUIRE(QTest::qWaitFor([&] { return host->dialog->property("opened").toBool(); }));
    REQUIRE_FALSE(host->dialog->property("isMobile").toBool());
    return host;
}


QVariantList results(Host& host) {
    return host.dialog->property("searchResults").toList();
}

void search(Host& host, const QString& query) {
    auto* field = requireChild<QQuickItem>(*host.root, QStringLiteral("settingsSearchField"));
    field->setProperty("text", query);
    QCoreApplication::processEvents();
}

QString field(const QVariant& entry, const char* name) {
    return entry.toMap().value(QString::fromLatin1(name)).toString();
}

} // namespace

TEST_CASE("QML: SettingsDialog search finds a setting row by its label", "[qml][settings][search]") {
    auto host = openHost();
    auto* list = requireChild<QQuickItem>(*host->root, QStringLiteral("settingsSearchResults"));
    CHECK_FALSE(list->isVisible());

    search(*host, QStringLiteral("word COUNT"));
    const auto found = results(*host);
    REQUIRE(found.size() >= 1);
    CHECK(field(found.first(), "label") == QStringLiteral("Display word count"));
    CHECK(field(found.first(), "tabLabel") == QStringLiteral("Editor"));
    CHECK(list->isVisible());
    CHECK(list->property("count").toInt() == found.size());
}

TEST_CASE("QML: SettingsDialog search ranks label prefixes first and matches tabs and sections", "[qml][settings][search]") {
    auto host = openHost();
    search(*host, QStringLiteral("theme"));
    auto found = results(*host);
    REQUIRE_FALSE(found.isEmpty());
    CHECK(field(found.first(), "label") == QStringLiteral("Theme"));

    search(*host, QStringLiteral("sync & sharing"));
    found = results(*host);
    REQUIRE_FALSE(found.isEmpty());
    CHECK(field(found.first(), "label") == QStringLiteral("Sync & Sharing"));
    CHECK(field(found.first(), "kind") == QStringLiteral("tab"));
}

TEST_CASE("QML: SettingsDialog search skips settings this platform hides", "[qml][settings][search]") {
    auto host = openHost();
    // Android-only row.
    search(*host, QStringLiteral("Back button on page tree"));
    CHECK(results(*host).isEmpty());
    auto* empty = requireChild<QQuickItem>(*host->root, QStringLiteral("settingsSearchEmpty"));
    CHECK(empty->isVisible());
}

TEST_CASE("QML: SettingsDialog opens a search result's page and scrolls to it", "[qml][settings][search]") {
    auto host = openHost();
    search(*host, QStringLiteral("Display last updated"));
    const auto found = results(*host);
    REQUIRE(found.size() == 1);

    QMetaObject::invokeMethod(host->dialog, "openSearchResult", Q_ARG(QVariant, 0));
    auto* stack = requireChild<QQuickItem>(*host->root, QStringLiteral("settingsPageStack"));
    CHECK(stack->property("currentIndex").toInt() == 3);
    auto* searchField = requireChild<QQuickItem>(*host->root, QStringLiteral("settingsSearchField"));
    CHECK(searchField->property("text").toString().isEmpty());

    // The row ends up inside the page's viewport and is highlighted.
    const auto highlights = findVisualItems(host->window->contentItem(), QStringLiteral("settingsSearchHighlight"));
    QQuickItem* shown = nullptr;
    REQUIRE(QTest::qWaitFor([&] {
        for (auto* h : highlights) {
            if (h->isVisible() && h->opacity() > 0) { shown = h; return true; }
        }
        return false;
    }));
    auto* viewport = shown->parentItem()->parentItem(); // flickable contentItem -> flickable
    REQUIRE(viewport);
    const QPointF top = shown->mapToItem(viewport, QPointF(0, 0));
    CHECK(top.y() >= 0);
    CHECK(top.y() + shown->height() <= viewport->height());
}
