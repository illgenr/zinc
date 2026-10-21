#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QRegularExpression>
#include <QString>

namespace {

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

bool containsRegex(const QString& text, const QRegularExpression& re) {
    return re.match(text).hasMatch();
}

} // namespace

TEST_CASE("QML: Mobile editor history arrows sit between settings and menu", "[qml][mobile][history]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    const auto headerStart = main.indexOf(QStringLiteral("id: mobileEditorComponent"));
    REQUIRE(headerStart >= 0);
    const auto settingsPos = main.indexOf(QStringLiteral("objectName: \"mobileEditorSettingsButton\""), headerStart);
    const auto backPos = main.indexOf(QStringLiteral("objectName: \"mobileEditorHistoryBackButton\""), headerStart);
    const auto forwardPos = main.indexOf(QStringLiteral("objectName: \"mobileEditorHistoryForwardButton\""), headerStart);
    const auto menuPos = main.indexOf(QStringLiteral("objectName: \"mobileEditorMenuButton\""), headerStart);
    REQUIRE(settingsPos >= 0);
    REQUIRE(backPos > settingsPos);
    REQUIRE(forwardPos > backPos);
    REQUIRE(menuPos > forwardPos);

    const auto back = main.mid(backPos, forwardPos - backPos);
    const auto forward = main.mid(forwardPos, menuPos - forwardPos);
    REQUIRE(back.contains(QStringLiteral("text: \"←\"")));
    REQUIRE(forward.contains(QStringLiteral("text: \"→\"")));
    REQUIRE(back.contains(QStringLiteral("enabled: root.databaseActive && root.currentPage !== null && root.canNavigateBackInHistory()")));
    REQUIRE(forward.contains(QStringLiteral("enabled: root.databaseActive && root.currentPage !== null && root.canNavigateForwardInHistory()")));
    REQUIRE(back.contains(QStringLiteral("onClicked: root.navigateBackInHistory()")));
    REQUIRE(forward.contains(QStringLiteral("onClicked: root.navigateForwardInHistory()")));
    for (const auto& button : {back, forward}) {
        REQUIRE(button.contains(QStringLiteral("color: parent.enabled ? ThemeManager.text : ThemeManager.textSecondary")));
        REQUIRE(button.contains(QStringLiteral("ThemeManager.surfaceActive")));
    }
}

TEST_CASE("QML: Mobile navigation controls return to the current editor", "[qml][mobile]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    REQUIRE(main.contains(QStringLiteral("function openCurrentMobileEditorPage()")));
    REQUIRE(containsRegex(main, QRegularExpression(QStringLiteral(R"(recordHistory:\s*false)"))));
    REQUIRE(containsRegex(main, QRegularExpression(QStringLiteral(R"(openMobileEditor:\s*true)"))));

    const auto notesHeaderPos = main.indexOf(QStringLiteral("id: mobileNotesListComponent"));
    REQUIRE(notesHeaderPos >= 0);
    const auto notesHeaderEnd = main.indexOf(QStringLiteral("id: mobileEditorComponent"), notesHeaderPos);
    REQUIRE(notesHeaderEnd > notesHeaderPos);
    const auto notesHeader = main.mid(notesHeaderPos, notesHeaderEnd - notesHeaderPos);
    const auto syncButtonsPos = notesHeader.indexOf(QStringLiteral("SyncButtons {"));
    const auto syncIndicatorPos = notesHeader.indexOf(QStringLiteral("objectName: \"mobileSyncActivityIndicator\""));
    const auto editorButtonPos = notesHeader.indexOf(QStringLiteral("objectName: \"mobileCurrentEditorButton\""));
    REQUIRE(syncButtonsPos >= 0);
    REQUIRE(syncIndicatorPos > syncButtonsPos);
    REQUIRE(editorButtonPos > syncButtonsPos);
    REQUIRE(notesHeader.contains(QStringLiteral("visible: appSyncController ? appSyncController.syncActivity : false")));
    REQUIRE(notesHeader.contains(QStringLiteral("color: ThemeManager.textSecondary")));
    REQUIRE(notesHeader.contains(QStringLiteral("RotationAnimator on rotation")));
    REQUIRE(notesHeader.contains(QStringLiteral("running: mobileSyncActivityIndicator.visible")));
    REQUIRE(containsRegex(notesHeader, QRegularExpression(QStringLiteral(R"(onClicked:\s*root\.openCurrentMobileEditorPage\(\))"))));

    const auto editorHeaderPos = main.indexOf(QStringLiteral("id: mobileEditorComponent"));
    REQUIRE(editorHeaderPos >= 0);
    const auto editorMenuPos = main.indexOf(QStringLiteral("id: mobileEditorOptionsMenu"), editorHeaderPos);
    REQUIRE(editorMenuPos > editorHeaderPos);
    const auto editorHeader = main.mid(editorHeaderPos, editorMenuPos - editorHeaderPos);
    const auto settingsPos = editorHeader.indexOf(QStringLiteral("objectName: \"mobileEditorSettingsButton\""));
    const auto menuPos = editorHeader.indexOf(QStringLiteral("objectName: \"mobileEditorMenuButton\""));
    REQUIRE(settingsPos >= 0);
    REQUIRE(menuPos > settingsPos);
    REQUIRE(containsRegex(editorHeader, QRegularExpression(QStringLiteral(R"(onClicked:\s*settingsDialog\.open\(\))"))));

    const auto swipePos = main.indexOf(QStringLiteral("objectName: \"mobileNotesListEditorSwipeHandler\""));
    REQUIRE(swipePos >= 0);
    const auto swipe = main.mid(swipePos, 1600);
    REQUIRE(containsRegex(swipe, QRegularExpression(QStringLiteral(R"(dx\s*<=\s*-minimumSwipeDistance)"))));
    REQUIRE(containsRegex(swipe, QRegularExpression(QStringLiteral(R"(root\.openCurrentMobileEditorPage\(\))"))));
}
