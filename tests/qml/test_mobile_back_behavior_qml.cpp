#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QSignalSpy>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

void registerTypesOnce() {
    static bool registered = false;
    if (registered) return;
    zinc::ui::registerQmlTypes();
    registered = true;
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    for (const auto& error : errors) lines.append(error.toString());
    return lines.join('\n');
}

std::unique_ptr<QObject> create(QQmlEngine& engine, const QByteArray& qml, const char* name) {
    QQmlComponent component(&engine);
    component.setData(qml, QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/%1.qml").arg(QLatin1String(name))));
    if (component.status() == QQmlComponent::Error) FAIL(formatErrors(component.errors()).toStdString());
    REQUIRE(component.status() == QQmlComponent::Ready);
    return std::unique_ptr<QObject>(component.create());
}

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    return QString::fromUtf8(file.readAll());
}

// The text from `startMarker` up to the next `endMarker`, or empty when either is missing.
QString section(const QString& text, const QString& startMarker, const QString& endMarker) {
    const auto start = text.indexOf(startMarker);
    if (start < 0) return {};
    const auto end = text.indexOf(endMarker, start + startMarker.size());
    return end < 0 ? QString() : text.mid(start, end - start);
}

std::unique_ptr<QObject> createDialogHost(QQmlEngine& engine) {
    return create(engine,
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 400\n"
        "    height: 600\n"
        "    visible: true\n"
        "    property alias dialog: closeDialog\n"
        "    CloseAppConfirmDialog { id: closeDialog; objectName: \"closeAppConfirmDialog\" }\n"
        "}\n",
        "CloseAppConfirmDialogHost");
}

} // namespace

TEST_CASE("QML: MobileBack decides what back does at the page tree", "[qml][mobile][back]") {
    QQmlEngine engine;
    auto root = create(engine,
        "import QtQml\n"
        "import \"qrc:/qt/qml/zinc/qml/components/MobileBack.js\" as MobileBack\n"
        "QtObject {\n"
        "    property var modes: MobileBack.modes\n"
        "    property string normAsk: MobileBack.normalizeMode(\"ask\")\n"
        "    property string normClose: MobileBack.normalizeMode(\"close\")\n"
        "    property string normIgnore: MobileBack.normalizeMode(\"ignore\")\n"
        "    property string normBad: MobileBack.normalizeMode(\"bogus\")\n"
        "    property string normEmpty: MobileBack.normalizeMode(undefined)\n"
        "    property string actAsk: MobileBack.rootBackAction(\"ask\", false)\n"
        "    property string actClose: MobileBack.rootBackAction(\"close\", false)\n"
        "    property string actIgnore: MobileBack.rootBackAction(\"ignore\", false)\n"
        "    property string actBad: MobileBack.rootBackAction(\"bogus\", false)\n"
        "    property string actConfirmedAsk: MobileBack.rootBackAction(\"ask\", true)\n"
        "    property string actConfirmedIgnore: MobileBack.rootBackAction(\"ignore\", true)\n"
        "    property string keepAskOnClose: MobileBack.modeAfterAnswer(\"ask\", true, false)\n"
        "    property string keepAskOnStay: MobileBack.modeAfterAnswer(\"ask\", false, false)\n"
        "    property string rememberClose: MobileBack.modeAfterAnswer(\"ask\", true, true)\n"
        "    property string rememberStay: MobileBack.modeAfterAnswer(\"ask\", false, true)\n"
        "}\n",
        "MobileBackHost");
    REQUIRE(root);
    CHECK(root->property("modes").toStringList() == QStringList({"ask", "close", "ignore"}));
    CHECK(root->property("normAsk").toString() == QStringLiteral("ask"));
    CHECK(root->property("normClose").toString() == QStringLiteral("close"));
    CHECK(root->property("normIgnore").toString() == QStringLiteral("ignore"));
    CHECK(root->property("normBad").toString() == QStringLiteral("ask"));
    CHECK(root->property("normEmpty").toString() == QStringLiteral("ask"));
    CHECK(root->property("actAsk").toString() == QStringLiteral("ask"));
    CHECK(root->property("actClose").toString() == QStringLiteral("close"));
    CHECK(root->property("actIgnore").toString() == QStringLiteral("ignore"));
    CHECK(root->property("actBad").toString() == QStringLiteral("ask"));
    CHECK(root->property("actConfirmedAsk").toString() == QStringLiteral("close"));
    CHECK(root->property("actConfirmedIgnore").toString() == QStringLiteral("close"));
    CHECK(root->property("keepAskOnClose").toString() == QStringLiteral("ask"));
    CHECK(root->property("keepAskOnStay").toString() == QStringLiteral("ask"));
    CHECK(root->property("rememberClose").toString() == QStringLiteral("close"));
    CHECK(root->property("rememberStay").toString() == QStringLiteral("ignore"));
}

TEST_CASE("QML: Close app dialog reports the answer and the don't-ask-again choice", "[qml][mobile][back]") {
    registerTypesOnce();
    QQmlEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/qt/qml"));

    SECTION("Close with don't ask again") {
        auto host = createDialogHost(engine);
        REQUIRE(host);
        auto* dialog = qvariant_cast<QObject*>(host->property("dialog"));
        REQUIRE(dialog);
        QSignalSpy spy(dialog, SIGNAL(answered(bool,bool)));
        QMetaObject::invokeMethod(dialog, "open");
        QTRY_VERIFY(dialog->property("opened").toBool());

        auto* checkBox = dialog->findChild<QObject*>(QStringLiteral("closeAppDontAskAgain"));
        REQUIRE(checkBox);
        CHECK_FALSE(checkBox->property("checked").toBool());
        checkBox->setProperty("checked", true);

        auto* closeButton = dialog->findChild<QObject*>(QStringLiteral("closeAppConfirmButton"));
        REQUIRE(closeButton);
        QMetaObject::invokeMethod(closeButton, "clicked");

        REQUIRE(spy.count() == 1);
        CHECK(spy.at(0).at(0).toBool());
        CHECK(spy.at(0).at(1).toBool());
        QTRY_VERIFY(!dialog->property("visible").toBool());
    }

    SECTION("Stay, asking again next time; the checkbox resets on reopen") {
        auto host = createDialogHost(engine);
        REQUIRE(host);
        auto* dialog = qvariant_cast<QObject*>(host->property("dialog"));
        REQUIRE(dialog);
        QSignalSpy spy(dialog, SIGNAL(answered(bool,bool)));
        QMetaObject::invokeMethod(dialog, "open");
        QTRY_VERIFY(dialog->property("opened").toBool());

        auto* stayButton = dialog->findChild<QObject*>(QStringLiteral("closeAppStayButton"));
        REQUIRE(stayButton);
        QMetaObject::invokeMethod(stayButton, "clicked");
        REQUIRE(spy.count() == 1);
        CHECK_FALSE(spy.at(0).at(0).toBool());
        CHECK_FALSE(spy.at(0).at(1).toBool());
        QTRY_VERIFY(!dialog->property("visible").toBool());

        auto* checkBox = dialog->findChild<QObject*>(QStringLiteral("closeAppDontAskAgain"));
        REQUIRE(checkBox);
        checkBox->setProperty("checked", true);
        QMetaObject::invokeMethod(dialog, "open");
        QTRY_VERIFY(dialog->property("opened").toBool());
        CHECK_FALSE(checkBox->property("checked").toBool());
    }

    SECTION("Dismissing the dialog (back again, tap outside) counts as stay without remembering") {
        auto host = createDialogHost(engine);
        REQUIRE(host);
        auto* dialog = qvariant_cast<QObject*>(host->property("dialog"));
        REQUIRE(dialog);
        QSignalSpy spy(dialog, SIGNAL(answered(bool,bool)));
        QMetaObject::invokeMethod(dialog, "open");
        QTRY_VERIFY(dialog->property("opened").toBool());
        auto* checkBox = dialog->findChild<QObject*>(QStringLiteral("closeAppDontAskAgain"));
        REQUIRE(checkBox);
        checkBox->setProperty("checked", true);
        QMetaObject::invokeMethod(dialog, "close");
        QTRY_VERIFY(!dialog->property("visible").toBool());
        CHECK(spy.count() == 0);
    }
}

TEST_CASE("QML: General preferences store the page tree back button behavior", "[qml][mobile][back][settings]") {
    const auto prefs = readAllText(QStringLiteral(":/qt/qml/zinc/qml/preferences/GeneralPreferences.qml"));
    REQUIRE(!prefs.isEmpty());
    CHECK(prefs.count(QStringLiteral("property string mobileBackAtPageTree: \"ask\"")) == 2);
    CHECK(prefs.count(QStringLiteral("function onMobileBackAtPageTreeChanged()")) == 2);
    CHECK(prefs.contains(QStringLiteral("MobileBack.normalizeMode(item.mobileBackAtPageTree)")));
}

TEST_CASE("QML: General settings offers the back button behavior on Android", "[qml][mobile][back][settings]") {
    const auto page = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/GeneralSettingsPage.qml"));
    REQUIRE(!page.isEmpty());
    const auto row = section(page, QStringLiteral("label: qsTr(\"Back button on page tree\")"),
                             QStringLiteral("SettingsRow {"));
    REQUIRE(!row.isEmpty());
    CHECK(page.contains(QStringLiteral("available: PlatformInfo.os === \"android\"")));
    CHECK(row.contains(QStringLiteral("objectName: \"mobileBackAtPageTreeCombo\"")));
    CHECK(row.contains(QStringLiteral("qsTr(\"Ask before closing\")")));
    CHECK(row.contains(QStringLiteral("qsTr(\"Close the app\")")));
    CHECK(row.contains(QStringLiteral("qsTr(\"Do nothing\")")));
    CHECK(row.contains(QStringLiteral("MobileBack.modes.indexOf(GeneralPreferences.mobileBackAtPageTree)")));
    CHECK(row.contains(QStringLiteral("GeneralPreferences.mobileBackAtPageTree = MobileBack.modes[currentIndex]")));
}

TEST_CASE("QML: Main routes Android back at the page tree through the back button setting", "[qml][mobile][back]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    const auto closing = section(main, QStringLiteral("    onClosing: function(close) {\n        if (root.workspaceChanging"),
                                 QStringLiteral("\n    }\n"));
    REQUIRE(!closing.isEmpty());
    const auto popPos = closing.indexOf(QStringLiteral("mobileStack.pop()"));
    const auto actionPos = closing.indexOf(QStringLiteral(
        "MobileBack.rootBackAction(GeneralPreferences.mobileBackAtPageTree, root.mobileCloseConfirmed)"));
    const auto persistPos = closing.indexOf(QStringLiteral("root.persistShutdownUiState(\"closing\")"));
    REQUIRE(popPos >= 0);
    REQUIRE(actionPos > popPos);
    REQUIRE(persistPos > actionPos);
    CHECK(closing.contains(QStringLiteral("root.hardwareBackClosesApp")));
    CHECK(closing.contains(QStringLiteral("closeAppConfirmDialog.open()")));

    CHECK(main.contains(QStringLiteral("readonly property bool hardwareBackClosesApp: PlatformInfo.os === \"android\"")));
    CHECK(main.contains(QStringLiteral("property bool mobileCloseConfirmed: false")));

    const auto dialog = section(main, QStringLiteral("CloseAppConfirmDialog {"), QStringLiteral("\n    }\n"));
    REQUIRE(!dialog.isEmpty());
    CHECK(dialog.contains(QStringLiteral("id: closeAppConfirmDialog")));
    CHECK(dialog.contains(QStringLiteral(
        "GeneralPreferences.mobileBackAtPageTree = MobileBack.modeAfterAnswer(GeneralPreferences.mobileBackAtPageTree, closeApp, remember)")));
    CHECK(dialog.contains(QStringLiteral("root.mobileCloseConfirmed = true")));
    CHECK(dialog.contains(QStringLiteral("root.close()")));
}
