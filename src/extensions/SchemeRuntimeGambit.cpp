// EXPERIMENTAL Gambit implementation of SchemeRuntime.hpp (plan/gambit-scheme.md, phase 1).
// Linked into zinc-extension-host-gambit only (-DZINC_GAMBIT_HELPER=ON); Biwa stays the default.
//
// EXPERIMENTAL: not contained. The Scheme code runs in Gambit's interpreter with its whole
// global environment (files, processes, `load`, `exit`, `##` internals). Do not ship.
//
// Gambit has one runtime per process. The helper runs one command per process (one-shot) or one
// session per process (--repl), so the runtime is started once, lazily, and never restarted;
// a second SchemeRepl in the same process shares it (and its definitions). The Scheme side is
// src/extensions/gambit/zinc_gambit_runtime.scm; it returns plain string fields and this file
// builds the same JSON the Biwa bootstrap produces. Nothing is written to stdout: Scheme's
// current-output-port is captured into a capped buffer.

#include "extensions/SchemeRuntime.hpp"

#include <QElapsedTimer>
#include <QtGlobal>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#if defined(Q_OS_UNIX)
#include <fcntl.h>
#endif

#define ___VERSION 409008
extern "C" {
#include "gambit.h"

extern ___mod_or_lnk ZINC_GAMBIT_RUNTIME_LINKER(___global_state);
// c-define'd in zinc_gambit_runtime.scm. Returned strings are allocated by Gambit's C
// interface and released with ___release_string. Status: 0 ok, 1 error, 2 timeout.
int zinc_gambit_run_command(char *source, char *entry, char *command, int read, int replace,
                            char *selection, int logLimit, int timeoutMs);
int zinc_gambit_repl_init(int valueLimit);
int zinc_gambit_repl_eval(char *source, int outputLimit, int timeoutMs);
char *zinc_gambit_field(int index);
}

namespace zinc::extensions {

namespace {

enum Field { Status = 0, Code, Message, Line, Kind, Text, Output, Truncated };
enum Status { Ok = 0, Failed = 1, TimedOut = 2 };

// Gambit's console ports put stdin/stdout/stderr in non-blocking mode. The helper frames its
// protocol with blocking C stdio on those descriptors (fread would see EAGAIN as end of input,
// fwrite would drop part of a large reply), so they are made blocking again after setup. The
// Scheme side never reads or writes the console ports.
void restoreBlockingStdio() {
#if defined(Q_OS_UNIX)
    for (int fd = 0; fd <= 2; ++fd) {
        const int flags = fcntl(fd, F_GETFL);
        if (flags >= 0 && (flags & O_NONBLOCK) != 0) {
            fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
        }
    }
#endif
}

// Starts Gambit once per process and shuts it down at exit. Calling ___setup directly (not
// ___main) means GAMBOPT, command-line options and ~/.gambini are never read.
struct GambitProcess {
    bool ok = false;
    QString error;

    GambitProcess() {
        ___setup_params_struct params;
        ___setup_params_reset(&params);
        params.version = ___VERSION;
        params.linker = ZINC_GAMBIT_RUNTIME_LINKER;
        const ___SCMOBJ code = ___setup(&params);
        if (code != ___FIX(___NO_ERR)) {
            error = QStringLiteral("Gambit runtime failed to start (code %1)")
                        .arg(static_cast<long long>(code));
            return;
        }
        restoreBlockingStdio();
        ok = true;
    }
    ~GambitProcess() {
        if (ok) {
            ___cleanup();
        }
    }
    GambitProcess(const GambitProcess&) = delete;
    GambitProcess& operator=(const GambitProcess&) = delete;
};

const GambitProcess& gambit() {
    static const GambitProcess process;
    return process;
}

QString field(Field index) {
    char* raw = zinc_gambit_field(index);
    if (!raw) {
        return {};
    }
    const QString value = QString::fromUtf8(raw);
    ___release_string(raw);
    return value;
}

// `text` cut to at most `maxBytes` of UTF-8 without splitting a character.
QString clampUtf8(const QString& text, qsizetype maxBytes, bool* cut) {
    qsizetype bytes = 0;
    qsizetype end = 0;
    while (end < text.size()) {
        const bool pair = text.at(end).isHighSurrogate() && end + 1 < text.size()
                          && text.at(end + 1).isLowSurrogate();
        const qsizetype units = pair ? 2 : 1;
        const qsizetype size = text.mid(end, units).toUtf8().size();
        if (bytes + size > maxBytes) {
            *cut = true;
            return text.left(end);
        }
        bytes += size;
        end += units;
    }
    return text;
}

QByteArray errorReply(const QString& code, const QString& message, const QString& file = {},
                      int line = 0, const QString& log = {}) {
    QJsonObject error{{QStringLiteral("code"), code},
                      {QStringLiteral("message"), message.left(1024)}};
    if (!file.isEmpty()) {
        error.insert(QStringLiteral("file"), file);
    }
    if (line > 0) {
        error.insert(QStringLiteral("line"), line);
    }
    QJsonObject reply{{QStringLiteral("protocol"), kProtocolVersion},
                      {QStringLiteral("ok"), false},
                      {QStringLiteral("error"), error}};
    if (!log.isEmpty()) {
        reply.insert(QStringLiteral("log"), log);
    }
    return QJsonDocument(reply).toJson(QJsonDocument::Compact);
}

}  // namespace

QString schemeRuntimeDescription() {
    return QStringLiteral("Gambit %1.%2.%3 (interpreted)")
        .arg(___VERSION / 100000)
        .arg((___VERSION / 1000) % 100)
        .arg(___VERSION % 1000);
}

QByteArray runSchemeRequest(const RunRequest& request, SchemeRunStats* stats) {
    SchemeRunStats localStats;
    SchemeRunStats& s = stats ? *stats : localStats;

    QElapsedTimer timer;
    timer.start();
    const GambitProcess& process = gambit();
    s.bootstrapMs = timer.restart();
    if (!process.ok) {
        return errorReply(codes::kRuntimeUnavailable, process.error);
    }

    const QByteArray source = request.source.toUtf8();
    const QByteArray entry = request.entry.toUtf8();
    const QString commandName = request.input.value(QStringLiteral("command")).toString();
    const QByteArray command = commandName.toUtf8();
    const QByteArray selection = request.input.value(QStringLiteral("selection")).toString().toUtf8();
    const int status = zinc_gambit_run_command(
        const_cast<char*>(source.constData()), const_cast<char*>(entry.constData()),
        const_cast<char*>(command.constData()),
        request.capabilities.contains(kCapSelectionRead) ? 1 : 0,
        request.capabilities.contains(kCapSelectionReplace) ? 1 : 0,
        const_cast<char*>(selection.constData()), static_cast<int>(limits::kMaxLogBytes),
        request.timeoutMs);
    s.runMs = timer.elapsed();

    bool cut = false;
    const QString log = clampUtf8(field(Output), limits::kMaxLogBytes, &cut);
    if (status == TimedOut) {
        s.timedOut = true;
        return errorReply(codes::kTimeout,
                          QStringLiteral("command did not finish within %1 ms")
                              .arg(request.timeoutMs),
                          {}, 0, log);
    }
    if (status != Ok) {
        return errorReply(field(Code), field(Message), request.entry, field(Line).toInt(), log);
    }
    QJsonObject reply{
        {QStringLiteral("protocol"), kProtocolVersion},
        {QStringLiteral("ok"), true},
        {QStringLiteral("result"), QJsonObject{{QStringLiteral("kind"), field(Kind)},
                                               {QStringLiteral("text"), field(Text)}}},
    };
    if (!log.isEmpty()) {
        reply.insert(QStringLiteral("log"), log);
    }
    return QJsonDocument(reply).toJson(QJsonDocument::Compact);
}

struct SchemeRepl::Impl {
    QString startError;
    bool ready = false;
    bool ended = false;
};

SchemeRepl::SchemeRepl() : impl_(std::make_unique<Impl>()) {
    const GambitProcess& process = gambit();
    if (!process.ok) {
        impl_->startError = process.error;
        return;
    }
    zinc_gambit_repl_init(static_cast<int>(limits::kMaxReplValueBytes));
    impl_->ready = true;
}

SchemeRepl::~SchemeRepl() = default;

bool SchemeRepl::isReady() const {
    return impl_->ready;
}

QString SchemeRepl::startError() const {
    return impl_->startError;
}

bool SchemeRepl::isEnded() const {
    return impl_->ended;
}

ReplReply SchemeRepl::evaluate(const ReplRequest& request, SchemeRunStats* stats) {
    const auto failed = [&request](const QString& code, const QString& message) {
        ReplReply reply;
        reply.id = request.id;
        reply.error = ExtensionError{code, message.left(1024), {}, 0};
        return reply;
    };
    if (impl_->ended) {
        return failed(codes::kTimeout, QStringLiteral("the session ended after a timeout"));
    }
    if (!impl_->ready) {
        return failed(codes::kRuntimeUnavailable, impl_->startError);
    }

    QElapsedTimer timer;
    timer.start();
    const QByteArray source = request.source.toUtf8();
    const int status = zinc_gambit_repl_eval(const_cast<char*>(source.constData()),
                                             static_cast<int>(limits::kMaxReplOutputBytes),
                                             request.timeoutMs);
    if (stats) {
        stats->runMs = timer.elapsed();
        stats->timedOut = status == TimedOut;
    }
    if (status == TimedOut) {
        impl_->ended = true;
        return failed(codes::kTimeout, QStringLiteral("evaluation did not finish within %1 ms")
                                           .arg(request.timeoutMs));
    }

    ReplReply reply;
    reply.id = request.id;
    bool cut = field(Truncated) == QLatin1String("1");
    reply.output = clampUtf8(field(Output), limits::kMaxReplOutputBytes, &cut);
    if (status == Failed) {
        reply.error = ExtensionError{field(Code), field(Message).left(1024), {}, field(Line).toInt()};
    } else if (field(Kind) == QLatin1String("value")) {
        reply.value = clampUtf8(field(Text), limits::kMaxReplValueBytes, &cut);
    }
    reply.truncated = cut;
    return reply;
}

}  // namespace zinc::extensions
