#include <QByteArray>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QDir>
#include <QLocale>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <catch2/catch_session.hpp>
#include <optional>
#include <vector>

#include "ui/LocaleManager.hpp"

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
    // Workspaces store canonical paths, and macOS's temp dir sits under /var, a symlink to
    // /private/var, so tests compare them against QTemporaryDir paths from a canonical temp dir.
    const auto tempPath = QDir(QDir::tempPath()).canonicalPath();
    if (!tempPath.isEmpty()) qputenv("TMPDIR", tempPath.toUtf8());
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
    // Tests check English UI text and formats whatever the machine's language is.
    zinc::ui::LocaleManager::instance().setLanguage(QStringLiteral("en"));
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
    Catch::Session session;
    return session.run(argc, argv);
}
