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

QString tryStartSyncBlock(const QString& mainQml) {
    const auto marker = QStringLiteral("function tryStartSync()");
    const auto pos = mainQml.indexOf(marker);
    if (pos < 0) return {};
    return mainQml.mid(pos, 1800);
}

} // namespace

TEST_CASE("QML: startup sync recovery only infers a workspace when paired devices agree", "[qml][sync]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());

    const auto block = tryStartSyncBlock(main);
    REQUIRE(!block.isEmpty());

    REQUIRE(block.contains(QStringLiteral("uniqueWorkspaceNames")));
    REQUIRE(block.contains(QStringLiteral("uniqueWorkspaceNames.length === 1")));
    REQUIRE_FALSE(block.contains(QStringLiteral("var wsId = devices[0].workspaceId")));
}
