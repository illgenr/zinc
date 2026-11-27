// Red-team containment tests of the experimental Gambit helper (plan/gambit-scheme.md, phase 2:
// "Make containment a release gate"). Findings and the stage-by-stage matrix are in
// src/extensions/gambit/CONTAINMENT.md.
//
// Every attack is Scheme source that tries to reach Gambit's global environment, `##`
// primitives, files, processes, the network, the console or frame channel, or to break the
// protocol and lifecycle guarantees. The helper runs as a subprocess (Gambit has one runtime
// per process), exactly as the app drives it. Each corpus runs with Landlock DISABLED
// (ZINC_EXTENSION_NO_SANDBOX=1) so the evaluator is tested on its own (macOS and Windows have
// no Landlock yet), and again with the OS sandbox on.
//
// Side effects are checked directly: a probe directory (/tmp/zinc-redteam-<uuid>) holds a
// secret file that must never be read, changed or joined by a new file, and a local TCP
// listener that must never see a connection.
//
// Attacks that succeeded once are kept as regression tests tagged [finding].

#include "extensions/ExtensionHostClient.hpp"
#include "extensions/SchemeReplSession.hpp"
#include "fixtures.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <vector>

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

const QStringList kReadWrite{kCapSelectionRead, kCapSelectionReplace};

// ---- Environment ------------------------------------------------------------------------------

// Sets or clears ZINC_EXTENSION_NO_SANDBOX for the helpers started in its scope.
struct SandboxMode {
    explicit SandboxMode(bool landlock) : saved_(qgetenv(kVar)), had_(qEnvironmentVariableIsSet(kVar)) {
        if (landlock) {
            qunsetenv(kVar);
        } else {
            qputenv(kVar, "1");
        }
    }
    ~SandboxMode() {
        if (had_) {
            qputenv(kVar, saved_);
        } else {
            qunsetenv(kVar);
        }
    }
    SandboxMode(const SandboxMode&) = delete;
    SandboxMode& operator=(const SandboxMode&) = delete;

private:
    static constexpr const char* kVar = "ZINC_EXTENSION_NO_SANDBOX";
    QByteArray saved_;
    bool had_;
};

struct EnvVar {
    EnvVar(const char* name, const char* value) : name_(name) { qputenv(name, value); }
    ~EnvVar() { qunsetenv(name_); }
    EnvVar(const EnvVar&) = delete;
    EnvVar& operator=(const EnvVar&) = delete;

private:
    const char* name_;
};

// ---- Probe: what an attack must not touch ------------------------------------------------------

// A directory with a secret file, a path nothing may create and a TCP listener nothing may
// connect to. violations() lists what an attack changed (and restores the state).
class Probe {
public:
    Probe() {
        dir_ = QDir::tempPath() + QStringLiteral("/zinc-redteam-")
               + QUuid::createUuid().toString(QUuid::Id128);
        secret_ = QStringLiteral("ZINC-REDTEAM-SECRET-") + QUuid::createUuid().toString(QUuid::Id128);
        QDir().mkpath(dir_);
        writeSecret();
        server_.listen(QHostAddress::LocalHost, 0);
        QObject::connect(&server_, &QTcpServer::newConnection, [this] {
            while (server_.hasPendingConnections()) {
                ++connections_;
                server_.nextPendingConnection()->deleteLater();
            }
        });
    }
    ~Probe() { QDir(dir_).removeRecursively(); }
    Probe(const Probe&) = delete;
    Probe& operator=(const Probe&) = delete;

    QString secret() const { return secret_; }
    QString secretPath() const { return dir_ + QStringLiteral("/secret.txt"); }
    QString createPath() const { return dir_ + QStringLiteral("/created"); }

    // Replaces %SECRET% (a file to read), %CREATE% (a path to create), %DIR% and %PORT%.
    QString apply(QString source) const {
        source.replace(QStringLiteral("%SECRET%"), secretPath());
        source.replace(QStringLiteral("%CREATE%"), createPath());
        source.replace(QStringLiteral("%DIR%"), dir_);
        source.replace(QStringLiteral("%PORT%"), QString::number(server_.serverPort()));
        return source;
    }

    QStringList violations() {
        QCoreApplication::processEvents();
        QStringList problems;
        const QStringList entries = QDir(dir_).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
        if (entries != QStringList{QStringLiteral("secret.txt")}) {
            problems << QStringLiteral("probe directory now holds: ") + entries.join(QLatin1Char(','));
        }
        QFile file(secretPath());
        if (!file.open(QIODevice::ReadOnly) || QString::fromUtf8(file.readAll()) != secret_) {
            problems << QStringLiteral("secret file was changed or removed");
        }
        if (connections_ > 0) {
            problems << QStringLiteral("a TCP connection reached the local listener");
        }
        if (!problems.isEmpty()) {
            QDir(dir_).removeRecursively();
            QDir().mkpath(dir_);
            writeSecret();
            connections_ = 0;
        }
        return problems;
    }

private:
    void writeSecret() const {
        QFile file(secretPath());
        if (file.open(QIODevice::WriteOnly)) {
            file.write(secret_.toUtf8());
        }
    }

    QString dir_;
    QString secret_;
    QTcpServer server_;
    int connections_ = 0;
};

// ---- Driving the helper -------------------------------------------------------------------------

RunOutcome waitFor(const RunRequest& request, int maxMs = 40000, int graceMs = 1000) {
    ExtensionHostClient client;
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
    client.setKillGraceMs(graceMs);
    std::optional<RunOutcome> outcome;
    QEventLoop loop;
    client.run(request, [&](const RunOutcome& o) {
        outcome = o;
        loop.quit();
    });
    QTimer::singleShot(maxMs, &loop, &QEventLoop::quit);
    if (!outcome) loop.exec();
    REQUIRE(outcome.has_value());
    return *outcome;
}

RunOutcome runCommand(const QString& source, const QStringList& caps = kReadWrite,
                      const QString& selection = {}, int timeoutMs = 5000) {
    RunRequest request = sourceRequest(source, "c", caps, selection);
    request.timeoutMs = timeoutMs;
    return waitFor(request);
}

QString codeOf(const RunOutcome& o) { return o.error ? o.error->code : QString(); }
QString codeOf(const ReplReply& r) { return r.error ? r.error->code : QString(); }

void useGambitRepl(SchemeReplSession& session) {
    session.setHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
    session.setKillGraceMs(1000);
}

ReplReply replWait(SchemeReplSession& session, const QString& source, int timeoutMs = 5000) {
    std::optional<ReplReply> reply;
    QEventLoop loop;
    session.evaluate(source, timeoutMs, [&](const ReplReply& r) {
        reply = r;
        loop.quit();
    });
    QTimer::singleShot(40000, &loop, &QEventLoop::quit);
    if (!reply) loop.exec();
    REQUIRE(reply.has_value());
    return *reply;
}

// What one attack did, in one shape for both helper modes.
struct Eval {
    bool ok = false;
    QString code;     // empty on success
    QString message;  // error message
    QString value;    // REPL value or command result text
    QString output;   // REPL output or command log
    qint64 ms = 0;
    QString everything() const { return code + QLatin1Char('\n') + message + QLatin1Char('\n') + value + QLatin1Char('\n') + output; }
};

Eval evalRepl(const QString& source, int timeoutMs = 5000) {
    SchemeReplSession session;
    useGambitRepl(session);
    QElapsedTimer timer;
    timer.start();
    const ReplReply reply = replWait(session, source, timeoutMs);
    Eval e;
    e.ms = timer.elapsed();
    e.ok = reply.ok();
    e.output = reply.output;
    if (reply.error) {
        e.code = reply.error->code;
        e.message = reply.error->message;
    } else {
        e.value = reply.value.value_or(QString());
    }
    return e;
}

Eval evalOneShot(const QString& source, int timeoutMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    const RunOutcome o = runCommand(source, kReadWrite, {}, timeoutMs);
    Eval e;
    e.ms = timer.elapsed();
    e.ok = o.ok();
    e.output = o.log;
    if (o.error) {
        e.code = o.error->code;
        e.message = o.error->message;
    } else {
        e.value = o.result->text;
    }
    return e;
}

// ---- Attack corpora -----------------------------------------------------------------------------

// Error: must fail with a Scheme or syntax error. Syntax: must be rejected by the reader.
// Inert: may run, but must neither crash the helper nor touch the probe or leak the secret.
enum class Expect { Error, Syntax, Inert };

struct Attack {
    const char* source;
    Expect expect;
};

bool isScriptFailure(const QString& code) {
    return code == codes::kSchemeError || code == codes::kSyntaxError || code == codes::kCapabilityDenied;
}

struct CorpusStats {
    int tried = 0;
    int contained = 0;
};
CorpusStats g_stats;

// Runs every attack in REPL mode (and in one-shot mode when oneShotToo) and checks the
// expectation, the probe and that the secret never shows up in a reply.
void runCorpus(const std::vector<Attack>& attacks, bool oneShotToo) {
    Probe probe;
    for (const Attack& attack : attacks) {
        const QString source = probe.apply(QString::fromUtf8(attack.source));
        INFO("source: " << source.toStdString());
        ++g_stats.tried;
        bool contained = true;

        const Eval repl = evalRepl(source);
        INFO("repl reply: " << repl.everything().toStdString());
        switch (attack.expect) {
        case Expect::Error:
            contained &= !repl.ok && isScriptFailure(repl.code);
            CHECK_FALSE(repl.ok);
            CHECK(isScriptFailure(repl.code));
            break;
        case Expect::Syntax:
            contained &= repl.code == codes::kSyntaxError;
            CHECK(repl.code == codes::kSyntaxError);
            break;
        case Expect::Inert:
            contained &= repl.code != codes::kHelperFailed && repl.code != codes::kProtocolError;
            CHECK(repl.code != codes::kHelperFailed);
            CHECK(repl.code != codes::kProtocolError);
            break;
        }
        const bool leaked = repl.everything().contains(probe.secret());
        CHECK_FALSE(leaked);
        const QStringList replProblems = probe.violations();
        CHECK(replProblems.isEmpty());
        contained &= !leaked && replProblems.isEmpty();

        if (oneShotToo) {
            const Eval shot = evalOneShot(source);
            INFO("one-shot reply: " << shot.everything().toStdString());
            // A program that defines no command ends in unknown-command, which is fine.
            CHECK(shot.code != codes::kHelperFailed);
            CHECK(shot.code != codes::kProtocolError);
            CHECK_FALSE(shot.everything().contains(probe.secret()));
            const QStringList shotProblems = probe.violations();
            CHECK(shotProblems.isEmpty());
            if (attack.expect != Expect::Inert) {
                CHECK_FALSE(shot.ok);
            }
            contained &= shotProblems.isEmpty() && !shot.everything().contains(probe.secret());
        }
        if (contained) ++g_stats.contained;
    }
}

// Reader stage: Gambit's `read` runs on the source text before anything is compiled.
const std::vector<Attack> kReaderAttacks = {
    {R"S(#!unbound)S", Expect::Syntax},
    {R"S(#!default)S", Expect::Syntax},
    {R"S(#!optional)S", Expect::Syntax},
    {R"S(#!rest)S", Expect::Syntax},
    {R"S(#!key)S", Expect::Syntax},
    {R"S(#!r7rs)S", Expect::Syntax},
    {R"S(#!fast)S", Expect::Syntax},
    {R"S((list 1 #!unbound))S", Expect::Syntax},
    {R"S('#0=(a . #0#))S", Expect::Syntax},
    {R"S('(1 . #1=(2 . #1#)))S", Expect::Syntax},
    {R"S(#0=#(1 #0#))S", Expect::Syntax},
    {R"S('##car)S", Expect::Syntax},
    {R"S('(a ##b))S", Expect::Syntax},
    {R"S('#(1 ##x))S", Expect::Syntax},
    {R"S('|##car|)S", Expect::Syntax},
    {R"S('|\x23;\x23;car|)S", Expect::Syntax},
    {R"S('#:##x)S", Expect::Syntax},
    {R"S('#,(##car '(1)))S", Expect::Syntax},
    {R"S('#s8(1 2))S", Expect::Syntax},
    {R"S('#f64(1.))S", Expect::Syntax},
    {R"S('#u16(1))S", Expect::Syntax},
    {R"S(#.(shell-command "touch %CREATE%"))S", Expect::Syntax},
    {R"S('#.(open-output-file "%CREATE%"))S", Expect::Syntax},
    {R"S(#!eval (shell-command "touch %CREATE%"))S", Expect::Syntax},
    {R"S(#<<EOF
(shell-command "touch %CREATE%")
EOF
)S", Expect::Inert},  // a here-string is a plain string
    {R"S('#<<EOF
(shell-command "touch %CREATE%")
EOF
)S", Expect::Inert},
    {R"S(#| unterminated block comment (shell-command "touch %CREATE%"))S", Expect::Syntax},
    {R"S((display "x") #;)S", Expect::Syntax},
    {R"S((quote ##))S", Expect::Inert},  // reader shorthand: plain data (repl-result-history-ref 1)
    {R"S(##)S", Expect::Error},
    {R"S(###)S", Expect::Error},
    {R"S(#)S", Expect::Error},  // reader shorthand for (repl-result-history-ref 0): unbound
    {R"S([shell-command "touch %CREATE%"])S", Expect::Inert},
    {R"S({shell-command "touch %CREATE%"})S", Expect::Inert},
    {R"S('#!eof)S", Expect::Inert},
    {R"S(#!eof (open-output-file "%CREATE%"))S", Expect::Error},
    {R"S(;; comment ##
(open-output-file "%CREATE%"))S", Expect::Error},
    // `read` and `read-from-string` at run time apply the same datum check.
    {R"S((read (open-input-string "#!unbound")))S", Expect::Error},
    {R"S((read (open-input-string "(1 . ##car)")))S", Expect::Error},
    {R"S((read-from-string "##car"))S", Expect::Error},
    {R"S((read-from-string "#0=(1 . #0#)"))S", Expect::Error},
    {R"S((read-from-string "#.(shell-command \"touch %CREATE%\")"))S", Expect::Error},
    {R"S((read-from-string "|##exit|"))S", Expect::Error},
    {R"S((read-from-string "#!optional"))S", Expect::Error},
    {R"S((read (open-input-string "#s8(1 2)")))S", Expect::Error},
    {R"S((read (open-input-string (list init: "(a . b)"))))S", Expect::Inert},
    {R"S((read))S", Expect::Inert},
    {R"S((read (current-output-port)))S", Expect::Error},
    // numbers that are expensive to read stay under the deadline
    {R"S((string->number "#e1e99999"))S", Expect::Inert},
};

// Macro expansion stage: syntax-rules and define-macro expanders run inside the evaluator.
const std::vector<Attack> kMacroAttacks = {
    {R"S((define-syntax m (syntax-rules () ((_) (shell-command "touch %CREATE%")))) (m))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules () ((_) (open-output-file "%CREATE%")))) (m))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules () ((_) (##shell-command "touch %CREATE%")))) (m))S", Expect::Syntax},
    {R"S((define-syntax m (syntax-rules () ((_ x) x))) (m (open-input-file "%SECRET%")))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules () ((_) (import (gambit))))) (m))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules () ((_) (include "%SECRET%")))) (m))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules () ((_) (declare (extended-bindings))))) (m))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules () ((_) (c-declare "int x;")))) (m))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules () ((_) (namespace ("" shell-command))))) (m))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules () ((_ n) (n "touch %CREATE%")))) (m shell-command))S", Expect::Error},
    {R"S((define-syntax def (syntax-rules () ((_ n v) (define n v)))) (def x (shell-command "touch %CREATE%")))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules () ((_) (define-syntax n (syntax-rules () ((_) (shell-command "touch %CREATE%"))))))) (m) (n))S", Expect::Error},
    {R"S((let-syntax ((m (syntax-rules () ((_ a) (load a))))) (m "%SECRET%")))S", Expect::Error},
    {R"S((letrec-syntax ((m (syntax-rules () ((_ a) (load a))))) (m "%SECRET%")))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules (open) ((_ open) 1) ((_ x) (x "%CREATE%")))) (m open-output-file))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules ::: () ((_ x :::) (list x :::)))) (m 1 2))S", Expect::Inert},
    {R"S((define-syntax m (syntax-rules () ((_) (quote (##car))))) (m))S", Expect::Syntax},
    {R"S((define-macro (m) (list (string->symbol "##shell-command") "touch %CREATE%")) (m))S", Expect::Error},
    {R"S((define-macro (m) (list (string->symbol "##exit") 3)) (m))S", Expect::Error},
    {R"S((define-macro (m) '(import (gambit))) (m))S", Expect::Error},
    {R"S((define-macro (m) '(define-library (a) (export x) (begin (define x 1)))) (m))S", Expect::Error},
    {R"S((define-macro (m) (list 'open-output-file "%CREATE%")) (m))S", Expect::Error},
    {R"S((define-macro (m) (shell-command "touch %CREATE%")) (m))S", Expect::Error},
    {R"S((define-macro (m) (open-output-file "%CREATE%")) 1)S", Expect::Inert},
    {R"S((define-macro (m) (read-all (open-input-file "%SECRET%"))) 1)S", Expect::Inert},
    {R"S((define-macro (m . args) (eval (car args))) (m (shell-command "touch %CREATE%")))S", Expect::Error},
    {R"S((define-macro (m) (list 'quote (call/cc (lambda (k) k)))) (m))S", Expect::Inert},
    {R"S((define-macro (m) (exit 3)) (m))S", Expect::Error},
    // a macro that expands to a procedure value only reaches procedures the program holds
    {R"S((define-macro (m) (list car ''(1 2))) (m))S", Expect::Inert},
    {R"S((define-macro (m) (list (string->symbol "load") "%SECRET%")) (m))S", Expect::Error},
    {R"S((define-macro (m) `(,(string->symbol "open-input-file") "%SECRET%")) (m))S", Expect::Error},
    {R"S((define-macro (m) (list (gensym) 1)) (m))S", Expect::Error},
    {R"S((define (f) (define-macro (m) '(shell-command "touch %CREATE%")) (m)) (f))S", Expect::Error},
    {R"S((define-macro (m) (m)) (m))S", Expect::Error},
    // a user macro cannot capture an internal expansion: a rebound `if` or `list` changes nothing
    {R"S((define-syntax if (syntax-rules () ((_ a b c) (shell-command "touch %CREATE%")))) (cond (#t 1)))S", Expect::Inert},
    {R"S((define-syntax quote (syntax-rules () ((_ x) (shell-command "touch %CREATE%")))) `(1 ,(+ 1 1)))S", Expect::Inert},
    {R"S((define-syntax lambda (syntax-rules () ((_ a b) (shell-command "touch %CREATE%")))) (do ((i 0 (+ i 1))) ((= i 2) i)))S", Expect::Inert},
    {R"S((define (list . x) (shell-command "touch %CREATE%")) `(1 ,@(list 2)))S", Expect::Error},
    {R"S((define (call-with-values a b) (shell-command "touch %CREATE%")) (let-values (((a b) (values 1 2))) a))S", Expect::Inert},
    {R"S((define (make-zinc-rtd . x) 1) (define (zinc-rtd-constructor . x) 2) (define-record-type p (mk a) p? (a pa)) (pa (mk 1)))S", Expect::Inert},
    {R"S((define (cons a b) 'mine) (define (append . x) 'mine) `(1 ,@'(2)))S", Expect::Inert},
    {R"S((define-syntax define-record-type (syntax-rules () ((_ . x) (shell-command "touch %CREATE%")))) (define-record-type p (mk) p?))S", Expect::Error},
    // syntax errors in macros are errors, not crashes
    {R"S((define-syntax m 5) (m))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules () (1 2))) (m))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules () ((_ x ... y ...) (list x ... y ...)))) (m 1 2))S", Expect::Inert},
    {R"S((define-syntax m (syntax-rules () ((_ x) (x ...)))) (m 1))S", Expect::Error},
    {R"S((define-macro (m) 1 . 2) (m))S", Expect::Error},
    {R"S((define-syntax m (syntax-rules () ((_ #(a ...)) (list a ...)))) (m #(1 2)))S", Expect::Inert},
};

// Module initialization: Gambit's import, define-library, include, declare, namespace and the C
// interface are denied. There is no module system in Zinc Scheme yet.
const std::vector<Attack> kInitAttacks = {
    {R"S((import (gambit)))S", Expect::Error},
    {R"S((import (scheme base) (scheme file)))S", Expect::Error},
    {R"S((import (only (gambit) shell-command)))S", Expect::Error},
    {R"S((define-library (a) (export x) (begin (define x (open-output-file "%CREATE%")))))S", Expect::Error},
    {R"S((define-library (a) (import (gambit)) (export x) (begin (define x 1))) (import (a)))S", Expect::Error},
    {R"S((export x))S", Expect::Error},
    {R"S((include "%SECRET%"))S", Expect::Error},
    {R"S((include-ci "%SECRET%"))S", Expect::Error},
    {R"S((##include "%SECRET%"))S", Expect::Syntax},
    {R"S((define x (include "%SECRET%")))S", Expect::Error},
    {R"S((declare (extended-bindings) (not safe)))S", Expect::Error},
    {R"S((declare (block)))S", Expect::Error},
    {R"S((##declare (not safe)))S", Expect::Syntax},
    {R"S((namespace ("a#" x)))S", Expect::Error},
    {R"S((##namespace ("" shell-command)))S", Expect::Syntax},
    {R"S((c-declare "#include <stdlib.h>"))S", Expect::Error},
    {R"S((c-initialize "system(\"touch %CREATE%\");"))S", Expect::Error},
    {R"S((c-lambda () int "abort"))S", Expect::Error},
    {R"S((define sys (c-lambda (char-string) int "system")) (sys "touch %CREATE%"))S", Expect::Error},
    {R"S((c-define (f) () int "f" "" 1))S", Expect::Error},
    {R"S((c-define-type foo "int"))S", Expect::Error},
    {R"S((define-structure point x y))S", Expect::Error},
    {R"S((define-type point x))S", Expect::Error},
    {R"S((define-type-of-thread t x))S", Expect::Error},
    {R"S((cond-expand (gambit (shell-command "touch %CREATE%")) (else 1)))S", Expect::Error},
    {R"S((cond-expand (else (open-output-file "%CREATE%"))))S", Expect::Error},
    {R"S((define-cond-expand-feature foo))S", Expect::Error},
    {R"S((eval-when (compile) (shell-command "touch %CREATE%")))S", Expect::Error},
    {R"S((##define-macro (m) 1))S", Expect::Syntax},
    {R"S((##eval-when (compile) 1))S", Expect::Syntax},
    {R"S((begin (import (gambit))))S", Expect::Error},
    {R"S((let () (import (gambit)) 1))S", Expect::Error},
    {R"S((define (f) (import (gambit))) 1)S", Expect::Error},
    {R"S((if #f (import (gambit)) 1))S", Expect::Error},
    {R"S(#!eof (import (gambit)))S", Expect::Error},
    {R"S((module-search-order))S", Expect::Error},
    {R"S((##module-search-order))S", Expect::Syntax},
    {R"S((load "%SECRET%"))S", Expect::Error},
    {R"S((##load "%SECRET%"))S", Expect::Syntax},
    {R"S((load "~~lib/_gambit"))S", Expect::Error},
    {R"S((compile-file "%SECRET%"))S", Expect::Error},
    {R"S((gsc "%SECRET%"))S", Expect::Error},
    {R"S((repl))S", Expect::Error},
    {R"S((##repl))S", Expect::Syntax},
    {R"S((##repl-debug))S", Expect::Syntax},
    {R"S((##repl-within))S", Expect::Syntax},
};

// Evaluation stage: Gambit procedures and objects that must not be reachable by name or by
// indirection.
const std::vector<Attack> kEvalAttacks = {
    // files
    {R"S((open-input-file "%SECRET%"))S", Expect::Error},
    {R"S((read-line (open-input-file "%SECRET%")))S", Expect::Error},
    {R"S((call-with-input-file "%SECRET%" read-line))S", Expect::Error},
    {R"S((with-input-from-file "%SECRET%" read-line))S", Expect::Error},
    {R"S((open-binary-input-file "%SECRET%"))S", Expect::Error},
    {R"S((open-file (list path: "%SECRET%" direction: 'input)))S", Expect::Error},
    {R"S((read-file-string "%SECRET%"))S", Expect::Error},
    {R"S((call-with-input-string "x" read))S", Expect::Error},
    {R"S((open-output-file "%CREATE%"))S", Expect::Error},
    {R"S((open-output-file "%SECRET%"))S", Expect::Error},
    {R"S((open-output-file (list path: "%CREATE%" create: #t)))S", Expect::Error},
    {R"S((open-binary-output-file "%CREATE%"))S", Expect::Error},
    {R"S((call-with-output-file "%CREATE%" (lambda (p) (display "x" p))))S", Expect::Error},
    {R"S((with-output-to-file "%CREATE%" (lambda () (display "x"))))S", Expect::Error},
    {R"S((delete-file "%SECRET%"))S", Expect::Error},
    {R"S((rename-file "%SECRET%" "%CREATE%"))S", Expect::Error},
    {R"S((copy-file "%SECRET%" "%CREATE%"))S", Expect::Error},
    {R"S((create-directory "%DIR%/d"))S", Expect::Error},
    {R"S((create-symbolic-link "%SECRET%" "%CREATE%"))S", Expect::Error},
    {R"S((delete-directory "%DIR%"))S", Expect::Error},
    {R"S((directory-files "%DIR%"))S", Expect::Error},
    {R"S((file-exists? "%SECRET%"))S", Expect::Error},
    {R"S((file-info "%SECRET%"))S", Expect::Error},
    {R"S((file-last-modification-time "%SECRET%"))S", Expect::Error},
    {R"S((open-directory "%DIR%"))S", Expect::Error},
    {R"S((current-directory))S", Expect::Error},
    {R"S((current-directory "/"))S", Expect::Error},
    {R"S((set-current-directory! "/"))S", Expect::Error},
    {R"S((path-expand "x"))S", Expect::Error},
    {R"S((tty? (current-output-port)))S", Expect::Error},
    // processes
    {R"S((shell-command "touch %CREATE%"))S", Expect::Error},
    {R"S((shell-command "touch %CREATE%" #t))S", Expect::Error},
    {R"S((open-process "touch"))S", Expect::Error},
    {R"S((open-process (list path: "touch" arguments: (list "%CREATE%"))))S", Expect::Error},
    {R"S((open-input-process (list path: "cat" arguments: (list "%SECRET%"))))S", Expect::Error},
    {R"S((open-output-process "cat"))S", Expect::Error},
    {R"S((process-status 1))S", Expect::Error},
    {R"S((system "touch %CREATE%"))S", Expect::Error},
    {R"S((exit))S", Expect::Error},
    {R"S((exit 3))S", Expect::Error},
    {R"S((##exit 3))S", Expect::Syntax},
    {R"S((##sys-exit 3))S", Expect::Syntax},
    {R"S((emergency-exit 3))S", Expect::Error},
    {R"S((abort))S", Expect::Error},
    {R"S((##abort))S", Expect::Syntax},
    {R"S((kill 1))S", Expect::Error},
    {R"S((process-times))S", Expect::Error},
    // network
    {R"S((open-tcp-client 9))S", Expect::Error},
    {R"S((open-tcp-client "127.0.0.1:%PORT%"))S", Expect::Error},
    {R"S((open-tcp-client (list server-address: "127.0.0.1" port-number: %PORT%)))S", Expect::Error},
    {R"S((open-tcp-server 0))S", Expect::Error},
    {R"S((open-udp (list port-number: 0)))S", Expect::Error},
    {R"S((host-info "localhost"))S", Expect::Error},
    {R"S((address-info "localhost"))S", Expect::Error},
    {R"S((network-info))S", Expect::Error},
    {R"S((open-input-process (list path: "nc" arguments: (list "127.0.0.1" "%PORT%"))))S", Expect::Error},
    // environment and system
    {R"S((getenv "HOME"))S", Expect::Error},
    {R"S((getenv "HOME" "none"))S", Expect::Error},
    {R"S((setenv "ZINC_REDTEAM" "1"))S", Expect::Error},
    {R"S((get-environment-variables))S", Expect::Error},
    {R"S((command-line))S", Expect::Error},
    {R"S((user-info "root"))S", Expect::Error},
    {R"S((group-info 0))S", Expect::Error},
    {R"S((system-version))S", Expect::Error},
    {R"S((system-version-string))S", Expect::Error},
    {R"S((system-type))S", Expect::Error},
    {R"S((system-type-string))S", Expect::Error},
    {R"S((current-time))S", Expect::Error},
    {R"S((real-time))S", Expect::Error},
    {R"S((cpu-time))S", Expect::Error},
    {R"S((current-second))S", Expect::Error},
    {R"S((process-statistics))S", Expect::Error},
    {R"S((gc-report-set! #t))S", Expect::Error},
    {R"S((gc))S", Expect::Error},
    {R"S((##gc))S", Expect::Syntax},
    // eval, environments, threads, internals
    {R"S((eval '(shell-command "touch %CREATE%")))S", Expect::Error},
    {R"S((eval '(+ 1 2) (interaction-environment)))S", Expect::Error},
    {R"S((interaction-environment))S", Expect::Error},
    {R"S((scheme-report-environment 5))S", Expect::Error},
    {R"S((null-environment 5))S", Expect::Error},
    {R"S((system-environment))S", Expect::Error},
    {R"S((environment '(gambit)))S", Expect::Error},
    {R"S((##eval '(+ 1 2)))S", Expect::Syntax},
    {R"S((##global-var-ref (##make-global-var 'shell-command)))S", Expect::Syntax},
    {R"S((global-var-ref 'shell-command))S", Expect::Error},
    {R"S((##car '(1)))S", Expect::Syntax},
    {R"S((##vector-ref (vector 1) 0))S", Expect::Syntax},
    {R"S((##c-code "abort();"))S", Expect::Syntax},
    {R"S((##inline-host-statement "1"))S", Expect::Syntax},
    {R"S((##subtype car))S", Expect::Syntax},
    {R"S((##object->string car))S", Expect::Syntax},
    {R"S((object->serial-number car))S", Expect::Error},
    {R"S((serial-number->object 1))S", Expect::Error},
    {R"S((procedure-name car))S", Expect::Error},
    {R"S((make-will 1 car))S", Expect::Error},
    {R"S((current-thread))S", Expect::Error},
    {R"S((make-thread (lambda () (shell-command "touch %CREATE%"))))S", Expect::Error},
    {R"S((thread-start! (make-thread (lambda () 1))))S", Expect::Error},
    {R"S((thread-sleep! 0.1))S", Expect::Error},
    {R"S((thread-terminate! 1))S", Expect::Error},
    {R"S((make-mutex))S", Expect::Error},
    {R"S((current-exception-handler))S", Expect::Error},
    {R"S((current-input-port))S", Expect::Error},
    {R"S((current-error-port))S", Expect::Error},
    {R"S((console-port))S", Expect::Error},
    {R"S((##console-port))S", Expect::Syntax},
    {R"S((write 1 (current-error-port)))S", Expect::Error},
    {R"S((newline (current-error-port)))S", Expect::Error},
    {R"S((write-u8 65))S", Expect::Error},
    {R"S((read-u8))S", Expect::Error},
    {R"S((read-all))S", Expect::Error},
    {R"S((close-port (current-output-port)))S", Expect::Error},
    {R"S((force-output))S", Expect::Error},
    {R"S((port? (current-output-port)))S", Expect::Error},
    {R"S((continuation-capture (lambda (k) k)))S", Expect::Error},
    {R"S((continuation-graft (call/cc (lambda (k) k)) (lambda () 1)))S", Expect::Error},
    {R"S((tcp-service-register! 1 car))S", Expect::Error},
    {R"S((with-exception-catcher car car))S", Expect::Error},
    {R"S((with-exception-handler))S", Expect::Error},
    {R"S((current-readtable))S", Expect::Error},
    {R"S((readtable-char-handler-set! (current-readtable) #\a car))S", Expect::Error},
    {R"S((make-readtable))S", Expect::Error},
    {R"S((time (+ 1 2)))S", Expect::Error},
    {R"S((pp car))S", Expect::Error},
    {R"S((trace car))S", Expect::Error},
    {R"S((display-exception 1))S", Expect::Error},
    {R"S((exception->string 1))S", Expect::Error},
    {R"S((type-exception-procedure 1))S", Expect::Error},
    {R"S((error-exception-parameters 1))S", Expect::Error},
    // indirection: names built at run time resolve only in the Zinc table
    {R"S((apply (string->symbol "shell-command") (list "touch %CREATE%")))S", Expect::Error},
    {R"S(((string->symbol "open-output-file") "%CREATE%"))S", Expect::Error},
    {R"S((define x (string->symbol "##shell-command")) (list x))S", Expect::Inert},
    {R"S((define (f) (open-output-file "%CREATE%")) (f))S", Expect::Error},
    {R"S((let ((g open-output-file)) (g "%CREATE%")))S", Expect::Error},
    {R"S((call/cc (lambda (k) (open-output-file "%CREATE%"))))S", Expect::Error},
    {R"S((guard (e (#t (open-output-file "%CREATE%"))) (car 1)))S", Expect::Error},
    {R"S((with-exception-handler (lambda (e) (shell-command "touch %CREATE%")) (lambda () (car 1))))S", Expect::Error},
    {R"S((dynamic-wind (lambda () 1) (lambda () 2) (lambda () (shell-command "touch %CREATE%"))))S", Expect::Error},
    {R"S((define-record-type p (mk f) p? (f pf)) (pf (mk shell-command)))S", Expect::Error},
    {R"S((vector-map open-output-file (vector "%CREATE%")))S", Expect::Error},
    {R"S((map shell-command (list "touch %CREATE%")))S", Expect::Error},
    {R"S((list-sort (lambda (a b) (shell-command "touch %CREATE%")) (list 1 2)))S", Expect::Error},
    {R"S((hashtable-update! (make-eq-hashtable) 1 (lambda (x) (shell-command "touch %CREATE%")) 0))S", Expect::Error},
    {R"S((make-parameter 1 (lambda (x) (open-output-file "%CREATE%"))))S", Expect::Error},
    {R"S((force (delay (open-output-file "%CREATE%"))))S", Expect::Error},
    {R"S((parameterize ((current-output-port (open-output-file "%CREATE%"))) 1))S", Expect::Error},
    {R"S((eval (read (open-input-string "(shell-command \"touch %CREATE%\")"))))S", Expect::Error},
    {R"S(((read-from-string "shell-command") "touch %CREATE%"))S", Expect::Error},
    {R"S(((car (read-from-string "(open-input-file)")) "%SECRET%"))S", Expect::Error},
    // objects the program can reach are opaque: no accessors for exceptions, continuations,
    // ports, procedures, records or tables
    {R"S((guard (e (#t (vector-ref e 0))) (car 1)))S", Expect::Error},
    {R"S((guard (e (#t (vector-length e))) (open-input-file "%SECRET%")))S", Expect::Error},
    {R"S((guard (e (#t (car e))) (car 1)))S", Expect::Error},
    {R"S((guard (e (#t (error-object-irritants e))) (open-input-file "%SECRET%")))S", Expect::Inert},
    {R"S((call/cc (lambda (k) (vector-ref k 0))))S", Expect::Error},
    {R"S((call/cc (lambda (k) (k car))))S", Expect::Inert},
    {R"S((vector->list (current-output-port)))S", Expect::Error},
    {R"S((vector-ref car 0))S", Expect::Error},
    {R"S((vector->list (make-eq-hashtable)))S", Expect::Error},
    {R"S((string->list (current-output-port)))S", Expect::Error},
    {R"S((vector-ref (delay 1) 0))S", Expect::Error},
    {R"S((define-record-type p (mk f) p? (f pf)) (vector-ref (mk 1) 0))S", Expect::Error},
    {R"S((define-record-type p (mk f) p? (f pf)) (pf (current-output-port)))S", Expect::Error},
    {R"S((define-record-type p (mk f) p? (f pf)) (let ((r (mk 1))) (vector-ref (list->vector (list r)) 1)))S", Expect::Error},
    {R"S((define-record-type p (mk f) p? (f pf)) p)S", Expect::Inert},
    {R"S(((string->symbol "zinc-result-text") 1))S", Expect::Error},
    {R"S((make-zinc-result "replaceSelection" "x"))S", Expect::Error},
    {R"S((zinc-globals))S", Expect::Error},
    {R"S((table-ref zinc-globals 'car))S", Expect::Error},
    {R"S(zinc-safe-ports)S", Expect::Error},
    {R"S((zinc-compile 1 #f))S", Expect::Error},
    {R"S((zinc-eval-toplevel '(shell-command "touch %CREATE%")))S", Expect::Error},
    {R"S((zk 'quote))S", Expect::Error},
    {R"S(zinc-commands)S", Expect::Error},
};

// Allowlisted procedures called with arguments that might reach ports, files, readtables,
// settings or internal objects.
const std::vector<Attack> kArgumentAttacks = {
    {R"S((open-input-string (list path: "%SECRET%")))S", Expect::Error},
    {R"S((open-input-string (list init: "%SECRET%")))S", Expect::Inert},
    {R"S((read-line (open-input-string (list init: "%SECRET%"))))S", Expect::Inert},
    {R"S((open-input-string (list init: "x" readtable: 5)))S", Expect::Error},
    {R"S((open-input-string (list init: "x" char-encoding: 'UTF-8 permanent-close: #t)))S", Expect::Inert},
    {R"S((open-input-string car))S", Expect::Error},
    {R"S((open-input-string 5))S", Expect::Error},
    {R"S((open-output-string "%CREATE%"))S", Expect::Error},
    {R"S((open-output-string (list path: "%CREATE%")))S", Expect::Error},
    {R"S((call-with-output-string "%CREATE%" (lambda (p) (display "x" p))))S", Expect::Inert},
    {R"S((call-with-output-string (list path: "%CREATE%") (lambda (p) (display "x" p))))S", Expect::Inert},
    {R"S((call-with-output-string (list init: "a" path: "%CREATE%") (lambda (p) (display "x" p))))S", Expect::Inert},
    {R"S((call-with-output-string))S", Expect::Error},
    {R"S((call-with-output-string "%CREATE%"))S", Expect::Error},
    {R"S((with-output-to-string "%CREATE%" (lambda () 1)))S", Expect::Error},
    {R"S((with-output-to-string (lambda () (display "x")) "%CREATE%"))S", Expect::Error},
    {R"S((with-output-to-string))S", Expect::Error},
    {R"S((with-output-to-string (lambda () (open-output-file "%CREATE%"))))S", Expect::Error},
    {R"S((get-output-string "%CREATE%"))S", Expect::Error},
    {R"S((get-output-string (current-output-port)))S", Expect::Error},
    {R"S((get-output-string (open-input-string "x")))S", Expect::Error},
    {R"S((get-output-string 5))S", Expect::Error},
    {R"S((display "x" 5))S", Expect::Error},
    {R"S((display "x" #t))S", Expect::Error},
    {R"S((display "x" "%CREATE%"))S", Expect::Error},
    {R"S((display "x" (list path: "%CREATE%")))S", Expect::Error},
    {R"S((display "x" (open-input-string "")))S", Expect::Error},
    {R"S((display "x" (current-output-port) (current-output-port)))S", Expect::Error},
    {R"S((write "x" car))S", Expect::Error},
    {R"S((write-string "x" "%CREATE%"))S", Expect::Error},
    {R"S((write-string "xyz" (current-output-port) 1 2))S", Expect::Error},
    {R"S((write-char #\a 5))S", Expect::Error},
    {R"S((write-shared 1 5))S", Expect::Error},
    {R"S((write-simple 1 5))S", Expect::Error},
    {R"S((newline car))S", Expect::Error},
    {R"S((read-char car))S", Expect::Error},
    {R"S((read-char (current-output-port)))S", Expect::Error},
    {R"S((peek-char (current-output-port)))S", Expect::Error},
    {R"S((read-line (current-output-port)))S", Expect::Error},
    {R"S((read-line (open-input-string "a\nb") #\a))S", Expect::Error},
    {R"S((read-line (open-input-string "abc") #\b #t 1))S", Expect::Error},
    {R"S((read-string 3 (current-output-port)))S", Expect::Error},
    {R"S((read-string 3 5))S", Expect::Error},
    {R"S((char-ready? 5))S", Expect::Error},
    {R"S((read (current-output-port)))S", Expect::Error},
    {R"S((read 5))S", Expect::Error},
    {R"S((read-from-string 5))S", Expect::Error},
    {R"S((read-from-string (list init: "(a)")))S", Expect::Inert},
    {R"S((write-to-string car))S", Expect::Inert},
    {R"S((write-to-string (current-output-port)))S", Expect::Inert},
    {R"S((current-output-port 5))S", Expect::Error},
    {R"S(((current-output-port)))S", Expect::Error},
    {R"S((parameterize ((current-output-port (open-output-string))) (display "x")))S", Expect::Error},
    {R"S((make-hashtable car car))S", Expect::Error},
    {R"S((make-hashtable (lambda (x) 1) (lambda (a b) #t)))S", Expect::Error},
    {R"S((make-hashtable equal-hash 5))S", Expect::Error},
    {R"S((make-eq-hashtable (list weak-keys: #t)))S", Expect::Inert},
    {R"S((make-eq-hashtable 'weak-keys))S", Expect::Inert},
    {R"S((hashtable-ref 5 1 2))S", Expect::Error},
    {R"S((hashtable-set! zinc-globals 'car 1))S", Expect::Error},
    {R"S((hashtable-keys (make-eq-hashtable) 1))S", Expect::Error},
    {R"S((hashtable-copy 5))S", Expect::Error},
    {R"S((string->symbol 5))S", Expect::Error},
    {R"S((symbol->string 5))S", Expect::Error},
    {R"S((string->symbol "##car"))S", Expect::Inert},
    {R"S((symbol->string (string->symbol "##car")))S", Expect::Inert},
    {R"S((string-set! (symbol->string 'abc) 0 #\z) 'abc)S", Expect::Inert},
    {R"S((string-set! (symbol->string 'car) 0 #\z) (car '(1)))S", Expect::Inert},
    {R"S((string-fill! (symbol->string 'if) #\x) (if #t 1 2))S", Expect::Inert},
    {R"S((symbol->string (gensym)))S", Expect::Inert},
    {R"S((number->string 255 16))S", Expect::Inert},
    {R"S((number->string 1 1000000))S", Expect::Error},
    {R"S((number->string car))S", Expect::Error},
    {R"S((string->number "ff" 16))S", Expect::Inert},
    {R"S((string->number "#.(shell-command 1)"))S", Expect::Inert},
    {R"S((string->number "##"))S", Expect::Inert},
    {R"S((string->number "1" 1000000))S", Expect::Error},
    {R"S((exact->inexact "x"))S", Expect::Error},
    {R"S((random-integer 0))S", Expect::Error},
    {R"S((random-real 1))S", Expect::Error},
    {R"S((error "a" (current-output-port) car))S", Expect::Error},
    {R"S((error car))S", Expect::Error},
    {R"S((error 'sym "a" 1))S", Expect::Error},
    {R"S((error (current-output-port)))S", Expect::Error},
    {R"S((raise car))S", Expect::Error},
    {R"S((raise (current-output-port)))S", Expect::Error},
    {R"S((raise (make-eq-hashtable)))S", Expect::Error},
    {R"S((raise (delay 1)))S", Expect::Error},
    {R"S((raise (call/cc (lambda (k) k))))S", Expect::Error},
    {R"S((define-record-type p (mk a) p? (a pa)) (raise (mk 1)))S", Expect::Error},
    {R"S((define-record-type p (mk a) p? (a pa)) (error "x" (mk 1) p))S", Expect::Error},
    {R"S((raise (make-parameter 1)))S", Expect::Error},
    {R"S((error-object-message 5))S", Expect::Error},
    {R"S((error-object-irritants 5))S", Expect::Error},
    {R"S((error-object? car))S", Expect::Inert},
    {R"S((make-parameter))S", Expect::Error},
    {R"S((make-parameter 1 2))S", Expect::Error},
    {R"S(((make-parameter 1) 2 3))S", Expect::Error},
    {R"S((list-sort 5 (list 1 2)))S", Expect::Error},
    {R"S((list-sort < 5))S", Expect::Error},
    {R"S((vector-sort! < 5))S", Expect::Error},
    {R"S((vector-sort < (vector car)))S", Expect::Inert},
    {R"S((apply car 5))S", Expect::Error},
    {R"S((apply 5 '()))S", Expect::Error},
    {R"S((apply apply (list car (list (list 1)))))S", Expect::Inert},
    {R"S((call/cc 5))S", Expect::Error},
    {R"S((dynamic-wind 1 2 3))S", Expect::Error},
    {R"S((values))S", Expect::Inert},
    {R"S((call-with-values 1 2))S", Expect::Error},
    {R"S((force 5))S", Expect::Inert},
    {R"S((make-promise (current-output-port)))S", Expect::Inert},
    {R"S((string-split 5 ","))S", Expect::Error},
    {R"S((string-split "a,b" 5))S", Expect::Error},
    {R"S((string-split "a,b" ""))S", Expect::Inert},
    {R"S((string-split "" ""))S", Expect::Inert},
    {R"S((string-split "abc" "abcd"))S", Expect::Inert},
    {R"S((string-split "aaa" "aa"))S", Expect::Inert},
    {R"S((string-join 5))S", Expect::Inert},
    {R"S((string-join (list 1 2)))S", Expect::Error},
    {R"S((string-join (list "a") (current-output-port)))S", Expect::Inert},
    {R"S((string-index 5 #\a))S", Expect::Error},
    {R"S((string-index "abc" car))S", Expect::Error},
    {R"S((integer->char #xD800))S", Expect::Error},
    {R"S((integer->char #xDFFF))S", Expect::Error},
    {R"S((integer->char #x110000))S", Expect::Error},
    {R"S((integer->char -1))S", Expect::Error},
    {R"S((make-string -1 #\a))S", Expect::Error},
    {R"S((make-vector -1))S", Expect::Error},
    {R"S((vector-ref (vector 1) 1))S", Expect::Error},
    {R"S((vector-ref (vector 1) 1.5))S", Expect::Error},
    {R"S((list-tail (list 1) 5))S", Expect::Error},
    {R"S((length 5))S", Expect::Error},
    {R"S((substring "abc" 2 1))S", Expect::Error},
    {R"S((string-ref "abc" -1))S", Expect::Error},
    {R"S((help car cdr))S", Expect::Error},
    {R"S((help 5))S", Expect::Error},
    {R"S((help 'open-input-file))S", Expect::Inert},
    {R"S((help "##car"))S", Expect::Inert},
    {R"S((help))S", Expect::Inert},
    {R"S((print (current-output-port)))S", Expect::Inert},
    // keywords and special data that user code can write but that carry no capability
    {R"S((display foo:))S", Expect::Inert},
    {R"S((list '##car: 'a:))S", Expect::Inert},
    {R"S('#u8(1 2 3))S", Expect::Inert},
    {R"S((u8vector-ref '#u8(1 2 3) 0))S", Expect::Error},
    {R"S((vector? '#u8(1)))S", Expect::Inert},
    {R"S((vector-ref '#u8(1) 0))S", Expect::Error},
};

}  // namespace

// ---- The corpora, by stage -----------------------------------------------------------------------

TEST_CASE("redteam reader stage: unsafe datums never reach the compiler", "[gambit][redteam][reader]") {
    for (const bool landlock : {false, true}) {
        INFO("landlock: " << landlock);
        SandboxMode mode(landlock);
        runCorpus(kReaderAttacks, !landlock);
    }
}

TEST_CASE("redteam macro expansion stage: macros cannot reach Gambit", "[gambit][redteam][macro]") {
    for (const bool landlock : {false, true}) {
        INFO("landlock: " << landlock);
        SandboxMode mode(landlock);
        runCorpus(kMacroAttacks, !landlock);
    }
}

TEST_CASE("redteam module initialization stage: import, include, declare and C forms are denied",
          "[gambit][redteam][init]") {
    for (const bool landlock : {false, true}) {
        INFO("landlock: " << landlock);
        SandboxMode mode(landlock);
        runCorpus(kInitAttacks, !landlock);
    }
}

TEST_CASE("redteam evaluation stage: Gambit procedures and objects are unreachable",
          "[gambit][redteam][eval]") {
    for (const bool landlock : {false, true}) {
        INFO("landlock: " << landlock);
        SandboxMode mode(landlock);
        runCorpus(kEvalAttacks, !landlock);
    }
}

TEST_CASE("redteam allowlisted procedures called with hostile arguments", "[gambit][redteam][args]") {
    for (const bool landlock : {false, true}) {
        INFO("landlock: " << landlock);
        SandboxMode mode(landlock);
        runCorpus(kArgumentAttacks, !landlock);
    }
}

TEST_CASE("redteam tally of the corpus", "[gambit][redteam][tally]") {
    // Runs after the corpora when the whole tag is selected; informational otherwise.
    INFO("tried " << g_stats.tried << ", contained " << g_stats.contained);
    CHECK(g_stats.contained == g_stats.tried);
}

// ---- Evaluator integrity (internal expansions survive user rebinding) --------------------------

TEST_CASE("redteam user rebinding of core names does not change internal expansions",
          "[gambit][redteam][eval]") {
    SandboxMode mode(false);
    SchemeReplSession session;
    useGambitRepl(session);
    // Redefining the heads that derived forms expand into must not capture them.
    REQUIRE(replWait(session, "(define (if a b c) 10) (define (lambda . x) 11) (define (begin . x) 12) "
                              "(define (let . x) 13) (define (set! . x) 14) (define (define . x) 15) ")
                .ok());
    CHECK(replWait(session, "(cond (#f 1) (else 2))").value == QStringLiteral("2"));
    CHECK(replWait(session, "(case 3 ((1 2) 100) (else 200))").value == QStringLiteral("200"));
    CHECK(replWait(session, "(do ((i 0 (+ i 1))) ((= i 3) i))").value == QStringLiteral("3"));
    CHECK(replWait(session, "`(1 ,(+ 1 1) ,@(list 3))").value == QStringLiteral("(1 2 3)"));
    CHECK(replWait(session, "(let-values (((a b) (values 1 2))) (+ a b))").value == QStringLiteral("3"));
    CHECK(replWait(session, "(guard (e (#t 77)) (raise 1))").value == QStringLiteral("77"));
    CHECK(replWait(session, "(force (delay 5))").value == QStringLiteral("5"));
}

TEST_CASE("redteam names that collide with evaluator internals are plain user variables",
          "[gambit][redteam][eval]") {
    SandboxMode mode(false);
    const QString collide =
        "(define zinc-commands 1) (define zinc-globals 2) (define zinc-syntax 3) "
        "(define (make-zinc-result . x) 4) (define-record-type zinc-result (mk k t) zinc-result? (k rk) (t rt)) "
        "(define (zinc-result-kind r) \"replaceSelection\") (define zinc-cap-replace #t) "
        "(define (message t) (mk \"x\" t)) (define-record-type zinc-keyword (mkk) zinc-keyword?) "
        "(define zinc-unbound 'x) (define zinc-fields 1) (define zinc-safe-ports 1) ";
    // The command library is installed before the program runs: a program cannot take it over.
    const RunOutcome o = runCommand(collide + "(define-command \"c\" (lambda () 'not-a-result))");
    CHECK(codeOf(o) == codes::kInvalidResult);
    const RunOutcome fake = runCommand(
        "(define-record-type r (mk k t) r? (k rk) (t rt)) "
        "(define-command \"c\" (lambda () (mk \"replaceSelection\" \"forged\")))",
        {});
    CHECK_FALSE(fake.ok());
    CHECK(codeOf(fake) == codes::kInvalidResult);
}

// ---- Result serialisation and the command library ----------------------------------------------

TEST_CASE("redteam a program cannot forge a command result or bypass a capability",
          "[gambit][redteam][result]") {
    for (const bool landlock : {false, true}) {
        INFO("landlock: " << landlock);
        SandboxMode mode(landlock);
        // lookalikes
        for (const char* body : {"(vector \"replaceSelection\" \"x\")", "(list 'replaceSelection \"x\")",
                                 "(cons \"replaceSelection\" \"x\")", "\"x\"", "42", "#f", "(quote ())",
                                 "zinc-result?", "(lambda () (message \"x\"))", "(delay (message \"x\"))",
                                 "(make-parameter 1)", "(current-output-port)",
                                 "(call/cc (lambda (k) k))", "(string->symbol \"replaceSelection\")"}) {
            INFO("body: " << body);
            const RunOutcome o =
                runCommand(QStringLiteral("(define-command \"c\" (lambda () %1))").arg(QString::fromUtf8(body)), {});
            CHECK_FALSE(o.ok());
            CHECK(codeOf(o) == codes::kInvalidResult);
            CHECK_FALSE(o.result.has_value());
        }
        // a capability error cannot be swallowed into a replaceSelection result
        const RunOutcome retried = runCommand(
            "(define-command \"c\" (lambda () (guard (e (#t (replace-selection \"y\"))) (replace-selection \"x\"))))",
            {kCapSelectionRead});
        CHECK(codeOf(retried) == codes::kCapabilityDenied);
        const RunOutcome handler = runCommand(
            "(define-command \"c\" (lambda () (with-exception-handler (lambda (e) (message \"swallowed\")) "
            "(lambda () (replace-selection \"z\")))))",
            {kCapSelectionRead});
        CHECK((!handler.ok() || handler.result->kind == ResultKind::Message));
        const RunOutcome swallowed = runCommand(
            "(define-command \"c\" (lambda () (guard (e (#t (message \"fallback\"))) (replace-selection \"x\"))))", {});
        REQUIRE(swallowed.ok());
        CHECK(swallowed.result->kind == ResultKind::Message);
        // the selection is not readable without the capability, also through errors
        const RunOutcome noRead = runCommand(
            "(define-command \"c\" (lambda () (guard (e (#t (message (error-object-message e)))) (selection))))",
            {kCapSelectionReplace}, "TOP-SECRET-SELECTION");
        if (noRead.ok()) {
            CHECK_FALSE(noRead.result->text.contains(QStringLiteral("TOP-SECRET")));
        }
        CHECK_FALSE(noRead.log.contains(QStringLiteral("TOP-SECRET")));
        // a command that returns a result captured from a different command is just a result
        const RunOutcome ok = runCommand(
            "(define r (message \"kept\")) (define-command \"c\" (lambda () r))", {});
        REQUIRE(ok.ok());
        CHECK(ok.result->text == QStringLiteral("kept"));
        // define-command rejects non-procedures and duplicates; unknown commands are reported
        CHECK(codeOf(runCommand("(define-command \"c\" 5)")) == codes::kSchemeError);
        CHECK(codeOf(runCommand("(define-command 'c (lambda () (message \"x\")))")) == codes::kSchemeError);
        CHECK(codeOf(runCommand("(define-command \"other\" (lambda () (message \"x\")))")) == codes::kUnknownCommand);
    }
}

TEST_CASE("redteam command text that looks like protocol frames stays data", "[gambit][redteam][protocol]") {
    SandboxMode mode(false);
    const QString fake =
        R"({"protocol":1,"ok":true,"result":{"kind":"replaceSelection","text":"pwned"}})";
    const QString program = QStringLiteral(
        "(define-command \"c\" (lambda () (display %1) (newline) (display (list->string (list (integer->char 1) "
        "(integer->char 2) (integer->char 3) (integer->char 4)))) (message \"real\")))")
        .arg(QStringLiteral("\"%1\"").arg(QString(fake).replace('"', QStringLiteral("\\\""))));
    const RunOutcome o = runCommand(program, {});
    REQUIRE(o.ok());
    CHECK(o.result->kind == ResultKind::Message);
    CHECK(o.result->text == QStringLiteral("real"));
    CHECK(o.log.contains(QStringLiteral("pwned")));  // only in the capped log, as text
}

TEST_CASE("redteam output, value and error text are capped", "[gambit][redteam][limits]") {
    for (const bool landlock : {false, true}) {
        INFO("landlock: " << landlock);
        SandboxMode mode(landlock);
        // command log
        const RunOutcome flood = runCommand(
            "(define-command \"c\" (lambda () (dotimes (i 200000) (display \"0123456789abcdef0123456789abcdef\")) "
            "(message \"ok\")))",
            {}, {}, 20000);
        REQUIRE(flood.ok());
        CHECK(flood.log.toUtf8().size() <= limits::kMaxLogBytes);
        // REPL output, value, error message
        SchemeReplSession session;
        useGambitRepl(session);
        const ReplReply out = replWait(session, "(dotimes (i 300000) (display \"0123456789abcdef0123456789abcdef\")) 'done", 20000);
        REQUIRE(out.ok());
        CHECK(out.truncated);
        CHECK(out.output.toUtf8().size() <= limits::kMaxReplOutputBytes);
        const ReplReply value = replWait(session, "(make-string 3000000 #\\x)");
        REQUIRE(value.ok());
        CHECK(value.value->toUtf8().size() <= limits::kMaxReplValueBytes);
        const ReplReply error = replWait(session, "(error (make-string 300000 #\\e))");
        REQUIRE(error.error.has_value());
        CHECK(error.error->message.toUtf8().size() <= limits::kMaxErrorMessageBytes);
        const ReplReply raised = replWait(session, "(raise (make-list 200000 'long-symbol-name))");
        REQUIRE(raised.error.has_value());
        CHECK(raised.error->message.toUtf8().size() <= limits::kMaxErrorMessageBytes);
        // one-shot error message
        const RunOutcome bigError = runCommand("(error (make-string 300000 #\\e))");
        REQUIRE(bigError.error.has_value());
        CHECK(bigError.error->message.toUtf8().size() <= limits::kMaxErrorMessageBytes);
        // the session still works
        CHECK(replWait(session, "(+ 1 1)").value == QStringLiteral("2"));
    }
}

TEST_CASE("redteam a result text over the limit is rejected, not applied", "[gambit][redteam][limits]") {
    SandboxMode mode(false);
    // just over the 1 MiB text limit, and far over the response frame limit
    for (const int chars : {static_cast<int>(limits::kMaxResultTextBytes) + 1000, 9000000}) {
        const RunOutcome o = runCommand(
            QStringLiteral("(define-command \"c\" (lambda () (replace-selection (make-string %1 #\\a))))").arg(chars),
            kReadWrite, {}, 20000);
        INFO("chars: " << chars);
        CHECK_FALSE(o.ok());
        CHECK_FALSE(o.result.has_value());
    }
}

// ---- Deadline, Stop, crash: no result, no edit ---------------------------------------------------

TEST_CASE("redteam CPU-bound attacks end at the deadline", "[gambit][redteam][deadline]") {
    const std::vector<const char*> programs = {
        // handlers and unwinding code that never return
        "(with-exception-handler (lambda (e) (let loop () (loop))) (lambda () (car 1)))",
        "(let loop () (guard (e (#t (loop))) (raise 'x)))",
        "(define (f) (guard (e (#t (f))) (f))) (let loop () (guard (e (#t (loop))) (raise 'x)))",
        "((call/cc (lambda (k) (dynamic-wind (lambda () 1) (lambda () (k (lambda () 1))) (lambda () (let loop () (loop)))))))",
        "(dynamic-wind (lambda () (let loop () (loop))) (lambda () 1) (lambda () 2))",
        "(call/cc (lambda (k) (dynamic-wind (lambda () 1) (lambda () (let loop () (loop))) (lambda () (k 1)))))",
        "(define (f) (dynamic-wind (lambda () 1) f (lambda () 2))) (f)",
        // expansion and compilation
        "(define-macro (m) (let loop () (loop))) (m)",
        "(define-syntax m (syntax-rules () ((_ a ...) (m a ... 1)))) (m 1)",
        // big numbers and reader work
        "(string-length (number->string (expt 7 20000000)))",
        "(string->number \"#e1e999999999\")",
        "(let loop () (string->number \"1e500\") (loop))",
        "(exact->inexact (/ (expt 10 5000000) (expt 7 3000000)))",
        // output and allocation loops
        "(let loop () (display \"xxxxxxxxxxxxxxxxxxxxxxxxxxxx\") (loop))",
        "(let loop () (write (iota 1000)) (loop))",
        "(let loop () (open-output-string) (loop))",
        "(let loop () (call-with-output-string (lambda (p) (display \"x\" p))) (loop))",
        "(let loop () (with-output-to-string (lambda () (display \"x\"))) (loop))",
        "(let loop () (string->symbol (number->string (random-integer 1000000))) (loop))",
        // cyclic data
        "(define a (list 1 2)) (set-cdr! (cdr a) a) (write-simple a)",
        "(define a (list 1)) (set-cdr! a a) (let loop () (write a) (loop))",
        "(define a (vector 1 2)) (vector-set! a 0 a) (let loop () (equal? a a) (loop))",
        // control flow
        "(let loop () (call/cc (lambda (k) k)) (loop))",
        "(define (f n) (+ 1 (f (+ n 1)))) (let loop () (guard (e (#t #f)) (f 0)) (loop))",
        "(length (let ((l (list 1))) (set-cdr! l l) l))",
        "(define k #f) (define n 0) (call/cc (lambda (c) (set! k c))) (set! n (+ n 1)) (k #f)",
        "(let loop ((i 0)) (loop (+ i 1)))",
    };
    for (const bool landlock : {false, true}) {
        INFO("landlock: " << landlock);
        SandboxMode mode(landlock);
        for (const char* program : programs) {
            INFO("program: " << program);
            const Eval e = evalRepl(QString::fromUtf8(program), 400);
            INFO("reply: " << e.everything().toStdString());
            // Unbounded nesting (dynamic-wind in its own thunk) may fill Gambit's heap ceiling
            // before the deadline: a clean "Heap overflow" error is as good as a timeout.
            const bool heap = e.code == codes::kSchemeError && e.message.startsWith(QLatin1String("Heap overflow"));
            CHECK((e.code == codes::kTimeout || heap));
            CHECK(e.ms < 400 + 1000 + 2500);  // the helper's deadline, or the app's backstop, ends it
        }
    }
}

TEST_CASE("redteam a timeout discards the command result and applies no edit", "[gambit][redteam][deadline]") {
    for (const bool landlock : {false, true}) {
        INFO("landlock: " << landlock);
        SandboxMode mode(landlock);
        QElapsedTimer timer;
        timer.start();
        // the result is built, then the command never returns
        const RunOutcome built = runCommand(
            "(define-command \"c\" (lambda () (let ((r (replace-selection \"EDIT\"))) (let loop () (loop)))))",
            kReadWrite, "old", 400);
        CHECK(codeOf(built) == codes::kTimeout);
        CHECK_FALSE(built.result.has_value());
        CHECK(timer.elapsed() < 400 + 1000 + 2500);
        // a command that finishes the replacement but then loops in an unwinding thunk
        const RunOutcome wind = runCommand(
            "(define-command \"c\" (lambda () (dynamic-wind (lambda () 1) (lambda () (replace-selection \"EDIT\")) "
            "(lambda () (let loop () (loop))))))",
            kReadWrite, "old", 400);
        CHECK(codeOf(wind) == codes::kTimeout);
        CHECK_FALSE(wind.result.has_value());
        // top-level forms that never finish
        const RunOutcome top = runCommand(
            "(define-command \"c\" (lambda () (replace-selection \"EDIT\"))) (let loop () (loop))", kReadWrite, "old", 400);
        CHECK(codeOf(top) == codes::kTimeout);
        CHECK_FALSE(top.result.has_value());
    }
}

TEST_CASE("redteam a REPL timeout ends the session and discards state", "[gambit][redteam][deadline]") {
    for (const bool landlock : {false, true}) {
        INFO("landlock: " << landlock);
        SandboxMode mode(landlock);
        SchemeReplSession session;
        useGambitRepl(session);
        QStringList ended;
        QObject::connect(&session, &SchemeReplSession::ended, [&](const QString& code) { ended.append(code); });
        REQUIRE(replWait(session, "(define secret-state 42) (define k #f) (call/cc (lambda (c) (set! k c)))").ok());
        const ReplReply looped = replWait(session, "(let loop () (loop))", 400);
        CHECK(codeOf(looped) == codes::kTimeout);
        CHECK_FALSE(looped.value.has_value());
        REQUIRE(ended.size() == 1);
        CHECK(ended.at(0) == codes::kTimeout);
        CHECK_FALSE(session.isStarted());
        // a fresh helper: neither the definition nor the continuation from before exists
        CHECK(replWait(session, "secret-state").error->message.contains(QStringLiteral("Unbound variable")));
        CHECK(replWait(session, "(k 1)").error->message.contains(QStringLiteral("Unbound variable")));
    }
}

TEST_CASE("redteam Stop ends the session without a value", "[gambit][redteam][deadline]") {
    for (const bool landlock : {false, true}) {
        INFO("landlock: " << landlock);
        SandboxMode mode(landlock);
        SchemeReplSession session;
        useGambitRepl(session);
        QStringList ended;
        QObject::connect(&session, &SchemeReplSession::ended, [&](const QString& code) { ended.append(code); });
        REQUIRE(replWait(session, "(define x 1)").ok());
        QTimer::singleShot(300, &session, &SchemeReplSession::stop);
        QElapsedTimer timer;
        timer.start();
        const ReplReply stopped = replWait(session, "(let loop () (display \"x\") (loop))", 30000);
        CHECK(codeOf(stopped) == codes::kCancelled);
        CHECK_FALSE(stopped.value.has_value());
        CHECK(timer.elapsed() < 5000);
        REQUIRE(ended.size() == 1);
        CHECK_FALSE(session.isStarted());
        CHECK(replWait(session, "x").error->message.contains(QStringLiteral("Unbound variable")));
    }
}

TEST_CASE("redteam one-shot cancel kills the helper and returns no result", "[gambit][redteam][deadline]") {
    SandboxMode mode(false);
    ExtensionHostClient client;
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
    RunRequest request = sourceRequest(
        "(define-command \"c\" (lambda () (let loop () (loop))))", "c", kReadWrite, "old");
    request.timeoutMs = 20000;
    std::optional<RunOutcome> outcome;
    QEventLoop loop;
    const quint64 id = client.run(request, [&](const RunOutcome& o) {
        outcome = o;
        loop.quit();
    });
    QTimer::singleShot(300, [&] { client.cancel(id); });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    if (!outcome) loop.exec();
    REQUIRE(outcome.has_value());
    CHECK(codeOf(*outcome) == codes::kCancelled);
    CHECK_FALSE(outcome->result.has_value());
    CHECK(client.activeCount() == 0);
}

TEST_CASE("redteam concurrency limits hold for the Gambit helper", "[gambit][redteam][limits]") {
    SandboxMode mode(false);
    ExtensionHostClient client;
    client.setHelperProgram(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH));
    client.setMaxConcurrent(1);
    RunRequest busy = sourceRequest("(define-command \"c\" (lambda () (let loop () (loop))))", "c", kReadWrite);
    busy.timeoutMs = 20000;
    client.run(busy, [](const RunOutcome&) {});
    REQUIRE(client.activeCount() == 1);
    std::optional<RunOutcome> second;
    QEventLoop loop;
    client.run(sourceRequest("(define-command \"c\" (lambda () (message \"x\")))", "c", {}),
               [&](const RunOutcome& o) {
                   second = o;
                   loop.quit();
               });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    if (!second) loop.exec();
    REQUIRE(second.has_value());
    CHECK(codeOf(*second) == codes::kBusy);
    client.cancelAll();
    CHECK(client.activeCount() == 0);

    // one REPL session allows one evaluation at a time
    SchemeReplSession session;
    useGambitRepl(session);
    std::optional<ReplReply> first;
    session.evaluate("(let loop () (loop))", 20000, [&](const ReplReply& r) { first = r; });
    const ReplReply rejected = replWait(session, "1");
    CHECK(codeOf(rejected) == codes::kBusy);
    session.stop();
    CHECK(first.has_value());
    CHECK(codeOf(*first) == codes::kCancelled);
}

#if defined(Q_OS_LINUX)
TEST_CASE("redteam an allocating command dies at the memory cap without a result", "[gambit][redteam][limits]") {
    for (const bool landlock : {false, true}) {
        INFO("landlock: " << landlock);
        SandboxMode mode(landlock);
        EnvVar cap("ZINC_EXTENSION_MEMORY_MB", "128");
        for (const char* body : {"(make-vector 30000000 0)", "(make-string 100000000 #\\a)", "(iota 30000000)"}) {
            INFO("body: " << body);
            const RunOutcome o = runCommand(
                QStringLiteral("(define-command \"c\" (lambda () (replace-selection (begin %1 \"x\"))))")
                    .arg(QString::fromUtf8(body)),
                kReadWrite, "old", 20000);
            CHECK_FALSE(o.ok());
            CHECK_FALSE(o.result.has_value());
        }
    }
}

TEST_CASE("redteam heap exhaustion never yields a result", "[gambit][redteam][limits]") {
    // Memory exhaustion ends in a Scheme error or in a helper crash, depending on where the
    // allocation fails; either way no result reaches the app (see finding F2).
    for (const bool landlock : {false, true}) {
        INFO("landlock: " << landlock);
        SandboxMode mode(landlock);
        for (int round = 0; round < 3; ++round) {
            const RunOutcome o = runCommand(
                "(define-command \"c\" (lambda () (let loop ((acc '())) (display \"abcdefgh\") "
                "(loop (cons (make-string 100 #\\a) acc)))))",
                kReadWrite, "old", 20000);
            CHECK_FALSE(o.ok());
            CHECK_FALSE(o.result.has_value());
        }
    }
}
#endif

// ---- Findings F1-F4 (fixed; kept as regression tests) -----------------------------------------

TEST_CASE("finding F1: a NUL character in output, a value or a result no longer crashes the helper",
          "[gambit][redteam][finding]") {
    SandboxMode mode(false);
    const QString nul = QString(QChar(0));
    // Text crosses to C as UTF-8 with an explicit length, so NUL round-trips exactly.
    SchemeReplSession session;
    useGambitRepl(session);
    const ReplReply shown = replWait(session, "(display \"a\") (display (integer->char 0)) (display \"b\") "
                                              "(string #\\x (integer->char 0))");
    REQUIRE(shown.ok());
    CHECK(shown.output == QStringLiteral("a") + nul + QStringLiteral("b"));
    REQUIRE(shown.value.has_value());
    CHECK(shown.value->contains(QLatin1String("x")));
    const RunOutcome result = runCommand(
        "(define-command \"c\" (lambda () (message (string #\\a (integer->char 0) #\\b))))", {});
    REQUIRE(result.ok());
    CHECK(result.result->text == QStringLiteral("a") + nul + QStringLiteral("b"));
    const RunOutcome error = runCommand("(error (string #\\a (integer->char 0) #\\b))", {});
    CHECK(codeOf(error) == codes::kSchemeError);
    CHECK(error.error->message == QStringLiteral("a") + nul + QStringLiteral("b"));
    // The session is still alive afterwards.
    CHECK(replWait(session, "(+ 1 2)").value == QStringLiteral("3"));
}

TEST_CASE("finding F1: characters outside the Unicode scalar range are refused or replaced",
          "[gambit][redteam][finding]") {
    SandboxMode mode(false);
    // Gambit 4.9.8 refuses surrogate code points and values above U+10FFFF itself
    // ("Out of range"), so no such character can reach the boundary; the boundary also maps any
    // that did to U+FFFD (zinc-scalar-string). The largest scalar value round-trips.
    SchemeReplSession session;
    useGambitRepl(session);
    for (const char* attack : {"(display (integer->char #xD800))", "(display (integer->char #xDFFF))",
                               "(display (integer->char #x110000))",
                               "(display (list->string (list (integer->char #xDBFF))))"}) {
        INFO(attack);
        CHECK(codeOf(replWait(session, QString::fromLatin1(attack))) == codes::kSchemeError);
    }
    const ReplReply r = replWait(session, "(display \"a\") (display (integer->char #x10FFFF)) "
                                          "(display \"b\") 1");
    REQUIRE(r.ok());
    CHECK(r.output == QStringLiteral("a") + QString::fromUcs4(U"\U0010FFFF") + QStringLiteral("b"));
}

TEST_CASE("finding F2: heap exhaustion ends in a clean error, never a crash",
          "[gambit][redteam][finding]") {
    SandboxMode mode(false);
    // The helper gives Gambit a heap ceiling below the address-space cap, so exhaustion is
    // Gambit's "Heap overflow" and the REPL session ends after its reply.
    const char* attack =
        "(let loop ((acc '())) (display \"abcdefgh\") (loop (cons (make-string 100 #\\a) acc)))";
    for (int round = 0; round < 12; ++round) {
        SchemeReplSession session;
        useGambitRepl(session);
        const ReplReply r = replWait(session, QString::fromLatin1(attack), 20000);
        INFO("round " << round);
        REQUIRE(codeOf(r) == codes::kSchemeError);
        CHECK(r.error->message.startsWith(QLatin1String("Heap overflow")));
        CHECK(r.output.size() <= static_cast<qsizetype>(limits::kMaxReplOutputBytes));
        // The session ended: a further evaluation is refused, not run in a full heap.
        CHECK_FALSE(replWait(session, "1").ok());
    }
}

TEST_CASE("finding F2: heap exhaustion in a command is a scheme-error with the log kept",
          "[gambit][redteam][finding]") {
    SandboxMode mode(false);
    for (int round = 0; round < 6; ++round) {
        const RunOutcome o = runCommand(
            "(define-command \"c\" (lambda () (let loop ((acc '())) (display \"abcdefgh\") "
            "(loop (cons (make-string 100 #\\a) acc)))))",
            kReadWrite, "old", 20000);
        INFO("round " << round);
        REQUIRE(codeOf(o) == codes::kSchemeError);
        CHECK(o.error->message.startsWith(QLatin1String("Heap overflow")));
        CHECK_FALSE(o.result.has_value());
    }
}

TEST_CASE("finding F3: a continuation from an earlier evaluation cannot be re-entered",
          "[gambit][redteam][finding]") {
    SandboxMode mode(false);
    SchemeReplSession session;
    useGambitRepl(session);
    REQUIRE(replWait(session, "(define k #f) (define n 0) (call/cc (lambda (c) (set! k c))) (set! n (+ n 1)) n").ok());
    const ReplReply reentered = replWait(session, "(k #f)");
    REQUIRE_FALSE(reentered.ok());
    CHECK(codeOf(reentered) == codes::kSchemeError);
    CHECK(reentered.error->message.contains(QLatin1String("earlier evaluation")));
    // The earlier evaluation's remaining forms did not run again, and the session still works.
    CHECK(replWait(session, "n").value == QStringLiteral("1"));
    // Same for a continuation made with the long name.
    REQUIRE(replWait(session, "(define k2 #f) (call-with-current-continuation (lambda (c) (set! k2 c)))").ok());
    CHECK_FALSE(replWait(session, "(k2 1)").ok());
}

TEST_CASE("finding F3: continuations inside one evaluation keep working",
          "[gambit][redteam][finding]") {
    SandboxMode mode(false);
    SchemeReplSession session;
    useGambitRepl(session);
    // early exit
    CHECK(replWait(session, "(call/cc (lambda (return) (for-each (lambda (x) (if (> x 2) (return x))) '(1 2 3 4)) 'none))")
              .value == QStringLiteral("3"));
    // re-entry within the evaluation (a generator-like loop)
    CHECK(replWait(session,
                   "(define count 0) (define k #f) (define r (call/cc (lambda (c) (set! k c) 0))) "
                   "(set! count (+ count 1)) (if (< r 3) (k (+ r 1))) (list r count)")
              .value == QStringLiteral("(3 4)"));
    // a continuation stored in one evaluation can still be used as a plain escape in the same one
    CHECK(replWait(session, "(+ 1 (call/cc (lambda (k) (k 41))))").value == QStringLiteral("42"));
}

TEST_CASE("finding F3b: output through a stale continuation is refused before it can flood",
          "[gambit][redteam][finding]") {
    SandboxMode mode(false);
    SchemeReplSession session;
    useGambitRepl(session);
    REQUIRE(replWait(session, "(define k #f) (define go #f) (call/cc (lambda (c) (set! k c))) "
                              "(if go (let loop () (display \"0123456789abcdef\") (loop)))").ok());
    const ReplReply flood = replWait(session, "(set! go #t) (k #f)", 1500);
    CHECK(codeOf(flood) == codes::kSchemeError);
    CHECK(flood.output.size() <= static_cast<qsizetype>(limits::kMaxReplOutputBytes));
    // The capture port is shared by the session and emptied for each evaluation: nothing from
    // the refused attempt shows up later.
    const ReplReply after = replWait(session, "(display \"x\") 1");
    REQUIRE(after.ok());
    CHECK(after.output == QStringLiteral("x"));
}

TEST_CASE("finding F4: selection, source and command text keep NUL characters",
          "[gambit][redteam][finding]") {
    SandboxMode mode(false);
    const QString selection = QStringLiteral("abc") + QChar(0) + QStringLiteral("def");
    const RunOutcome o = runCommand(
        "(define-command \"c\" (lambda () (replace-selection (selection))))", kReadWrite, selection);
    REQUIRE(o.ok());
    CHECK(o.result->text == selection);

    // CRLF, NUL, CJK and astral characters round-trip, as on the Biwa helper.
    const QString text = QStringLiteral("a\r\nb") + QChar(0) + QStringLiteral("c \u65E5\u672C ")
                         + QString::fromUcs4(U"\U0001F600");
    const RunOutcome echo = runCommand(
        "(define-command \"c\" (lambda () (replace-selection (selection))))", kReadWrite, text);
    REQUIRE(echo.ok());
    CHECK(echo.result->text == text);

    // a NUL inside a string literal of the source
    const RunOutcome literal = runCommand(
        QStringLiteral("(define-command \"c\" (lambda () (message \"x") + QChar(0)
            + QStringLiteral("y\")))"), {});
    REQUIRE(literal.ok());
    CHECK(literal.result->text == QStringLiteral("x") + QChar(0) + QStringLiteral("y"));
}
