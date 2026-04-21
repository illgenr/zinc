#pragma once

#include <QJsonObject>
#include <QString>

namespace zinc::network {

bool sync_trace_enabled();
void write_sync_trace(const QString& event, QJsonObject fields = {});

} // namespace zinc::network
