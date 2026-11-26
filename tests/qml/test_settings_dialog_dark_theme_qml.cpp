#include <catch2/catch_test_macros.hpp>

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSet>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <cmath>
#include <memory>

#include "ui/qml_types.hpp"

// Every piece of text in the settings dialog, its pages, its nested dialogs and
// its combo box popups must stay readable on the dark theme background. Text
// that falls back to the Fusion/Basic default palette is near-black and fails.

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

struct Host {
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QQuickWindow* window = nullptr;
    QObject* dialog = nullptr;
};

QVariant evaluate(Host& host, const QString& expression) {
    QQmlExpression expr(qmlContext(host.root.get()), host.root.get(), expression);
    const auto value = expr.evaluate();
    REQUIRE_FALSE(expr.hasError());
    return value;
}

std::unique_ptr<Host> openDarkHost() {
    static bool registered = false;
    if (!registered) {
        zinc::ui::registerQmlTypes();
        registered = true;
    }
    auto host = std::make_unique<Host>();
    QQmlComponent component(&host->engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "  width: 1100\n"
        "  height: 850\n"
        "  visible: true\n"
        "  color: ThemeManager.background\n"
        "  SettingsDialog {\n"
        "    id: dialog\n"
        "    objectName: \"settingsDialog\"\n"
        "    parent: Overlay.overlay\n"
        "  }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SettingsDialogDarkThemeHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    host->root.reset(component.create());
    REQUIRE(host->root);
    host->window = qobject_cast<QQuickWindow*>(host->root.get());
    REQUIRE(host->window);
    evaluate(*host, QStringLiteral("ThemeManager.setMode(ThemeManager.Mode.Dark)"));
    host->window->show();
    REQUIRE(QTest::qWaitForWindowExposed(host->window));
    host->dialog = host->root->findChild<QObject*>(QStringLiteral("settingsDialog"));
    REQUIRE(host->dialog);
    QMetaObject::invokeMethod(host->dialog, "open");
    REQUIRE(QTest::qWaitFor([&] { return host->dialog->property("opened").toBool(); }));
    return host;
}

void settle() {
    for (int i = 0; i < 5; ++i) {
        QCoreApplication::processEvents();
        QTest::qWait(20);
    }
}

void maybeSave(QQuickWindow* window, const QString& name) {
    const QString dir = qEnvironmentVariable("ZINC_THEME_SCREENSHOT_DIR");
    if (dir.isEmpty()) return;
    QDir().mkpath(dir);
    window->grabWindow().save(dir + QLatin1Char('/') + name + QStringLiteral(".png"));
}

QStringList sorted(const QSet<QString>& set) {
    QStringList list(set.begin(), set.end());
    list.sort();
    return list;
}

} // namespace

TEST_CASE("QML: SettingsDialog text is readable in dark mode on every page", "[qml][settings][theme]") {
    auto host = openDarkHost();
    const auto background = evaluate(*host, QStringLiteral("ThemeManager.background")).value<QColor>();
    REQUIRE(luminance(background) < 0.05);

    auto* stack = host->root->findChild<QQuickItem*>(QStringLiteral("settingsPageStack"));
    REQUIRE(stack);
    const int pageCount = stack->property("count").toInt();
    REQUIRE(pageCount == host->dialog->property("tabModel").toList().size());

    QSet<QString> unreadable;
    for (int page = 0; page < pageCount; ++page) {
        stack->setProperty("currentIndex", page);
        settle();
        maybeSave(host->window, QStringLiteral("page-%1").arg(page));
        collectUnreadable(sceneRoot(host->window), background, unreadable);
    }
    INFO(sorted(unreadable).join(QLatin1Char('\n')).toStdString());
    CHECK(unreadable.isEmpty());
}

TEST_CASE("QML: SettingsDialog popups and nested dialogs are readable in dark mode", "[qml][settings][theme]") {
    auto host = openDarkHost();
    const auto background = evaluate(*host, QStringLiteral("ThemeManager.background")).value<QColor>();
    auto* stack = host->root->findChild<QQuickItem*>(QStringLiteral("settingsPageStack"));
    REQUIRE(stack);

    // Skip native platform dialogs (FileDialog/FolderDialog); they are not Quick popups.
    const auto popups = host->dialog->findChildren<QObject*>();
    QSet<QString> unreadable;
    int opened = 0;
    for (auto* popup : popups) {
        if (!popup->inherits("QQuickPopup") || popup->inherits("QQuickToolTip")) continue;
        if (popup->inherits("QQuickMenu")) continue;
        // Bring the page that owns this popup to the front so combo boxes are visible.
        for (QObject* p = popup->parent(); p; p = p->parent()) {
            auto* item = qobject_cast<QQuickItem*>(p);
            if (item && item->parentItem() == stack) {
                const int index = stack->childItems().indexOf(item);
                if (index >= 0) stack->setProperty("currentIndex", index);
                break;
            }
        }
        settle();
        QMetaObject::invokeMethod(popup, "open");
        settle();
        if (!popup->property("visible").toBool()) continue;
        ++opened;
        maybeSave(host->window, QStringLiteral("popup-%1").arg(opened));
        collectUnreadable(sceneRoot(host->window), background, unreadable);
        QMetaObject::invokeMethod(popup, "close");
        settle();
    }
    CHECK(opened > 5);
    INFO(sorted(unreadable).join(QLatin1Char('\n')).toStdString());
    CHECK(unreadable.isEmpty());
}
