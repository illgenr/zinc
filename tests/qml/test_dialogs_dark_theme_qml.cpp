#include <catch2/catch_test_macros.hpp>

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QRegularExpression>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <QVariant>
#include <cmath>
#include <memory>

#include "ui/qml_types.hpp"

// Every standalone dialog (update prompts, pairing, peer requests, conflicts,
// pickers, about, shortcuts, close confirmation) must keep its text readable on
// the dark theme. Text that falls back to the Fusion/Basic default palette (the
// title header, check boxes, standard buttons) is near-black and fails.

namespace {

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

double channel(double c) {
    return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double luminance(const QColor& color) {
    return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF())
           + 0.0722 * channel(color.blueF());
}

double contrast(const QColor& a, const QColor& b) {
    const double la = luminance(a);
    const double lb = luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

bool hasReadableGlyphs(const QString& text) {
    for (const QChar ch : text) {
        if (ch.isLetterOrNumber()) return true;
    }
    return false;
}

bool isTextItem(const QQuickItem* item) {
    return item->inherits("QQuickText") || item->inherits("QQuickTextInput")
           || item->inherits("QQuickTextEdit");
}

QString describe(const QQuickItem* item) {
    QStringList chain;
    for (auto* it = item; it; it = it->parentItem()) {
        QString name = QString::fromLatin1(it->metaObject()->className());
        name = name.section(QLatin1String("_QML"), 0, 0);
        if (!it->objectName().isEmpty()) name += QLatin1Char('#') + it->objectName();
        chain.prepend(name);
        if (chain.size() >= 5) break;
    }
    return chain.join(QLatin1String(" > "));
}

void collectUnreadable(QQuickItem* item, const QColor& background, QSet<QString>& out) {
    if (!item->isVisible() || item->opacity() <= 0.0) return;
    if (isTextItem(item)) {
        const QString text = item->property("text").toString();
        if (hasReadableGlyphs(text)) {
            const auto color = item->property("color").value<QColor>();
            if (contrast(color, background) < 3.0) {
                out.insert(QStringLiteral("\"%1\" color %2 at %3")
                               .arg(text.left(40), color.name(), describe(item)));
            }
        }
    }
    for (auto* child : item->childItems()) collectUnreadable(child, background, out);
}

QQuickItem* sceneRoot(QQuickWindow* window) {
    auto* scene = window->contentItem();
    while (scene->parentItem()) scene = scene->parentItem();
    return scene;
}


QStringList sorted(const QSet<QString>& set) {
    QStringList list(set.begin(), set.end());
    list.sort();
    return list;
}

void ensureQmlTypesRegistered() {
    static bool registered = false;
    if (!registered) {
        zinc::ui::registerQmlTypes();
        registered = true;
    }
}

// Opens `dialogQml` (a dialog type with its properties) in a dark window and
// returns the text items whose contrast against the dark background is too low.
QStringList unreadableTextIn(const QString& dialogQml) {
    ensureQmlTypesRegistered();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        QStringLiteral("import QtQuick\n"
                       "import QtQuick.Controls\n"
                       "import zinc\n"
                       "ApplicationWindow {\n"
                       "  width: 1000\n"
                       "  height: 800\n"
                       "  visible: true\n"
                       "  color: ThemeManager.background\n"
                       "  property alias dialog: loader.item\n"
                       "  Component.onCompleted: ThemeManager.setMode(ThemeManager.Mode.Dark)\n"
                       "  Loader { id: loader; sourceComponent: Component { %1 } }\n"
                       "}\n")
            .arg(dialogQml)
            .toUtf8(),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/DialogsDarkThemeHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    auto* dialog = root->property("dialog").value<QObject*>();
    REQUIRE(dialog);
    QMetaObject::invokeMethod(dialog, "open");
    REQUIRE(QTest::qWaitFor([&] { return dialog->property("opened").toBool(); }));
    for (int i = 0; i < 5; ++i) {
        QCoreApplication::processEvents();
        QTest::qWait(20);
    }
    QQmlExpression expr(qmlContext(root.get()), root.get(), QStringLiteral("ThemeManager.background"));
    const auto background = expr.evaluate().value<QColor>();
    REQUIRE(luminance(background) < 0.05);

    auto* scene = window->contentItem();
    while (scene->parentItem()) scene = scene->parentItem();
    QSet<QString> unreadable;
    collectUnreadable(scene, background, unreadable);
    const QString dir = qEnvironmentVariable("ZINC_THEME_SCREENSHOT_DIR");
    if (!dir.isEmpty()) {
        QDir().mkpath(dir);
        window->grabWindow().save(dir + QLatin1Char('/') + dialogQml.section(QLatin1Char(' '), 0, 0)
                                  + QStringLiteral(".png"));
    }
    QMetaObject::invokeMethod(dialog, "close");
    return sorted(unreadable);
}

} // namespace

TEST_CASE("QML: standalone dialogs are readable in dark mode", "[qml][theme][dialogs]") {
    const QStringList dialogs = {
        QStringLiteral("AutoUpdatePromptDialog { currentVersion: \"2.3.0\"; latestVersion: \"2.3.1\" }"),
        QStringLiteral("UpdateRestartDialog { latestVersion: \"2.3.1\" }"),
        QStringLiteral("CloseAppConfirmDialog { }"),
        QStringLiteral("PeerRequestDialog { }"),
        QStringLiteral("PairingDialog { parent: Overlay.overlay }"),
        QStringLiteral("SharedUserPairingDialog { parent: Overlay.overlay }"),
        QStringLiteral("SyncConflictDialog { parent: Overlay.overlay }"),
        QStringLiteral("PagePickerDialog { parent: Overlay.overlay }"),
        QStringLiteral("ShortcutsDialog { parent: Overlay.overlay }"),
        QStringLiteral("AboutDialog { parent: Overlay.overlay }"),
    };
    for (const auto& qml : dialogs) {
        DYNAMIC_SECTION(qml.toStdString()) {
            const auto unreadable = unreadableTextIn(qml);
            INFO(unreadable.join(QLatin1Char('\n')).toStdString());
            CHECK(unreadable.isEmpty());
        }
    }
}

TEST_CASE("QML: every dialog uses ThemedDialog", "[qml][theme][dialogs]") {
    // A plain Dialog falls back to the default light palette for its title,
    // standard buttons and check boxes, which are unreadable on the dark theme.
    const QRegularExpression plainDialog(QStringLiteral("^\\s*Dialog\\s*\\{"),
                                         QRegularExpression::MultilineOption);
    QStringList offenders;
    int scanned = 0;
    QDirIterator it(QStringLiteral(":/qt/qml/zinc"), {QStringLiteral("*.qml")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (path.endsWith(QLatin1String("/ThemedDialog.qml"))) continue;
        QFile file(path);
        REQUIRE(file.open(QIODevice::ReadOnly));
        ++scanned;
        if (plainDialog.match(QString::fromUtf8(file.readAll())).hasMatch()) offenders.append(path);
    }
    CHECK(scanned > 50);
    INFO(offenders.join(QLatin1Char('\n')).toStdString());
    CHECK(offenders.isEmpty());
}

TEST_CASE("QML: ThemedDialog syncs Material properties only under Material style", "[qml][theme][dialogs]") {
    ensureQmlTypesRegistered();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        QStringLiteral("import QtQuick\n"
                       "import QtQuick.Controls\n"
                       "import zinc\n"
                       "ApplicationWindow {\n"
                       "  width: 600\n"
                       "  height: 400\n"
                       "  visible: true\n"
                       "  property alias dialog: dlg\n"
                       "  readonly property bool usesMaterial: PlatformInfo.usesMaterialStyle\n"
                       "  Component.onCompleted: ThemeManager.setMode(ThemeManager.Mode.Dark)\n"
                       "  ThemedDialog { id: dlg; title: \"Check\" }\n"
                       "}\n")
            .toUtf8(),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/ThemedDialogMaterialSyncHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* dialog = root->property("dialog").value<QObject*>();
    REQUIRE(dialog);
    auto* sync = dialog->property("_materialThemeSync").value<QObject*>();
    REQUIRE(sync);
    auto* bridge = sync->property("_bridge").value<QObject*>();
    const bool usesMaterial = root->property("usesMaterial").toBool();

    if (!usesMaterial) {
        CHECK(bridge == nullptr);
        return;
    }

    REQUIRE(bridge != nullptr);
    QQmlComponent probeComponent(&engine);
    probeComponent.setData(
        QStringLiteral("import QtQuick\n"
                       "import QtQuick.Controls.Material\n"
                       "import zinc\n"
                       "QtObject {\n"
                       "  property var targetDialog\n"
                       "  function isDarkTheme() { return targetDialog.Material.theme === Material.Dark }\n"
                       "  function isLightTheme() { return targetDialog.Material.theme === Material.Light }\n"
                       "  function foregroundMatches() { return Qt.colorEqual(targetDialog.Material.foreground, ThemeManager.text) }\n"
                       "  function accentMatches() { return Qt.colorEqual(targetDialog.Material.accent, ThemeManager.accent) }\n"
                       "  function setLight() { ThemeManager.setMode(ThemeManager.Mode.Light) }\n"
                       "  function setDark() { ThemeManager.setMode(ThemeManager.Mode.Dark) }\n"
                       "}\n")
            .toUtf8(),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/MaterialProbe.qml")));
    if (probeComponent.status() == QQmlComponent::Error) FAIL(formatErrors(probeComponent.errors()).toStdString());
    std::unique_ptr<QObject> probe(probeComponent.create());
    REQUIRE(probe);
    probe->setProperty("targetDialog", QVariant::fromValue(dialog));

    QVariant result;
    REQUIRE(QMetaObject::invokeMethod(probe.get(), "isDarkTheme", Q_RETURN_ARG(QVariant, result)));
    CHECK(result.toBool());
    REQUIRE(QMetaObject::invokeMethod(probe.get(), "foregroundMatches", Q_RETURN_ARG(QVariant, result)));
    CHECK(result.toBool());
    REQUIRE(QMetaObject::invokeMethod(probe.get(), "accentMatches", Q_RETURN_ARG(QVariant, result)));
    CHECK(result.toBool());

    REQUIRE(QMetaObject::invokeMethod(probe.get(), "setLight"));
    QCoreApplication::processEvents();
    REQUIRE(QMetaObject::invokeMethod(probe.get(), "isLightTheme", Q_RETURN_ARG(QVariant, result)));
    CHECK(result.toBool());
    REQUIRE(QMetaObject::invokeMethod(probe.get(), "foregroundMatches", Q_RETURN_ARG(QVariant, result)));
    CHECK(result.toBool());

    REQUIRE(QMetaObject::invokeMethod(probe.get(), "setDark"));
    QCoreApplication::processEvents();
    REQUIRE(QMetaObject::invokeMethod(probe.get(), "isDarkTheme", Q_RETURN_ARG(QVariant, result)));
    CHECK(result.toBool());
}
