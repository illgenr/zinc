#pragma once

#include <QString>

#include "core/types.hpp"

class QSettings;

namespace zinc::ui {

struct DeviceIdResolution {
    enum class Source { Loaded, GeneratedMissing, GeneratedInvalid };

    Uuid id;
    Source source = Source::Loaded;
    bool persisted = true;
    // The unreadable stored string when source is GeneratedInvalid (untruncated).
    QString invalidStoredValue;
};

// Reads the device ID at `key`; when missing or unparseable, generates one, writes it,
// syncs the settings and verifies the write. A valid stored ID is never rewritten.
DeviceIdResolution resolveDeviceId(QSettings& settings, const QString& key);

QString deviceIdSourceName(DeviceIdResolution::Source source);

} // namespace zinc::ui
