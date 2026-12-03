#include <QByteArray>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QDir>
#include <QLocale>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUdpSocket>
#include <catch2/catch_session.hpp>
#include <optional>
#include <vector>

#include "ui/DataStore.hpp"
#include "ui/LocaleManager.hpp"

int main(int argc, char** argv) {
    QByteArray noSyncArgument("--no-sync");
    std::vector<char*> qtArguments(argv, argv + argc);
    qtArguments.push_back(noSyncArgument.data());
    qtArguments.push_back(nullptr);
    int qtArgumentCount = argc + 1;
    QGuiApplication app(qtArgumentCount, qtArguments.data());
    zinc::ui::DataStore::setExternalUrlOpener([](const QUrl& url) { return QDesktopServices::openUrl(url); });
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
    // The application API serves a socket and takes an ownership claim in the runtime folder. Keep every test
    // (anything that builds Main.qml or ApplicationApiHost, not only the IPC tests) away from a real Zinc's folder.
    // Children inherit it; tests that need their own folder override it for their processes.
    if (!qEnvironmentVariableIsSet("ZINC_API_RUNTIME_DIR")) {
        qputenv("ZINC_API_RUNTIME_DIR", (testHome + QStringLiteral("/api-runtime")).toUtf8());
    }
    // Each run discovers peers on its own free UDP port and listens for sync on an ephemeral TCP port,
    // so a running Zinc, or another test run, neither blocks this run nor hears its traffic.
    // Child test processes inherit the parent's ports.
    if (!qEnvironmentVariableIsSet("ZINC_DISCOVERY_PORT")) {
        QUdpSocket probe;
        if (!probe.bind(QHostAddress::AnyIPv4, 0, QUdpSocket::DontShareAddress)) return 1;
        qputenv("ZINC_DISCOVERY_PORT", QByteArray::number(probe.localPort()));
    }
    if (!qEnvironmentVariableIsSet("ZINC_SYNC_PORT")) qputenv("ZINC_SYNC_PORT", "0");
    QStandardPaths::setTestModeEnabled(true);
    // Tests check English UI text and formats whatever the machine's language is.
    zinc::ui::LocaleManager::instance().setLanguage(QStringLiteral("en"));
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
    Catch::Session session;
    return session.run(argc, argv);
}
