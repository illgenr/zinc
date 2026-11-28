#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <memory>

#include "ui/ExtensionRegistry.hpp"
#include "ui/SchemeReplController.hpp"
#include <QSettings>
#include "ui/qml_types.hpp"

using zinc::ui::ExtensionRegistry;

namespace {

QString fixture(const QString& relative) {
    return QStringLiteral(ZINC_EXTENSION_FIXTURES_DIR "/") + relative;
}

void installFixture(const QString& package, const QString& root, const QString& folder) {
    const QDir dir(root);
    REQUIRE(dir.mkpath(folder));
    for (const QString& name : {QStringLiteral("manifest.json"), QStringLiteral("main.scm")}) {
        REQUIRE(QFile::copy(fixture("packages/" + package + "/" + name),
                            dir.filePath(folder + "/" + name)));
    }
}

QVariantMap entryFor(const ExtensionRegistry& registry, const QString& id) {
    for (const QVariant& item : registry.extensions()) {
        if (item.toMap().value("id").toString() == id) return item.toMap();
    }
    return {};
}

QList<QQuickItem*> findItems(QQuickItem* item, const QString& name) {
    QList<QQuickItem*> found;
    if (item->objectName() == name) found.append(item);
    for (auto* child : item->childItems()) found.append(findItems(child, name));
    return found;
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

}  // namespace

TEST_CASE("ExtensionRegistry lists installed packages from their manifests", "[extensions-settings]") {
    QTemporaryDir root;
    installFixture("sort-lines", root.path(), "sort-lines");
    installFixture("word-count", root.path(), "word-count");
    REQUIRE(QDir(root.path()).mkpath("broken"));

    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    REQUIRE(registry.extensions().size() == 3);

    const QVariantMap broken = registry.extensions().front().toMap();
    CHECK(broken.value("folderName") == "broken");
    CHECK(broken.value("name") == "broken");
    CHECK_FALSE(broken.value("valid").toBool());
    CHECK_FALSE(broken.value("enabled").toBool());
    CHECK(broken.value("issues").toList().front().toMap().value("path") == "manifest.json");

    const QVariantMap sort = entryFor(registry, "org.example.sort-lines");
    CHECK(sort.value("name") == "Line tools");
    CHECK(sort.value("version") == "1.0.0");
    CHECK(sort.value("valid").toBool());
    CHECK(sort.value("enabled").toBool());  // enabled until switched off
    const QVariantMap command = sort.value("commands").toList().front().toMap();
    CHECK(command.value("title") == "Sort selected lines");
    CHECK(command.value("capabilities").toStringList()
          == QStringList{"selection.read", "selection.replace"});
}

TEST_CASE("ExtensionRegistry keeps a disabled package off across restarts", "[extensions-settings]") {
    QTemporaryDir root;
    installFixture("word-count", root.path(), "word-count");
    {
        ExtensionRegistry registry(root.path());
        if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
        QSignalSpy toggled(&registry, &ExtensionRegistry::extensionEnabledChanged);
        REQUIRE(registry.setExtensionEnabled("org.example.word-count", false));
        CHECK_FALSE(registry.isExtensionEnabled("org.example.word-count"));
        REQUIRE(toggled.size() == 1);
        CHECK(toggled.front().at(1).toBool() == false);
        CHECK_FALSE(registry.setExtensionEnabled("org.example.word-count", false));  // no change
        CHECK_FALSE(registry.setExtensionEnabled("org.example.unknown", false));
    }
    ExtensionRegistry reopened(root.path());
    CHECK_FALSE(reopened.isExtensionEnabled("org.example.word-count"));
    REQUIRE(reopened.setExtensionEnabled("org.example.word-count", true));
    CHECK(ExtensionRegistry(root.path()).isExtensionEnabled("org.example.word-count"));
}

TEST_CASE("ExtensionRegistry picks up a newly copied package", "[extensions-settings]") {
    QTemporaryDir root;
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    REQUIRE(registry.extensions().isEmpty());
    QSignalSpy changed(&registry, &ExtensionRegistry::extensionsChanged);
    installFixture("sort-lines", root.path(), "sort-lines");
    // The folder watcher reloads on its own; Reload covers changes inside a package folder.
    REQUIRE(QTest::qWaitFor([&] { return registry.extensions().size() == 1; }, 5000));
    CHECK(changed.size() >= 1);
}

TEST_CASE("ExtensionRegistry skips discovery when the recovery switch is set", "[extensions-settings]") {
    QTemporaryDir root;
    installFixture("sort-lines", root.path(), "sort-lines");
    qputenv("ZINC_DISABLE_EXTENSIONS", "1");
    ExtensionRegistry registry(root.path());
    qunsetenv("ZINC_DISABLE_EXTENSIONS");
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    CHECK(registry.discoveryDisabled());
    CHECK(registry.extensions().isEmpty());
}

TEST_CASE("QML: Extensions settings page shows packages and toggles them", "[qml][extensions-settings]") {
    zinc::ui::registerQmlTypes();
    QTemporaryDir root;
    installFixture("sort-lines", root.path(), "sort-lines");
    installFixture("word-count", root.path(), "word-count");
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");

    QQmlEngine engine;
    engine.rootContext()->setContextProperty("testRegistry", &registry);
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import zinc\n"
        "Window {\n"
        "  width: 700; height: 700; visible: true\n"
        "  ExtensionsSettingsPage { anchors.fill: parent; registry: testRegistry }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ExtensionsSettingsHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> rootObject(component.create());
    auto* window = qobject_cast<QQuickWindow*>(rootObject.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));

    const auto cards = findItems(window->contentItem(), "extensionCard");
    REQUIRE(cards.size() == 2);
    CHECK_FALSE(findItems(window->contentItem(), "extensionsEmptyState").front()->isVisible());
    const auto names = findItems(window->contentItem(), "extensionName");
    REQUIRE(names.size() == 2);
    CHECK(names[0]->property("text").toString() == "Line tools 1.0.0");
    const auto commands = findItems(window->contentItem(), "extensionCommand");
    REQUIRE(commands.size() == 2);
    CHECK(commands[0]->property("text").toString()
          == "• Sort selected lines (Reads the selection, Replaces the selection)");

    auto switches = findItems(window->contentItem(), "extensionEnabledSwitch");
    REQUIRE(switches.size() == 2);
    CHECK(switches[0]->property("checked").toBool());
    QTest::mouseClick(window, Qt::LeftButton, {},
                      switches[0]->mapToScene(QPointF(switches[0]->width() / 2,
                                                      switches[0]->height() / 2)).toPoint());
    REQUIRE(QTest::qWaitFor([&] { return !registry.isExtensionEnabled("org.example.sort-lines"); }));
    CHECK(registry.isExtensionEnabled("org.example.word-count"));
    switches = findItems(window->contentItem(), "extensionEnabledSwitch");
    REQUIRE(switches.size() == 2);
    CHECK_FALSE(switches[0]->property("checked").toBool());
}

TEST_CASE("QML: Extensions settings page explains an empty folder and broken packages",
          "[qml][extensions-settings]") {
    zinc::ui::registerQmlTypes();
    QTemporaryDir root;
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");

    QQmlEngine engine;
    engine.rootContext()->setContextProperty("testRegistry", &registry);
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import zinc\n"
        "Window {\n"
        "  width: 700; height: 700; visible: true\n"
        "  ExtensionsSettingsPage { anchors.fill: parent; registry: testRegistry }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ExtensionsSettingsEmptyHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> rootObject(component.create());
    auto* window = qobject_cast<QQuickWindow*>(rootObject.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    CHECK(findItems(window->contentItem(), "extensionsEmptyState").front()->isVisible());
    CHECK(findItems(window->contentItem(), "extensionsFolderPath").front()->property("text")
          == root.path());

    REQUIRE(QDir(root.path()).mkpath("broken"));
    registry.reload();
    QCoreApplication::processEvents();
    const auto issues = findItems(window->contentItem(), "extensionIssue");
    REQUIRE(issues.size() == 1);
    CHECK(issues[0]->property("text").toString().startsWith("manifest.json: "));
    const auto switches = findItems(window->contentItem(), "extensionEnabledSwitch");
    REQUIRE(switches.size() == 1);
    CHECK_FALSE(switches[0]->isEnabled());
}

TEST_CASE("QML: Settings lists the Extensions tab last on desktop", "[qml][extensions-settings]") {
    zinc::ui::registerQmlTypes();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "  width: 1000; height: 800; visible: true\n"
        "  SettingsDialog { objectName: \"settingsDialog\"; parent: Overlay.overlay }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ExtensionsTabHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    std::unique_ptr<QObject> rootObject(component.create());
    auto* dialog = rootObject->findChild<QObject*>("settingsDialog");
    REQUIRE(dialog);
    const QVariantList tabs = dialog->property("tabModel").toList();
    REQUIRE_FALSE(tabs.isEmpty());
    if (!ExtensionRegistry(QString()).available()) {
        CHECK(tabs.last().toMap().value("key") != "extensions");
        return;
    }
    CHECK(tabs.last().toMap().value("key") == "extensions");
    CHECK(tabs.last().toMap().value("icon") == QStringLiteral("🧩"));
    auto* stack = rootObject->findChild<QQuickItem*>("settingsPageStack");
    REQUIRE(stack);
    CHECK(stack->childItems().size() == tabs.size());
}

namespace {

std::unique_ptr<QObject> makeSettingsHost(QQmlEngine& engine, ExtensionRegistry& registry,
                                          const char* name) {
    engine.rootContext()->setContextProperty("testRegistry", &registry);
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\nimport zinc\n"
        "Window { width: 700; height: 1200; visible: true\n"
        "  ExtensionsSettingsPage { anchors.fill: parent; registry: testRegistry } }\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/") + name));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    return std::unique_ptr<QObject>(component.create());
}

}  // namespace

TEST_CASE("QML: Gambit section is hidden without the helper and shown with it",
          "[qml][extensions-settings][gambit-settings]") {
    zinc::ui::registerQmlTypes();
    QTemporaryDir root;
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    registry.setGambitHelperProgram(root.filePath("missing-helper"));
    QQmlEngine engine;
    auto rootObject = makeSettingsHost(engine, registry, "GambitSectionHost.qml");
    auto* window = qobject_cast<QQuickWindow*>(rootObject.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    auto* section = findItems(window->contentItem(), "gambitSection").front();
    CHECK_FALSE(section->isVisible());

    const QString helper = root.filePath("fake-helper");
    QFile f(helper);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("#!/bin/sh\n");
    f.close();
    f.setPermissions(f.permissions() | QFileDevice::ExeOwner);
    registry.setGambitHelperProgram(helper);
    CHECK(section->isVisible());
    CHECK(findItems(window->contentItem(), "gambitFullAccessNote").front()->isVisible());
}

TEST_CASE("ExtensionRegistry opens the Gambit init file, creating the template once",
          "[extensions-settings][gambit-settings]") {
    QTemporaryDir root;
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    const QString init = root.filePath("cfg/sub/init.scm");
    qputenv("ZINC_GAMBIT_INIT", init.toUtf8());
    qunsetenv("ZINC_GAMBIT_NO_INIT");
    QList<QUrl> opened;
    registry.setUrlOpener([&](const QUrl& url) { opened.append(url); return true; });

    CHECK(registry.gambitInitPath() == init);
    CHECK_FALSE(registry.gambitInitExists());
    REQUIRE(registry.openGambitInit());
    CHECK(registry.gambitInitExists());
    REQUIRE(opened.size() == 1);
    CHECK(opened.front() == QUrl::fromLocalFile(init));
    QFile file(init);
    REQUIRE(file.open(QIODevice::ReadOnly));
    const QString text = QString::fromUtf8(file.readAll());
    file.close();
    CHECK(text.startsWith(";;"));
    CHECK(text.contains("never synced"));
    CHECK(text.contains(";; (import (github.com/user/lib))"));

    // An existing file is left alone.
    REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write("(display 1)\n");
    file.close();
    REQUIRE(registry.openGambitInit());
    REQUIRE(file.open(QIODevice::ReadOnly));
    CHECK(file.readAll() == "(display 1)\n");
    file.close();

    qputenv("ZINC_GAMBIT_NO_INIT", "1");
    CHECK(registry.gambitInitPath().isEmpty());
    CHECK_FALSE(registry.openGambitInit());
    qunsetenv("ZINC_GAMBIT_NO_INIT");
    qunsetenv("ZINC_GAMBIT_INIT");
}

TEST_CASE("ExtensionRegistry reports whether Git is on PATH", "[extensions-settings][gambit-settings]") {
    QTemporaryDir root;
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    const QByteArray oldPath = qgetenv("PATH");
    qputenv("PATH", root.filePath("empty").toUtf8());
    registry.refreshGambitStatus();
    CHECK_FALSE(registry.gitFound());

    REQUIRE(QDir(root.path()).mkpath("bin"));
    QFile git(root.filePath("bin/git"));
    REQUIRE(git.open(QIODevice::WriteOnly));
    git.write("#!/bin/sh\n");
    git.close();
    git.setPermissions(git.permissions() | QFileDevice::ExeOwner);
    qputenv("PATH", root.filePath("bin").toUtf8());
    registry.refreshGambitStatus();
    CHECK(registry.gitFound());
    qputenv("PATH", oldPath);
}

TEST_CASE("QML: Gambit timeout control writes the setting and live controllers follow",
          "[qml][extensions-settings][gambit-settings]") {
    zinc::ui::registerQmlTypes();
    QTemporaryDir root;
    QSettings().remove(zinc::ui::SchemeReplController::kGambitTimeoutSettingsKey);
    ExtensionRegistry registry(root.path());
    if (!registry.available()) SKIP("built without ZINC_EXTENSIONS");
    const QString helper = root.filePath("fake-helper");
    QFile f(helper);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("#!/bin/sh\n");
    f.close();
    f.setPermissions(f.permissions() | QFileDevice::ExeOwner);
    registry.setGambitHelperProgram(helper);

    zinc::ui::SchemeReplController controller;
    CHECK(controller.gambitTimeoutMs() == 0);
    QSignalSpy changed(&controller, &zinc::ui::SchemeReplController::gambitTimeoutMsChanged);

    QQmlEngine engine;
    auto rootObject = makeSettingsHost(engine, registry, "GambitTimeoutHost.qml");
    auto* window = qobject_cast<QQuickWindow*>(rootObject.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    auto* limit = findItems(window->contentItem(), "gambitLimitSwitch").front();
    auto* spin = findItems(window->contentItem(), "gambitLimitSpinBox").front();
    CHECK_FALSE(limit->property("checked").toBool());
    CHECK_FALSE(spin->isEnabled());

    QTest::mouseClick(window, Qt::LeftButton, {},
                      limit->mapToScene(QPointF(limit->width() / 2, limit->height() / 2)).toPoint());
    REQUIRE(QTest::qWaitFor([&] { return controller.gambitTimeoutMs() == 10000; }));
    CHECK(QSettings().value(zinc::ui::SchemeReplController::kGambitTimeoutSettingsKey).toInt() == 10000);
    CHECK(changed.size() == 1);
    CHECK(spin->isEnabled());
    CHECK(spin->property("value").toInt() == 10);

    spin->setProperty("value", 5);
    QMetaObject::invokeMethod(spin, "valueModified");
    REQUIRE(QTest::qWaitFor([&] { return controller.gambitTimeoutMs() == 5000; }));

    registry.setGambitTimeoutMs(0);
    CHECK(controller.gambitTimeoutMs() == 0);
    CHECK_FALSE(limit->property("checked").toBool());
    QSettings().remove(zinc::ui::SchemeReplController::kGambitTimeoutSettingsKey);
}
