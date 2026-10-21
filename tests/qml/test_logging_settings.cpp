#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QtGlobal>

#include "ui/logging.hpp"

namespace {

constexpr auto kKeyLoggingEnabled = "General/loggingEnabled";
constexpr auto kKeyLogSizeMb = "General/logSizeMb";

void sentinel_message_handler(QtMsgType, const QMessageLogContext&, const QString&) {}

} // namespace

TEST_CASE("Logging settings: defaults enable logging with 5 MB max size", "[qml][settings][logging]") {
    QSettings settings;
    settings.remove(QString::fromLatin1(kKeyLoggingEnabled));
    settings.remove(QString::fromLatin1(kKeyLogSizeMb));

    REQUIRE(zinc::ui::file_logging_enabled());
    REQUIRE(zinc::ui::max_log_file_size_bytes() == 5 * 1024 * 1024);
    REQUIRE(!zinc::ui::default_log_file_path().isEmpty());
}

TEST_CASE("Logging settings: persisted overrides are normalized", "[qml][settings][logging]") {
    QSettings settings;
    settings.setValue(QString::fromLatin1(kKeyLoggingEnabled), false);
    settings.setValue(QString::fromLatin1(kKeyLogSizeMb), 12);

    REQUIRE_FALSE(zinc::ui::file_logging_enabled());
    REQUIRE(zinc::ui::max_log_file_size_bytes() == 12 * 1024 * 1024);

    settings.setValue(QString::fromLatin1(kKeyLogSizeMb), 0);
    REQUIRE(zinc::ui::max_log_file_size_bytes() == 1 * 1024 * 1024);
}

TEST_CASE("Logging install: skips custom message handler under GammaRay env", "[qml][settings][logging]") {
    qputenv("GAMMARAY_TEST_ONLY", "1");

    const auto old = qInstallMessageHandler(sentinel_message_handler);
    zinc::ui::install_file_logging();
    const auto active = qInstallMessageHandler(old);

    qunsetenv("GAMMARAY_TEST_ONLY");

    REQUIRE(active == sentinel_message_handler);
}

TEST_CASE("Logging file: reaching the cap trims once instead of rewriting every line", "[qml][settings][logging]") {
    QSettings settings;
    settings.setValue(QString::fromLatin1(kKeyLoggingEnabled), true);
    settings.setValue(QString::fromLatin1(kKeyLogSizeMb), 1);
    constexpr qint64 maxBytes = 1024 * 1024;

    const auto path = zinc::ui::default_log_file_path();
    REQUIRE_FALSE(path.isEmpty());
    QDir().mkpath(QFileInfo(path).absolutePath());
    {
        QFile seed(path);
        REQUIRE(seed.open(QIODevice::WriteOnly | QIODevice::Truncate));
        const QByteArray line(99, 'x');
        while (seed.size() + 100 <= maxBytes) {
            seed.write(line + '\n');
        }
    }

    const auto previous = qInstallMessageHandler(nullptr);
    zinc::ui::install_file_logging();
    for (int i = 0; i < 20; ++i) {
        qWarning("overflow line %d", i);
    }
    const auto afterOverflow = QFileInfo(path).size();
    qWarning("one more line");
    const auto afterNextLine = QFileInfo(path).size();
    qInstallMessageHandler(previous);
    settings.remove(QString::fromLatin1(kKeyLogSizeMb));

    // Trimming keeps roughly the newest half, leaving room to append without another rewrite.
    REQUIRE(afterOverflow <= maxBytes / 2 + 4096);
    REQUIRE(afterNextLine > afterOverflow);

    QFile reader(path);
    REQUIRE(reader.open(QIODevice::ReadOnly));
    const auto contents = reader.readAll();
    REQUIRE(contents.startsWith(QByteArray(99, 'x') + '\n'));
    REQUIRE(contents.contains("overflow line 0"));
    REQUIRE(contents.contains("one more line"));
}
