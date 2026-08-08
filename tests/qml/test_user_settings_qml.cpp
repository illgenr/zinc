#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QString>

namespace {

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

} // namespace

TEST_CASE("QML: SettingsDialog exposes user settings page", "[qml][settings][user]") {
    const auto dialog = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/SettingsDialog.qml"));
    const auto page = readAllText(QStringLiteral(":/qt/qml/zinc/qml/dialogs/settings/UserSettingsPage.qml"));

    REQUIRE(!dialog.isEmpty());
    REQUIRE(!page.isEmpty());
    REQUIRE(dialog.contains(QStringLiteral("{ label: \"User\", icon:")));
    REQUIRE(dialog.contains(QStringLiteral("SettingsPages.UserSettingsPage")));
    REQUIRE(page.contains(QStringLiteral("id: userNameField")));
    REQUIRE(page.contains(QStringLiteral("DataStore.currentUserName()")));
    REQUIRE(page.contains(QStringLiteral("DataStore.setCurrentUserName(name)")));
    REQUIRE(page.contains(QStringLiteral("text: \"Save Username\"")));
    REQUIRE(page.contains(QStringLiteral("signal pairUser()")));
    REQUIRE(page.contains(QStringLiteral("text: \"Pair\"")));
    REQUIRE_FALSE(page.contains(QStringLiteral("Pairing Code")));
    REQUIRE(dialog.contains(QStringLiteral("signal pairUserRequested()")));
    REQUIRE(dialog.contains(QStringLiteral("root.pairUserRequested()")));
}
