// Gambit implementation of SchemeRuntime.hpp (plan/gambit-scheme.md).
// Linked into zinc-extension-host-gambit only (-DZINC_GAMBIT_HELPER=ON); Biwa stays the default.
//
// FULL ACCESS: Scheme code runs through Gambit's real `eval` in the interaction environment
// (zinc_gambit_runtime.scm) with the user's privileges: files, processes, network, `##` names
// and `import` all work. The helper has no Landlock ruleset (host_main.cpp); it keeps only the
// stdio isolation, the address-space cap and the per-run deadline.
//
// Gambit has one runtime per process. The helper runs one command per process (one-shot) or one
// session per process (--repl), so the runtime is started once, lazily, and never restarted;
// a second SchemeRepl in the same process shares it (and its definitions). The Scheme side is
// src/extensions/gambit/zinc_gambit_runtime.scm; it returns plain string fields and this file
// builds the same JSON the Biwa bootstrap produces. Nothing is written to stdout: Scheme's
// current-output-port is captured into a capped buffer.

#include "extensions/GambitDir.hpp"
#include "extensions/HostSandbox.hpp"
#include "extensions/SchemeRuntime.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QtGlobal>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

#include <cstdint>
#include <string>

#define ___VERSION 409008
extern "C" {
#include "gambit.h"

extern ___mod_or_lnk ZINC_GAMBIT_RUNTIME_LINKER(___global_state);
// c-define'd in zinc_gambit_runtime.scm. Text crosses as UTF-8 (address, length) pairs, never
// as NUL-terminated strings, so NUL characters survive. Status: 0 ok, 1 error, 2 timeout.
int zinc_gambit_run_command(uint64_t source, int sourceLen, uint64_t entry, int entryLen,
                            uint64_t command, int commandLen, int read, int replace,
                            uint64_t selection, int selectionLen, int logLimit, int timeoutMs,
                            uint64_t caps, int capsLen, uint64_t dialog, int dialogLen);
int zinc_gambit_run_init(uint64_t source, int sourceLen, uint64_t path, int pathLen,
                         int outputLimit);
int zinc_gambit_repl_init(int valueLimit);
int zinc_gambit_repl_eval(uint64_t source, int sourceLen, int outputLimit, int timeoutMs);
int zinc_gambit_repl_assist(int kind, uint64_t text, int textLen, int limit);
int zinc_gambit_field_size(int index);
int zinc_gambit_field_copy(uint64_t destination);
}

namespace zinc::extensions {

namespace {

enum Field { Status = 0, Code, Message, Line, Kind, Text, Output, Truncated, Ended };
enum Status { Ok = 0, Failed = 1, TimedOut = 2 };

// Starts Gambit once per process and shuts it down at exit. Calling ___setup directly (not
// ___main) means GAMBOPT, command-line options and ~/.gambini are never read.
struct GambitProcess {
    bool ok = false;
    QString error;
    std::u16string gambitDir;

    GambitProcess() {
        ___setup_params_struct params;
        ___setup_params_reset(&params);
        params.version = ___VERSION;
        params.linker = ZINC_GAMBIT_RUNTIME_LINKER;
        // Gambit's own heap ceiling, well below the address-space cap (RLIMIT_AS), so that
        // exhaustion is Gambit's catchable "Heap overflow" and not a failed allocation in the
        // collector or the reply code. The C++ side, Qt and the copying
        // collector's spare space need room too: the ceiling is half the cap (HostSandbox.hpp).
        // Gambit loads its own library modules (define-library, import, syntax-rules support)
        // from <gambitdir>/lib on first use. Resolution order: GambitDir.hpp. ~~userlib stays
        // Gambit's ambient default (~/.gambit_userlib).
        GambitDirInputs inputs;
        inputs.envDir = qEnvironmentVariable("ZINC_GAMBIT_DIR");
        inputs.appDir = QCoreApplication::applicationDirPath();
        inputs.noBuildFallback = [] {
            const QString v = qEnvironmentVariable("ZINC_GAMBIT_NO_BUILD_FALLBACK");
            return !v.isEmpty() && v != QLatin1String("0");
        }();
#ifdef Q_OS_MACOS
        inputs.macBundleLayout = true;
#endif
#ifdef ZINC_GAMBIT_DEFAULT_DIR
        inputs.buildDefault = QStringLiteral(ZINC_GAMBIT_DEFAULT_DIR);
#endif
        QString dir = resolveGambitDir(inputs);
        if (dir.isEmpty() && inputs.noBuildFallback) {
            // Gambit's own compiled-in default is the build tree's install prefix. Point it at
            // a folder that does not exist, so relocation tests cannot reach the build tree.
            dir = QDir(inputs.appDir).filePath(QStringLiteral("gambit-not-found"));
        }
        if (!dir.isEmpty()) {
            gambitDir = dir.toStdU16String();
            params.gambitdir = reinterpret_cast<___UCS_2STRING>(
                const_cast<char16_t*>(gambitDir.c_str()));
        }
        // ___setup_params_reset leaves module_install_mode uninitialised (only ___main sets it
        // from the runtime options). 1 = ask when a REPL channel exists: a hosted module on the
        // whitelist installs into ~~userlib with `git`; anything else is refused, since eval
        // threads have no REPL channel to ask on.
        params.module_install_mode = 1;
        params.max_heap = heapCeilingBytes(memoryLimitMb());
        const ___SCMOBJ code = ___setup(&params);
        if (code != ___FIX(___NO_ERR)) {
            error = QStringLiteral("Gambit runtime failed to start (code %1)")
                        .arg(static_cast<long long>(code));
            return;
        }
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

// A field as text. The Scheme side writes valid UTF-8 (invalid scalar values already replaced
// by U+FFFD); NUL characters are kept.
QString field(Field index) {
    const int size = zinc_gambit_field_size(index);
    if (size <= 0) {
        return {};
    }
    QByteArray bytes(size, Qt::Uninitialized);
    zinc_gambit_field_copy(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(bytes.data())));
    return QString::fromUtf8(bytes);
}

uint64_t address(const QByteArray& bytes) {
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(bytes.constData()));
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

// Loads the init file (ReplProtocol.hpp, "Init"). Unlimited: no deadline. Gambit's prelude and
// the interaction environment are the ones cells use, so definitions are visible to them.
// The Scheme side must already be started; `repl` initialises the value limit once.
ReplInitReply loadInitFile(const QString& path, SchemeRunStats* stats) {
    const auto failed = [](const QString& message) {
        ReplInitReply reply;
        reply.error = ExtensionError{codes::kInitError, message.left(1024), {}, 0};
        return reply;
    };
    if (qEnvironmentVariable("ZINC_GAMBIT_NO_INIT") == QLatin1String("1")) {
        return {};
    }
    const GambitProcess& process = gambit();
    if (!process.ok) {
        return failed(process.error);
    }
    QFile file(path);
    if (!QFileInfo::exists(path)) {
        return {};
    }
    if (file.size() > limits::kMaxSourceBytes) {
        return failed(QStringLiteral("init file %1 is larger than %2 bytes")
                          .arg(path)
                          .arg(limits::kMaxSourceBytes));
    }
    if (!file.open(QIODevice::ReadOnly)) {
        return failed(QStringLiteral("init file %1 cannot be read: %2")
                          .arg(path, file.errorString()));
    }
    const QByteArray bytes = file.readAll();
    if (bytes.size() > limits::kMaxSourceBytes) {
        return failed(QStringLiteral("init file %1 is larger than %2 bytes")
                          .arg(path)
                          .arg(limits::kMaxSourceBytes));
    }
    const QByteArray pathBytes = path.toUtf8();
    QElapsedTimer timer;
    timer.start();
    const int status = zinc_gambit_run_init(
        address(bytes), static_cast<int>(bytes.size()), address(pathBytes),
        static_cast<int>(pathBytes.size()), static_cast<int>(limits::kMaxReplOutputBytes));
    if (stats) {
        stats->runMs = timer.elapsed();
    }
    ReplInitReply reply;
    bool cut = field(Truncated) == QLatin1String("1");
    reply.output = clampUtf8(field(Output), limits::kMaxReplOutputBytes, &cut);
    reply.truncated = cut;
    if (status != Ok) {
        reply.error = ExtensionError{codes::kInitError, field(Message).left(1024), {},
                                     field(Line).toInt()};
        if (field(Ended) == QLatin1String("1")) {
            reply.error->message = reply.error->message.left(900)
                + QStringLiteral("\nout of memory: the session has ended and its definitions were lost");
        }
    }
    return reply;
}

// {button, values} as "button;id|s|hex;id|b|1": text values hex-encoded, so no character of a
// value can be mistaken for a separator. Empty when there is no dialog answer.
QByteArray encodeDialogAnswer(const QJsonObject& answer) {
    if (answer.isEmpty()) {
        return {};
    }
    QStringList records{answer.value(QStringLiteral("button")).toString()};
    const QJsonObject values = answer.value(QStringLiteral("values")).toObject();
    for (auto it = values.begin(); it != values.end(); ++it) {
        records.append(it.value().isBool()
                           ? QStringLiteral("%1|b|%2").arg(it.key(), it.value().toBool() ? QStringLiteral("1") : QStringLiteral("0"))
                           : QStringLiteral("%1|s|%2").arg(it.key(), QString::fromLatin1(it.value().toString().toUtf8().toHex())));
    }
    return records.join(QLatin1Char(';')).toUtf8();
}

// Application API bridge state (see zinc_host_api_* at the end of the file). The Scheme side holds
// a mutex around each exchange, so one call is in flight and this state has a single user.
HostApiHooks g_apiHooks;
quint64 g_apiId = 0;
QByteArray g_apiStage;  // method bytes then parameter bytes, written by Scheme before send
QByteArray g_apiReply;  // `{"ok":..,"result"|"error":..}` of the last reply, UTF-8

}  // namespace

void setHostApiHooks(const HostApiHooks& hooks) {
    g_apiHooks = hooks;
}

int SchemeRepl::applicationApi() {
    return g_apiHooks.complete() ? limits::kReplApiVersion : 0;
}

QString schemeRuntimeStartError() {
    const GambitProcess& process = gambit();
    return process.ok ? QString() : process.error;
}

ReplInitReply runSchemeInit(const QString& path, SchemeRunStats* stats) {
    return loadInitFile(path, stats);
}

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
    const QByteArray caps = request.capabilities.join(QLatin1Char(' ')).toUtf8();
    const QByteArray dialog = encodeDialogAnswer(request.input.value(QStringLiteral("dialog")).toObject());
    const int status = zinc_gambit_run_command(
        address(source), static_cast<int>(source.size()), address(entry),
        static_cast<int>(entry.size()), address(command), static_cast<int>(command.size()),
        request.capabilities.contains(kCapSelectionRead) ? 1 : 0,
        request.capabilities.contains(kCapSelectionReplace) ? 1 : 0, address(selection),
        static_cast<int>(selection.size()), static_cast<int>(limits::kMaxLogBytes),
        request.timeoutMs, address(caps), static_cast<int>(caps.size()), address(dialog),
        static_cast<int>(dialog.size()));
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
    // A declarative UI result arrives as the JSON text of its wire object (kind "wire").
    QJsonObject resultObject{{QStringLiteral("kind"), field(Kind)}, {QStringLiteral("text"), field(Text)}};
    if (field(Kind) == QLatin1String("wire")) {
        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(field(Text).toUtf8(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            return errorReply(codes::kInvalidResult, QStringLiteral("the command returned malformed UI data"),
                              request.entry, 0, log);
        }
        resultObject = doc.object();
    }
    QJsonObject reply{
        {QStringLiteral("protocol"), kProtocolVersion},
        {QStringLiteral("ok"), true},
        {QStringLiteral("result"), resultObject},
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

ReplInitReply SchemeRepl::init(const ReplInitRequest& request, SchemeRunStats* stats) {
    if (!impl_->ready) {
        ReplInitReply reply;
        reply.id = request.id;
        reply.error = ExtensionError{codes::kRuntimeUnavailable, impl_->startError, {}, 0};
        return reply;
    }
    ReplInitReply reply = loadInitFile(request.path, stats);
    reply.id = request.id;
    if (reply.error && field(Ended) == QLatin1String("1")) {
        impl_->ended = true;
    }
    return reply;
}

QStringList SchemeRepl::assistOps() {
    return {kAssistOpComplete, kAssistOpHover};
}

ReplAssistReply SchemeRepl::assist(const ReplAssistRequest& request) {
    ReplAssistReply reply;
    reply.kind = request.kind;
    reply.wire.id = request.id;
    const auto failed = [&reply](const QString& code, const QString& message) {
        reply.error = ExtensionError{code, message.left(256), {}, 0};
        return reply;
    };
    if (impl_->ended || !impl_->ready) {
        return failed(codes::kRuntimeUnavailable, QStringLiteral("the session is not available"));
    }
    if (!isValidOffset(request.source, request.cursor)) {
        return failed(codes::kBadRequest, QStringLiteral("cursor is not a valid offset"));
    }
    const TokenRange token = identifierAt(request.source, request.cursor, TokenSyntax::Scheme);
    const bool complete = request.kind == AssistKind::Complete;
    const QString text = complete ? request.source.mid(token.start, request.cursor - token.start)
                                  : request.source.mid(token.start, token.end - token.start);
    if (!complete && text.isEmpty()) {
        return reply;
    }
    const QByteArray bytes = text.toUtf8();
    const int status = zinc_gambit_repl_assist(complete ? 0 : 1, address(bytes),
                                               static_cast<int>(bytes.size()), limits::kMaxLiveNames);
    if (status != Ok) {
        return failed(codes::kSchemeError, field(Message));
    }
    const QStringList lines = field(Text).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    if (complete) {
        QJsonArray items;
        for (const QString& line : lines) {
            const QStringList parts = line.split(QLatin1Char('\t'));
            if (parts.size() == 2 && !parts[0].isEmpty()) {
                items.append(QJsonObject{{QStringLiteral("label"), parts[0]},
                                         {QStringLiteral("detail"), parts[1]}});
            }
        }
        reply.wire.items = items;
    } else if (!lines.isEmpty()) {
        const QStringList parts = lines.first().split(QLatin1Char('\t'));
        if (parts.size() == 2) {
            reply.wire.contents =
                QStringLiteral("%1: defined in this session (%2)").arg(parts[0], parts[1]);
        }
    }
    return reply;
}

ReplReply SchemeRepl::evaluate(const ReplRequest& request, SchemeRunStats* stats) {
    const auto failed = [&request](const QString& code, const QString& message) {
        ReplReply reply;
        reply.id = request.id;
        reply.error = ExtensionError{code, message.left(1024), {}, 0};
        return reply;
    };
    if (impl_->ended) {
        return failed(codes::kTimeout, QStringLiteral("the session has ended"));
    }
    if (!impl_->ready) {
        return failed(codes::kRuntimeUnavailable, impl_->startError);
    }

    QElapsedTimer timer;
    timer.start();
    const QByteArray source = request.source.toUtf8();
    const int status = zinc_gambit_repl_eval(address(source), static_cast<int>(source.size()),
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
        QString message = field(Message);
        if (field(Ended) == QLatin1String("1")) {
            // The heap is (nearly) full: a session that goes on would fail again and again, and
            // its definitions may be what fills it. The helper exits after this reply.
            impl_->ended = true;
            message = message.left(900)
                      + QStringLiteral("\nout of memory: the session has ended and its definitions were lost");
        }
        reply.error = ExtensionError{field(Code), message.left(1024), {}, field(Line).toInt()};
    } else if (field(Kind) == QLatin1String("value")) {
        reply.value = clampUtf8(field(Text), limits::kMaxReplValueBytes, &cut);
    }
    reply.truncated = cut;
    return reply;
}

}  // namespace zinc::extensions

// ---- Application API bridge: the C side of the Scheme wrappers (zinc_gambit_runtime.scm) ----------
// Called from the evaluation's Scheme thread through c-lambdas; the frames use the host's private
// channels (HostApiHooks), never Scheme ports or the descriptors Scheme code could name.
extern "C" {

int zinc_host_api_available(void) {
    return zinc::extensions::g_apiHooks.complete() ? 1 : 0;
}

// Room for `size` bytes the Scheme side then copies into; returns the buffer's address.
uint64_t zinc_host_api_stage(int size) {
    zinc::extensions::g_apiStage.resize(size > 0 ? size : 1);
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(zinc::extensions::g_apiStage.data()));
}

// 0 sent, 1 channel failure, 2 the parameters are not a JSON object, 3 over the frame limit.
int zinc_host_api_send(int methodLen, int paramsLen) {
    using namespace zinc::extensions;
    if (!g_apiHooks.complete()) {
        return 1;
    }
    const QString method = QString::fromUtf8(g_apiStage.constData(), methodLen);
    QJsonParseError parseError;
    const QJsonDocument params = QJsonDocument::fromJson(
        QByteArray::fromRawData(g_apiStage.constData() + methodLen, paramsLen), &parseError);
    if (parseError.error != QJsonParseError::NoError || !params.isObject()) {
        return 2;
    }
    const QByteArray payload = serializeReplApiRequest(ReplApiRequest{++g_apiId, method, params.object()});
    if (payload.size() > limits::kMaxReplApiFrameBytes) {
        return 3;
    }
    return g_apiHooks.send(payload) ? 0 : 1;
}

// 1 a reply for the outstanding call is stored (see reply_size/address), 0 not yet, -1 closed or broken.
int zinc_host_api_wait(int timeoutMs) {
    using namespace zinc::extensions;
    if (!g_apiHooks.complete()) {
        return -1;
    }
    const int ready = g_apiHooks.wait(timeoutMs);
    if (ready <= 0) {
        return ready;
    }
    QByteArray payload;
    if (!g_apiHooks.receive(&payload)) {
        return -1;
    }
    const auto parsed = parseReplApiReply(payload);
    if (parsed.is_err()) {
        return -1;  // a broken peer: the evaluation fails and the session ends with its reply
    }
    const ReplApiReply reply = parsed.unwrap();
    if (reply.apiId != g_apiId) {
        return 0;  // an answer to an earlier call: nobody waits for it
    }
    QJsonObject body{{QStringLiteral("ok"), reply.ok}};
    body.insert(reply.ok ? QStringLiteral("result") : QStringLiteral("error"),
                reply.ok ? reply.result : reply.error);
    g_apiReply = QJsonDocument(body).toJson(QJsonDocument::Compact);
    return 1;
}

int zinc_host_api_reply_size(void) {
    return static_cast<int>(zinc::extensions::g_apiReply.size());
}

uint64_t zinc_host_api_reply_address(void) {
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(zinc::extensions::g_apiReply.constData()));
}

}  // extern "C"
