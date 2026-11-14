#include <catch2/catch_test_macros.hpp>

#include <QColor>
#include <QCoreApplication>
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
#include <QString>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <memory>

#include "ui/qml_types.hpp"

// The "Don't ask again" check boxes in the update and close-app prompts draw their
// label and box from ThemeManager. A style that ignores the dialog palette (a platform
// style on Linux, Material on Android) otherwise shows its own text color and size.

namespace {

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

struct Host {
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QQuickWindow* window = nullptr;
};

QVariant evaluate(Host& host, QObject* scope, const QString& expression) {
    QQmlExpression expr(qmlContext(host.root.get()), scope, expression);
    const auto value = expr.evaluate();
    INFO(expr.error().toString().toStdString());
    REQUIRE_FALSE(expr.hasError());
    return value;
}

void settle() {
    for (int i = 0; i < 5; ++i) {
        QCoreApplication::processEvents();
        QTest::qWait(20);
    }
}

// Opens `dialogQml` in `mode` with a window palette that contradicts the theme
// (as a system in the opposite appearance would), and returns the opened dialog.
std::unique_ptr<Host> openDialog(const char* mode, const QString& dialogQml) {
    static bool registered = false;
    if (!registered) {
        zinc::ui::registerQmlTypes();
        registered = true;
    }
    auto host = std::make_unique<Host>();
    QQmlComponent component(&host->engine);
    component.setData(
        QStringLiteral("import QtQuick\n"
                       "import QtQuick.Controls\n"
                       "import zinc\n"
                       "ApplicationWindow {\n"
                       "  width: 800\n"
                       "  height: 600\n"
                       "  visible: true\n"
                       "  color: ThemeManager.background\n"
                       "  property alias dialog: loader.item\n"
                       "  Loader { id: loader; sourceComponent: Component { %1 } }\n"
                       "}\n")
            .arg(dialogQml)
            .toUtf8(),
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SettingsCheckBoxThemeHost.qml")));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    host->root.reset(component.create());
    REQUIRE(host->root);
    host->window = qobject_cast<QQuickWindow*>(host->root.get());
    REQUIRE(host->window);
    evaluate(*host, host->root.get(), QStringLiteral("ThemeManager.setMode(ThemeManager.Mode.%1)").arg(mode));
    REQUIRE(QTest::qWaitForWindowExposed(host->window));
    auto* dialog = host->root->property("dialog").value<QObject*>();
    REQUIRE(dialog);
    QMetaObject::invokeMethod(dialog, "open");
    REQUIRE(QTest::qWaitFor([&] { return dialog->property("opened").toBool(); }));
    settle();
    return host;
}

void checkCheckBoxFollowsTheme(const char* mode, const QString& dialogQml, const QString& checkBoxName) {
    auto host = openDialog(mode, dialogQml);
    auto* dialog = host->root->property("dialog").value<QObject*>();
    auto* box = dialog->findChild<QQuickItem*>(checkBoxName);
    REQUIRE(box);

    const auto text = evaluate(*host, box, QStringLiteral("ThemeManager.text")).value<QColor>();
    const auto labelColor = evaluate(*host, box, QStringLiteral("contentItem.color")).value<QColor>();
    INFO(mode << " label " << labelColor.name().toStdString() << " theme text " << text.name().toStdString());
    CHECK(labelColor == text);
    CHECK(evaluate(*host, box, QStringLiteral("contentItem.font.pixelSize === ThemeManager.fontSizeNormal")).toBool());

    // The box is drawn from the theme: surface when unchecked, accent when checked.
    CHECK(evaluate(*host, box, QStringLiteral("indicator.color.toString() === ThemeManager.surfaceHover.toString()"))
              .toBool());
    box->setProperty("checked", true);
    settle();
    CHECK(evaluate(*host, box, QStringLiteral("indicator.color.toString() === ThemeManager.accent.toString()"))
              .toBool());
}

const QString kUpdatePrompt =
    QStringLiteral("AutoUpdatePromptDialog { currentVersion: \"2.3.0\"; latestVersion: \"2.3.1\" }");
const QString kClosePrompt = QStringLiteral("CloseAppConfirmDialog { }");

} // namespace

TEST_CASE("QML: update prompt's Don't ask again check box follows the theme", "[qml][theme][dialogs][updates]") {
    checkCheckBoxFollowsTheme("Dark", kUpdatePrompt, QStringLiteral("autoUpdateDontAskAgain"));
    checkCheckBoxFollowsTheme("Light", kUpdatePrompt, QStringLiteral("autoUpdateDontAskAgain"));
}

TEST_CASE("QML: close-app prompt's Don't ask again check box follows the theme", "[qml][theme][dialogs]") {
    checkCheckBoxFollowsTheme("Dark", kClosePrompt, QStringLiteral("closeAppDontAskAgain"));
    checkCheckBoxFollowsTheme("Light", kClosePrompt, QStringLiteral("closeAppDontAskAgain"));
}

TEST_CASE("QML: every check box uses the themed SettingsCheckBox", "[qml][theme][dialogs]") {
    // A plain CheckBox takes its label and box from the style, which in a platform
    // style or Material ignores the dialog palette and the app theme.
    const QRegularExpression plainCheckBox(QStringLiteral(R"((^|:)\s*(\w+\.)?CheckBox\s*\{)"),
                                           QRegularExpression::MultilineOption);
    QStringList offenders;
    int scanned = 0;
    QDirIterator it(QStringLiteral(":/qt/qml/zinc/qml"), {QStringLiteral("*.qml")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (path.endsWith(QLatin1String("/SettingsCheckBox.qml"))) continue;
        QFile file(path);
        REQUIRE(file.open(QIODevice::ReadOnly | QIODevice::Text));
        ++scanned;
        auto matches = plainCheckBox.globalMatch(QString::fromUtf8(file.readAll()));
        while (matches.hasNext()) offenders.append(path + QLatin1String(": ") + matches.next().captured(0).trimmed());
    }
    CHECK(scanned > 50);
    INFO(offenders.join(QLatin1Char('\n')).toStdString());
    CHECK(offenders.isEmpty());
}
