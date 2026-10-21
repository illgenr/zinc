#include "ui/logging.hpp"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QSettings>
#include <QStandardPaths>
#include <QProcessEnvironment>
#include <QtGlobal>

#include <limits>
#include <cstdio>
#include <cstdlib>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace zinc::ui {
namespace {

constexpr auto kLoggingEnabledKey = "General/loggingEnabled";
constexpr auto kLogSizeMbKey = "General/logSizeMb";
constexpr qint64 kOneMegabyte = 1024 * 1024;
constexpr qint64 kDefaultMaxLogBytes = 5 * kOneMegabyte;
constexpr qint64 kBufferedLogFlushIntervalMs = 250;

QString compute_log_file_path() {
    const auto base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty()) {
        return QString{};
    }
    return QDir(base).filePath(QStringLiteral("logs/zinc.log"));
}

const char* level_tag(QtMsgType type) {
    switch (type) {
        case QtDebugMsg: return "D";
        case QtInfoMsg: return "I";
        case QtWarningMsg: return "W";
        case QtCriticalMsg: return "C";
        case QtFatalMsg: return "F";
    }
    return "?";
}

constexpr qint64 kSettingsCacheMs = 1000;

struct LoggerSettings {
    bool enabled = true;
    qint64 max_bytes = kDefaultMaxLogBytes;
};

struct LoggerState {
    QMutex mu;
    QFile file;
    QElapsedTimer flush_timer;
    // Constructing QSettings on every message is too slow for the UI thread; settings
    // edits made through the preferences UI take effect within kSettingsCacheMs.
    LoggerSettings settings;
    QElapsedTimer settings_age;
};

LoggerState& state() {
    static LoggerState s{};
    return s;
}

bool read_logging_enabled(QSettings& settings) {
    return settings.value(QString::fromLatin1(kLoggingEnabledKey), true).toBool();
}

qint64 read_max_log_file_size_bytes(QSettings& settings) {
    const auto sizeMb = qMax(settings.value(QString::fromLatin1(kLogSizeMbKey), 5).toInt(), 1);
    return static_cast<qint64>(sizeMb) * kOneMegabyte;
}

LoggerSettings read_logger_settings() {
    QSettings settings;
    return {read_logging_enabled(settings), read_max_log_file_size_bytes(settings)};
}

const LoggerSettings& cached_logger_settings(LoggerState& s) {
    if (!s.settings_age.isValid() || s.settings_age.elapsed() >= kSettingsCacheMs) {
        s.settings = read_logger_settings();
        s.settings_age.start();
    }
    return s.settings;
}

// Trims to the newest half of the cap (starting at a line boundary) so the file can grow
// again before the next trim, instead of rewriting the whole file on every line.
QByteArray bounded_log_bytes(const QByteArray& existing,
                             const QByteArray& appended,
                             const qint64 maxBytes) {
    const auto combined = existing + appended;
    if (maxBytes <= 0 || combined.size() <= maxBytes) {
        return combined;
    }

    const auto keepBytes = static_cast<qsizetype>(qMin(maxBytes / 2, static_cast<qint64>(std::numeric_limits<int>::max())));
    const auto kept = combined.right(keepBytes);
    const auto lineStart = kept.indexOf('\n');
    return lineStart >= 0 && lineStart + 1 < kept.size() ? kept.mid(lineStart + 1) : kept;
}

void ensure_open(LoggerState& s, const QString& path) {
    if (s.file.isOpen() && s.file.fileName() == path) {
        return;
    }

    if (s.file.isOpen()) {
        s.file.close();
    }

    if (path.isEmpty()) {
        return;
    }

    QDir dir(QFileInfo(path).absolutePath());
    dir.mkpath(QStringLiteral("."));

    s.file.setFileName(path);
    const auto opened = s.file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
    Q_UNUSED(opened);
    if (!s.flush_timer.isValid()) {
        s.flush_timer.start();
    }
}

bool is_gammaray_environment_present() {
    const auto env = QProcessEnvironment::systemEnvironment();
    const auto keys = env.keys();
    for (const auto& key : keys) {
        if (key.startsWith(QStringLiteral("GAMMARAY_"), Qt::CaseInsensitive)) {
            return true;
        }
    }
    return false;
}

void write_bounded_log(QFile& file,
                       const QByteArray& lineUtf8,
                       const qint64 maxBytes,
                       const bool flushNow) {
    if (!file.isOpen()) {
        return;
    }

    if (file.size() + lineUtf8.size() <= maxBytes) {
        file.write(lineUtf8);
        if (flushNow) {
            file.flush();
        }
        return;
    }

    const auto path = file.fileName();
    file.flush();
    file.close();

    QFile reader(path);
    QByteArray existing;
    if (reader.open(QIODevice::ReadOnly | QIODevice::Text)) {
        existing = reader.readAll();
        reader.close();
    }

    QFile writer(path);
    if (writer.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        writer.write(bounded_log_bytes(existing, lineUtf8, maxBytes));
        writer.flush();
        writer.close();
    }

    file.setFileName(path);
    const auto reopened = file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
    Q_UNUSED(reopened);
}

void message_handler(QtMsgType type,
                     const QMessageLogContext& ctx,
                     const QString& msg) {
    thread_local bool inHandler = false;
    if (inHandler) {
        std::fputs(msg.toLocal8Bit().constData(), stderr);
        std::fputc('\n', stderr);
        if (type == QtFatalMsg) {
            std::fflush(stderr);
            std::abort();
        }
        return;
    }
    inHandler = true;
    struct ReentrancyReset final {
        bool* flag;
        ~ReentrancyReset() { *flag = false; }
    } reset{&inHandler};

    auto& s = state();
    QMutexLocker lock(&s.mu);
    const auto settings = cached_logger_settings(s);
    if (!settings.enabled) {
        return;
    }

    ensure_open(s, compute_log_file_path());

    const auto ts = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    const auto cat = ctx.category ? QString::fromLatin1(ctx.category) : QStringLiteral("");

    const auto line = QStringLiteral("%1 %2 %3 %4\n")
                          .arg(ts, QString::fromLatin1(level_tag(type)), cat, msg);

    if (s.file.isOpen()) {
        const auto shouldFlush =
            type == QtWarningMsg ||
            type == QtCriticalMsg ||
            type == QtFatalMsg ||
            !s.flush_timer.isValid() ||
            s.flush_timer.elapsed() >= kBufferedLogFlushIntervalMs;
        write_bounded_log(s.file, line.toUtf8(), settings.max_bytes, shouldFlush);
        if (shouldFlush && s.flush_timer.isValid()) {
            s.flush_timer.restart();
        }
    }

#ifdef Q_OS_WIN
    OutputDebugStringW(reinterpret_cast<const wchar_t*>(line.utf16()));
#endif

    if (type == QtFatalMsg) {
        std::abort();
    }
}

} // namespace

void install_file_logging() {
    if (is_gammaray_environment_present()) {
        return;
    }

    // Keep the pattern stable; our message handler already stamps time/level/category.
    qSetMessagePattern(QStringLiteral("%{category} %{message}"));
    qInstallMessageHandler(message_handler);
}

bool file_logging_enabled() {
    QSettings settings;
    return read_logging_enabled(settings);
}

qint64 max_log_file_size_bytes() {
    QSettings settings;
    return read_max_log_file_size_bytes(settings);
}

QString default_log_file_path() {
    return compute_log_file_path();
}

void flush_file_logging() {
    auto& s = state();
    QMutexLocker lock(&s.mu);
    if (s.file.isOpen()) {
        s.file.flush();
    }
}

} // namespace zinc::ui
