#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>

#include "ui/DeviceIdentity.hpp"

using zinc::ui::DeviceIdResolution;
using zinc::ui::resolveDeviceId;

namespace {
const QString kKey = QStringLiteral("sync/device_id");
}

TEST_CASE("DeviceIdentity: missing key generates, persists, then loads", "[device-identity]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("s.ini"));
    QSettings settings(path, QSettings::IniFormat);
    const auto first = resolveDeviceId(settings, kKey);
    CHECK(first.source == DeviceIdResolution::Source::GeneratedMissing);
    CHECK(first.persisted);
    const auto second = resolveDeviceId(settings, kKey);
    CHECK(second.source == DeviceIdResolution::Source::Loaded);
    CHECK(second.id == first.id);
    QSettings reread(path, QSettings::IniFormat);
    CHECK(reread.value(kKey).toString() == QString::fromStdString(first.id.to_string()));
}

TEST_CASE("DeviceIdentity: invalid value is replaced", "[device-identity]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    QSettings settings(dir.filePath(QStringLiteral("s.ini")), QSettings::IniFormat);
    settings.setValue(kKey, QStringLiteral("not-a-uuid"));
    const auto r = resolveDeviceId(settings, kKey);
    CHECK(r.source == DeviceIdResolution::Source::GeneratedInvalid);
    CHECK(r.invalidStoredValue == QStringLiteral("not-a-uuid"));
    CHECK(r.persisted);
    CHECK(settings.value(kKey).toString() == QString::fromStdString(r.id.to_string()));
}

TEST_CASE("DeviceIdentity: valid id is never rewritten", "[device-identity]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("s.ini"));
    const auto existing = zinc::Uuid::generate();
    const QString text = QString::fromStdString(existing.to_string());
    {
        QSettings seed(path, QSettings::IniFormat);
        seed.setValue(kKey, text);
        seed.sync();
    }
    // Make the file unwritable: a rewrite attempt would flag an error.
    QFile::setPermissions(path, QFileDevice::ReadOwner);
    QSettings settings(path, QSettings::IniFormat);
    const auto r = resolveDeviceId(settings, kKey);
    CHECK(r.source == DeviceIdResolution::Source::Loaded);
    CHECK(r.id == existing);
    CHECK(r.persisted);
    CHECK(settings.status() == QSettings::NoError);
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
}

TEST_CASE("DeviceIdentity: unwritable settings report not persisted", "[device-identity]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    // The settings path is a directory, so it can never be written as a file.
    const QString path = dir.filePath(QStringLiteral("as_dir.ini"));
    REQUIRE(QDir().mkdir(path));
    QSettings settings(path, QSettings::IniFormat);
    const auto r = resolveDeviceId(settings, kKey);
    CHECK(r.source == DeviceIdResolution::Source::GeneratedMissing);
    CHECK_FALSE(r.persisted);
}
