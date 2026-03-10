#include <catch2/catch_test_macros.hpp>

#include <QSettings>

#include "ui/logging.hpp"

namespace {

constexpr auto kKeyLoggingEnabled = "General/loggingEnabled";
constexpr auto kKeyLogSizeMb = "General/logSizeMb";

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
