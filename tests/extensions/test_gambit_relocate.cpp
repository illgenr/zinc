// Relocation: the Gambit helper and its staged gambit/ library sources, copied to an empty
// folder, with the build tree's Gambit install hidden (ZINC_GAMBIT_NO_BUILD_FALLBACK=1), a fresh
// HOME (empty ~/.gambit_userlib) and no ZINC_GAMBIT_DIR, still run `import`.

#include "extensions/ExtensionProtocol.hpp"
#include "extensions/ReplProtocol.hpp"

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>

#include <optional>

using namespace zinc::extensions;

namespace {

bool copyTree(const QString& from, const QString& to) {
    if (!QDir().mkpath(to)) {
        return false;
    }
    QDirIterator it(from, QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden);
    while (it.hasNext()) {
        it.next();
        const QString target = to + "/" + it.fileName();
        if (it.fileInfo().isDir()) {
            if (!copyTree(it.filePath(), target)) {
                return false;
            }
        } else if (!QFile::copy(it.filePath(), target)) {
            return false;
        }
    }
    return true;
}

// A REPL session on one helper process.
class Session {
public:
    Session(const QString& program, const QProcessEnvironment& env) {
        process_.setProcessEnvironment(env);
        process_.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        process_.start(program, {QStringLiteral("--repl")});
        REQUIRE(process_.waitForStarted(10000));
        (void)frame(30000);  // ready
    }
    ~Session() {
        process_.closeWriteChannel();
        if (!process_.waitForFinished(5000)) {
            process_.kill();
            process_.waitForFinished(5000);
        }
    }
    ReplReply eval(const QString& source, int timeoutMs = 60000) {
        process_.write(encodeFrame(serializeReplRequest(ReplRequest{++id_, source, timeoutMs})));
        process_.waitForBytesWritten(5000);
        auto reply = parseReplReply(frame(timeoutMs + 5000));
        REQUIRE(reply.is_ok());
        return std::move(reply).unwrap();
    }

private:
    QByteArray frame(int timeoutMs) {
        QElapsedTimer timer;
        timer.start();
        for (;;) {
            const FrameRead f = decodeFrame(buffer_, limits::kMaxResponseFrameBytes * 2);
            if (f.status == FrameStatus::Complete) {
                buffer_.remove(0, f.consumed);
                return f.payload;
            }
            REQUIRE(timer.elapsed() < timeoutMs);
            process_.waitForReadyRead(200);
            buffer_.append(process_.readAllStandardOutput());
        }
    }
    QProcess process_;
    QByteArray buffer_;
    quint64 id_ = 0;
};

struct Relocated {
    QTemporaryDir root;
    QString helper;
    QString home;
    QProcessEnvironment env;

    explicit Relocated(bool withResources) {
        REQUIRE(root.isValid());
        const QString app = root.filePath("pkg");
        REQUIRE(QDir().mkpath(app));
        helper = app + "/zinc-extension-host-gambit";
        REQUIRE(QFile::copy(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH), helper));
        QFile(helper).setPermissions(QFile::permissions(QStringLiteral(ZINC_EXTENSION_GAMBIT_HOST_PATH)));
        if (withResources) {
            REQUIRE(QFileInfo(QStringLiteral(ZINC_GAMBIT_STAGED_DIR) + "/lib").isDir());
            REQUIRE(copyTree(QStringLiteral(ZINC_GAMBIT_STAGED_DIR), app + "/gambit"));
        }
        home = root.filePath("home");
        REQUIRE(QDir().mkpath(home));
        env = QProcessEnvironment::systemEnvironment();
        env.remove(QStringLiteral("ZINC_GAMBIT_DIR"));
        env.remove(QStringLiteral("GAMBOPT"));
        env.insert(QStringLiteral("ZINC_GAMBIT_NO_BUILD_FALLBACK"), QStringLiteral("1"));
        env.insert(QStringLiteral("HOME"), home);
        env.insert(QStringLiteral("ZINC_EXTENSION_NO_SANDBOX"), QStringLiteral("1"));
    }
};

}  // namespace

TEST_CASE("a relocated Gambit helper imports bundled libraries from its gambit/ folder",
          "[gambit][relocate]") {
    Relocated pkg(true);
    Session session(pkg.helper, pkg.env);
    const ReplReply loaded = session.eval("(import (srfi 1))");
    const std::string why = loaded.error ? loaded.error->message.toStdString() : std::string();
    INFO(why);
    REQUIRE(loaded.ok());
    const ReplReply sum = session.eval("(fold + 0 '(1 2 3 4))");
    REQUIRE(sum.ok());
    CHECK(sum.value.value_or(QString()) == QStringLiteral("10"));
    const ReplReply base = session.eval("(import (scheme base) (scheme char))\n(string-upcase \"ok\")");
    REQUIRE(base.ok());
    CHECK(base.value.value_or(QString()) == QStringLiteral("\"OK\""));
}

TEST_CASE("without the gambit/ folder and without the build tree, import fails cleanly",
          "[gambit][relocate]") {
    Relocated pkg(false);
    Session session(pkg.helper, pkg.env);
    const ReplReply loaded = session.eval("(import (srfi 1))");
    const ReplReply used = session.eval("(fold + 0 '(1 2 3))");
    CHECK_FALSE((loaded.ok() && used.ok()));
    CHECK(session.eval("(+ 1 2)").value.value_or(QString()) == QStringLiteral("3"));  // the session survives
}

namespace {

bool git(const QString& dir, const QStringList& args) {
    QProcess p;
    p.setWorkingDirectory(dir);
    p.start(QStringLiteral("git"),
            QStringList{QStringLiteral("-c"), QStringLiteral("user.name=t"),
                        QStringLiteral("-c"), QStringLiteral("user.email=t@t.invalid")}
                + args);
    return p.waitForFinished(30000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

}  // namespace

// Gambit installs a hosted module (host/user/name) into ~/.gambit_userlib by running `git clone`,
// then loads it from there. Embedded: no gsi, no compiler. Needs git on PATH. The fixture is a
// local bare repository (git's url.<base>.insteadOf via GIT_CONFIG_*), so no network is used; the
// host prefix has to be whitelisted or Gambit would ask on a REPL channel, and there is none.
TEST_CASE("a relocated Gambit helper installs a source-only module from git into the userlib",
          "[gambit][relocate][git]") {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
        SKIP("git is not on PATH");
    }
    Relocated pkg(true);
    const QString work = pkg.root.filePath("work");
    const QString bare = pkg.root.filePath("srv/mymod.git");
    REQUIRE(QDir().mkpath(work));
    REQUIRE(QDir().mkpath(pkg.root.filePath("srv")));
    {
        QFile f(work + "/mymod.scm");
        REQUIRE(f.open(QIODevice::WriteOnly));
        f.write("(define-library (zinc.test/fix/mymod)\n"
                "  (export greet)\n"
                "  (import (scheme base))\n"
                "  (begin (define (greet name) (string-append \"hello \" name))))\n");
    }
    REQUIRE(git(work, {"init", "-q"}));
    REQUIRE(git(work, {"add", "-A"}));
    REQUIRE(git(work, {"commit", "-qm", "init"}));
    REQUIRE(git(pkg.root.path(), {"clone", "-q", "--bare", work, bare}));

    // Gambit clones https://<host>/<user>/<name>; git rewrites that to the local bare repository.
    pkg.env.insert(QStringLiteral("GIT_CONFIG_COUNT"), QStringLiteral("1"));
    pkg.env.insert(QStringLiteral("GIT_CONFIG_KEY_0"),
                   QStringLiteral("url.file://%1.insteadOf").arg(bare));
    pkg.env.insert(QStringLiteral("GIT_CONFIG_VALUE_0"),
                   QStringLiteral("https://zinc.test/fix/mymod"));
    const QStringList setup{QStringLiteral("(module-whitelist-add! \"zinc.test/fix\")")};
    {
        Session first(pkg.helper, pkg.env);
        for (const QString& form : setup) {
            REQUIRE(first.eval(form).ok());
        }
        const ReplReply imported = first.eval("(import (zinc.test/fix/mymod))");
        const std::string why = imported.error ? imported.error->message.toStdString() : std::string();
        INFO(why);
        REQUIRE(imported.ok());
        CHECK(first.eval("(greet \"x\")").value.value_or(QString())
              == QStringLiteral("\"hello x\""));
    }
    CHECK(QFileInfo(pkg.home + "/.gambit_userlib/zinc.test/fix/mymod/@/mymod.scm").isFile());

    // A second helper, with the repository gone, imports it from the userlib.
    REQUIRE(QDir(pkg.root.filePath("srv")).removeRecursively());
    {
        Session second(pkg.helper, pkg.env);
        REQUIRE(second.eval("(import (zinc.test/fix/mymod))").ok());
        CHECK(second.eval("(greet \"again\")").value.value_or(QString())
              == QStringLiteral("\"hello again\""));
    }
}
