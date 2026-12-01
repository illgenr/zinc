#include "ui/DeviceIdentity.hpp"

#include <QSettings>

namespace zinc::ui {

DeviceIdResolution resolveDeviceId(QSettings& settings, const QString& key) {
    const QString stored = settings.value(key).toString();
    if (!stored.isEmpty()) {
        if (const auto parsed = Uuid::parse(stored.toStdString())) {
            return {*parsed, DeviceIdResolution::Source::Loaded, true, {}};
        }
    }
    const auto source = stored.isEmpty() ? DeviceIdResolution::Source::GeneratedMissing
                                         : DeviceIdResolution::Source::GeneratedInvalid;
    const auto id = Uuid::generate();
    const QString text = QString::fromStdString(id.to_string());
    settings.setValue(key, text);
    settings.sync();
    const bool persisted = settings.status() == QSettings::NoError
        && settings.value(key).toString() == text;
    return {id, source, persisted, stored};
}

QString deviceIdSourceName(DeviceIdResolution::Source source) {
    switch (source) {
    case DeviceIdResolution::Source::Loaded: return QStringLiteral("loaded");
    case DeviceIdResolution::Source::GeneratedMissing: return QStringLiteral("generated-missing");
    case DeviceIdResolution::Source::GeneratedInvalid: return QStringLiteral("generated-invalid");
    }
    return QStringLiteral("unknown");
}

} // namespace zinc::ui
