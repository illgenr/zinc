#include <QByteArray>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QDir>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <catch2/catch_session.hpp>
#include <optional>
#include <vector>

int main(int argc, char** argv) {
    QByteArray noSyncArgument("--no-sync");
    std::vector<char*> qtArguments(argv, argv + argc);
    qtArguments.push_back(noSyncArgument.data());
    qtArguments.push_back(nullptr);
    int qtArgumentCount = argc + 1;
    QGuiApplication app(qtArgumentCount, qtArguments.data());
    QCoreApplication::setOrganizationName("zinc");
    QCoreApplication::setOrganizationDomain("zinc.app");
    QCoreApplication::setApplicationName("zinc_qml_tests");
    // A fresh home per run keeps persisted settings (database path, page-tree expansion) from leaking between runs.
    // Child test processes inherit ZINC_QML_TESTS_HOME so they share their parent's state.
    std::optional<QTemporaryDir> ownedHome;
    auto testHome = qEnvironmentVariable("ZINC_QML_TESTS_HOME");
    if (testHome.isEmpty()) {
        ownedHome.emplace(QDir::tempPath() + QStringLiteral("/zinc_qml_tests_home-XXXXXX"));
        if (!ownedHome->isValid()) return 1;
        testHome = ownedHome->path();
        qputenv("ZINC_QML_TESTS_HOME", testHome.toUtf8());
    }
    qputenv("HOME", testHome.toUtf8());
    QStandardPaths::setTestModeEnabled(true);
    Catch::Session session;
    return session.run(argc, argv);
}
