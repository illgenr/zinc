#include "network/sync_trace.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QTextStream>
#include <QThread>

namespace zinc::network {

namespace {

QMutex& trace_mutex() {
    static QMutex mutex;
    return mutex;
}

QString trace_path() {
    return qEnvironmentVariable(QStringLiteral("ZINC_SYNC_TRACE_PATH").toLatin1().constData()).trimmed();
}

bool trace_stdout_enabled() {
    return qEnvironmentVariableIsSet("ZINC_SYNC_TRACE_STDOUT");
}

QString trace_device_name() {
    const auto fromEnv = qEnvironmentVariable("ZINC_SYNC_TRACE_DEVICE").trimmed();
    if (!fromEnv.isEmpty()) {
        return fromEnv;
    }
    return QCoreApplication::applicationName();
}

void write_line(const QByteArray& line) {
    QMutexLocker lock(&trace_mutex());
    if (trace_stdout_enabled()) {
        QTextStream(stdout) << QString::fromUtf8(line) << Qt::endl;
    }

    const auto path = trace_path();
    if (path.isEmpty()) {
        return;
    }

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return;
    }
    file.write(line);
    file.write("\n");
}

} // namespace

bool sync_trace_enabled() {
    return trace_stdout_enabled() || !trace_path().isEmpty();
}

void write_sync_trace(const QString& event, QJsonObject fields) {
    if (!sync_trace_enabled() || event.trimmed().isEmpty()) {
        return;
    }

    fields.insert(QStringLiteral("event"), event);
    fields.insert(QStringLiteral("device"), trace_device_name());
    fields.insert(QStringLiteral("tUtcMs"), QDateTime::currentMSecsSinceEpoch());
    fields.insert(QStringLiteral("thread"),
                  QString::number(reinterpret_cast<quintptr>(QThread::currentThreadId())));

    const auto line = QJsonDocument(fields).toJson(QJsonDocument::Compact);
    write_line(line);
}

} // namespace zinc::network
