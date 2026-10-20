#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QSignalSpy>
#include <QString>

#include "ui/DataStore.hpp"
#include "ui/controllers/DeveloperConsoleController.hpp"
#include "ui/logging.hpp"

namespace {

class ScopedEnvVar {
public:
    explicit ScopedEnvVar(const char* name)
        : name_(name)
        , had_(qEnvironmentVariableIsSet(name))
        , old_(qEnvironmentVariable(name)) {}

    ~ScopedEnvVar() {
        if (had_) {
            qputenv(name_, old_.toUtf8());
        } else {
            qunsetenv(name_);
        }
    }

private:
    const char* name_;
    bool had_;
    QString old_;
};

} // namespace

TEST_CASE("DeveloperConsoleController runs existing CLI commands", "[qml][developer-console]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    zinc::ui::DeveloperConsoleController controller;
    controller.setDataStore(&store);

    const auto result = controller.runCommand(QStringLiteral("page-create --title ConsolePage"));
    REQUIRE(result == 0);
    REQUIRE(controller.consoleText().contains(QStringLiteral("> page-create --title ConsolePage")));

    const auto listResult = controller.runCommand(QStringLiteral("list"));
    REQUIRE(listResult == 0);
    REQUIRE(controller.consoleText().contains(QStringLiteral("ConsolePage")));
}

TEST_CASE("DeveloperConsoleController reports unsupported CLI commands", "[qml][developer-console]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    zinc::ui::DeveloperConsoleController controller;
    controller.setDataStore(&store);

    const auto result = controller.runCommand(QStringLiteral("missing-command"));
    REQUIRE(result == 1);
    REQUIRE(controller.consoleText().contains(QStringLiteral("Unknown command: missing-command")));
}

TEST_CASE("DeveloperConsoleController exposes CLI help", "[qml][developer-console]") {
    zinc::ui::DataStore store;
    REQUIRE(store.initialize());
    REQUIRE(store.resetDatabase());

    zinc::ui::DeveloperConsoleController controller;
    controller.setDataStore(&store);

    const auto result = controller.runCommand(QStringLiteral("help"));
    REQUIRE(result == 0);
    REQUIRE(controller.consoleText().contains(QStringLiteral("Commands:")));
    REQUIRE(controller.consoleText().contains(QStringLiteral("page-create --title <title>")));
}

TEST_CASE("DeveloperConsoleController can tail log output", "[qml][developer-console]") {
    const auto logPath = zinc::ui::default_log_file_path();
    REQUIRE(!logPath.isEmpty());
    REQUIRE(QDir().mkpath(QFileInfo(logPath).absolutePath()));

    QFile logFile(logPath);
    REQUIRE(logFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    logFile.write("one\n");
    logFile.write("two\n");
    logFile.write("three\n");
    logFile.close();

    zinc::ui::DeveloperConsoleController controller;
    REQUIRE(!controller.readWholeLogFile());

    controller.refreshLog();
    REQUIRE(controller.logText() == QStringLiteral("one\ntwo\nthree\n"));

    controller.setReadWholeLogFile(false);
    controller.setLogTailLineCount(2);
    REQUIRE(controller.logText() == QStringLiteral("two\nthree\n"));

    controller.setLogTailLineCount(1);
    REQUIRE(controller.logText() == QStringLiteral("three\n"));

    controller.setReadWholeLogFile(true);
    REQUIRE(controller.logText() == QStringLiteral("one\ntwo\nthree\n"));
}

TEST_CASE("DeveloperConsoleController toggles debug flags through environment variables", "[qml][developer-console]") {
    ScopedEnvVar attachments("ZINC_DEBUG_ATTACHMENTS");
    ScopedEnvVar sync("ZINC_DEBUG_SYNC");
    qunsetenv("ZINC_DEBUG_ATTACHMENTS");
    qputenv("ZINC_DEBUG_SYNC", "1");

    zinc::ui::DeveloperConsoleController controller;
    REQUIRE_FALSE(controller.debugAttachments());
    REQUIRE(controller.debugSync());
    REQUIRE_FALSE(qEnvironmentVariableIsSet("ZINC_DEBUG_ATTACHMENTS"));

    QSignalSpy attachmentsSpy(&controller, &zinc::ui::DeveloperConsoleController::debugAttachmentsChanged);
    controller.setDebugAttachments(true);
    REQUIRE(controller.debugAttachments());
    REQUIRE(qEnvironmentVariable("ZINC_DEBUG_ATTACHMENTS") == QStringLiteral("1"));
    REQUIRE(attachmentsSpy.count() == 1);

    controller.setDebugAttachments(false);
    REQUIRE_FALSE(controller.debugAttachments());
    REQUIRE_FALSE(qEnvironmentVariableIsSet("ZINC_DEBUG_ATTACHMENTS"));
    REQUIRE(attachmentsSpy.count() == 2);

    QSignalSpy syncSpy(&controller, &zinc::ui::DeveloperConsoleController::debugSyncChanged);
    controller.setDebugSync(false);
    REQUIRE_FALSE(controller.debugSync());
    REQUIRE_FALSE(qEnvironmentVariableIsSet("ZINC_DEBUG_SYNC"));
    REQUIRE(syncSpy.count() == 1);
}

TEST_CASE("DeveloperConsoleController logs debug flag changes", "[qml][developer-console]") {
    ScopedEnvVar sync("ZINC_DEBUG_SYNC");
    qunsetenv("ZINC_DEBUG_SYNC");

    const auto logPath = zinc::ui::default_log_file_path();
    REQUIRE(!logPath.isEmpty());
    QSettings().setValue(QStringLiteral("General/loggingEnabled"), true);
    zinc::ui::install_file_logging();

    zinc::ui::DeveloperConsoleController controller;
    controller.setDebugSync(true);
    REQUIRE(controller.logText().contains(QStringLiteral("Zinc: --debug-sync enabled")));
}

TEST_CASE("DeveloperConsoleController initializes debug flags from CLI arguments", "[qml][developer-console]") {
    ScopedEnvVar search("ZINC_DEBUG_SEARCH_UI");
    qunsetenv("ZINC_DEBUG_SEARCH_UI");

    zinc::ui::DeveloperConsoleController controller;
    REQUIRE_FALSE(controller.debugSearchUi());

    controller.initializeDebugFlagsFromArguments({QStringLiteral("zinc"), QStringLiteral("--debug-search-ui")});
    REQUIRE(controller.debugSearchUi());
    REQUIRE(qEnvironmentVariable("ZINC_DEBUG_SEARCH_UI") == QStringLiteral("1"));
}

TEST_CASE("DeveloperConsoleController filters debug log lines by active flags", "[qml][developer-console]") {
    ScopedEnvVar search("ZINC_DEBUG_SEARCH_UI");
    qunsetenv("ZINC_DEBUG_SEARCH_UI");

    const auto logPath = zinc::ui::default_log_file_path();
    REQUIRE(!logPath.isEmpty());
    REQUIRE(QDir().mkpath(QFileInfo(logPath).absolutePath()));

    QFile logFile(logPath);
    REQUIRE(logFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    logFile.write("normal line\n");
    logFile.write("2026 I default SEARCHUI: hidden search detail\n");
    logFile.close();

    zinc::ui::DeveloperConsoleController controller;
    controller.setReadWholeLogFile(true);
    controller.refreshLog();
    REQUIRE(controller.logText().contains(QStringLiteral("normal line")));
    REQUIRE_FALSE(controller.logText().contains(QStringLiteral("SEARCHUI: hidden search detail")));

    controller.setDebugSearchUi(true);
    REQUIRE(controller.logText().contains(QStringLiteral("SEARCHUI: hidden search detail")));
}

TEST_CASE("DeveloperConsoleController keeps existing log text on transient empty refresh", "[qml][developer-console]") {
    const auto logPath = zinc::ui::default_log_file_path();
    REQUIRE(!logPath.isEmpty());
    REQUIRE(QDir().mkpath(QFileInfo(logPath).absolutePath()));

    QFile logFile(logPath);
    REQUIRE(logFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    logFile.write("stable line\n");
    logFile.close();

    zinc::ui::DeveloperConsoleController controller;
    controller.setReadWholeLogFile(true);
    controller.refreshLog();
    REQUIRE(controller.logText().contains(QStringLiteral("stable line")));

    REQUIRE(logFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    logFile.close();
    controller.refreshLog();
    REQUIRE(controller.logText().contains(QStringLiteral("stable line")));
}

TEST_CASE("Developer console QML is wired into Main with tabs and F12 toggle", "[qml][developer-console]") {
    QFile mainFile(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(mainFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto main = QString::fromUtf8(mainFile.readAll());

    QFile paneFile(QStringLiteral(":/qt/qml/zinc/qml/components/DeveloperConsolePane.qml"));
    REQUIRE(paneFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto pane = QString::fromUtf8(paneFile.readAll());

    REQUIRE(main.contains(QStringLiteral("property bool developerConsoleVisible: false")));
    REQUIRE(main.contains(QStringLiteral("property bool developerConsolePoppedOut: false")));
    REQUIRE(main.contains(QStringLiteral("DeveloperConsoleController")));
    REQUIRE(main.contains(QStringLiteral("readWholeLogFile: GeneralPreferences.developerConsoleReadWholeLogFile")));
    REQUIRE(main.contains(QStringLiteral("logTailLineCount: GeneralPreferences.developerConsoleLogTailLineCount")));
    REQUIRE(main.contains(QStringLiteral("sequence: \"F12\"")));
    REQUIRE(main.contains(QStringLiteral("developerConsoleVisible = !developerConsoleVisible")));
    REQUIRE(main.contains(QStringLiteral("DeveloperConsolePane")));
    REQUIRE(main.contains(QStringLiteral("Window {")));
    REQUIRE(main.contains(QStringLiteral("title: qsTr(\"Zinc Developer Console\")")));
    REQUIRE(main.contains(QStringLiteral("visible: root.developerConsoleVisible && root.developerConsolePoppedOut")));
    REQUIRE(main.contains(QStringLiteral("developerConsoleEnabled: root.developerConsoleVisible")));
    REQUIRE(main.contains(QStringLiteral("onDeveloperConsoleToggleRequested")));
    REQUIRE(main.contains(QStringLiteral("root.developerConsoleVisible = enabled")));
    REQUIRE(pane.contains(QStringLiteral("TabButton")));
    REQUIRE(pane.contains(QStringLiteral("text: qsTr(\"Console\")")));
    REQUIRE(pane.contains(QStringLiteral("text: qsTr(\"Log\")")));
    REQUIRE(pane.contains(QStringLiteral("Flow {")));
    REQUIRE(pane.contains(QStringLiteral("width: 140")));
    REQUIRE(pane.contains(QStringLiteral("visible: tabBar.currentIndex === 1")));
    REQUIRE(pane.contains(QStringLiteral("property bool resizable: true")));
    REQUIRE(pane.contains(QStringLiteral("id: resizeHandle")));
    REQUIRE(pane.contains(QStringLiteral("cursorShape: Qt.SizeVerCursor")));
    REQUIRE(pane.contains(QStringLiteral("signal popOutRequested(bool popOut)")));
    REQUIRE(pane.contains(QStringLiteral("placeholderTextColor: ThemeManager.textPlaceholder")));
    REQUIRE(pane.contains(QStringLiteral("ScrollView")));
    REQUIRE(pane.contains(QStringLiteral("function scrollConsoleToBottom()")));
    REQUIRE(pane.contains(QStringLiteral("function scrollLogToBottom()")));
    REQUIRE(pane.contains(QStringLiteral("function handleScrollKey(event, scrollView, scrollToBottom)")));
    REQUIRE(pane.contains(QStringLiteral("Qt.Key_PageDown")));
    REQUIRE(pane.contains(QStringLiteral("Qt.Key_PageUp")));
    REQUIRE(pane.contains(QStringLiteral("Qt.Key_Home")));
    REQUIRE(pane.contains(QStringLiteral("Qt.Key_End")));
    REQUIRE(pane.contains(QStringLiteral("CheckBox")));
    REQUIRE(pane.contains(QStringLiteral("text: qsTr(\"Auto-refresh\")")));
    REQUIRE(pane.contains(QStringLiteral("Debug flags")));
    REQUIRE(pane.contains(QStringLiteral("debugFlagsExpanded")));
    REQUIRE(pane.contains(QStringLiteral("initializeDebugFlagsFromArguments(Qt.application.arguments)")));
    REQUIRE(pane.contains(QStringLiteral("setDebugFlagEnabled")));
    REQUIRE(pane.contains(QStringLiteral("debugFlagEnabled")));
    REQUIRE(pane.contains(QStringLiteral("color: ThemeManager.text")));

    QFile settingsDialogFile(QStringLiteral(":/qt/qml/zinc/qml/dialogs/SettingsDialog.qml"));
    REQUIRE(settingsDialogFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto settingsDialog = QString::fromUtf8(settingsDialogFile.readAll());

    QFile developerPageFile(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/DeveloperSettingsPage.qml"));
    REQUIRE(developerPageFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto developerPage = QString::fromUtf8(developerPageFile.readAll());

    REQUIRE(settingsDialog.contains(QStringLiteral("label: qsTr(\"Developer\")")));
    REQUIRE(settingsDialog.contains(QStringLiteral("SettingsPages.DeveloperSettingsPage")));
    REQUIRE(developerPage.contains(QStringLiteral("SettingsSwitch")));
    REQUIRE(developerPage.contains(QStringLiteral("developerConsoleToggleRequested")));
    REQUIRE(developerPage.contains(QStringLiteral("GeneralPreferences.developerConsoleReadWholeLogFile")));
    REQUIRE(developerPage.contains(QStringLiteral("GeneralPreferences.developerConsoleLogTailLineCount")));
    REQUIRE(developerPage.contains(QStringLiteral("SpinBox")));

    QFile generalPreferencesFile(QStringLiteral(":/qt/qml/zinc/qml/preferences/GeneralPreferences.qml"));
    REQUIRE(generalPreferencesFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto generalPreferences = QString::fromUtf8(generalPreferencesFile.readAll());
    REQUIRE(generalPreferences.contains(QStringLiteral("property bool developerConsoleReadWholeLogFile: false")));
}
