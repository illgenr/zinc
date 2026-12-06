// Script files of REPL cells: pure save/load helpers.

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QUrl>

#include "ui/ReplScriptFile.hpp"

using namespace zinc::ui;

namespace {
void writeBytes(const QString& path, const QByteArray& bytes) {
    QFile f(path);
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(bytes);
}
}  // namespace

TEST_CASE("REPL script files round trip UTF-8 text", "[repl-script]") {
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString path = dir.filePath("a.scm");
    const QString text = QStringLiteral("(display \"héllo λ\")\n; end");
    const auto saved = saveReplScript(path, text);
    REQUIRE(saved.value("ok").toBool());
    CHECK(QDir::fromNativeSeparators(saved.value("path").toString()) == path);
    const auto loaded = loadReplScript(path);
    REQUIRE(loaded.value("ok").toBool());
    CHECK(loaded.value("text").toString() == text);
}

TEST_CASE("REPL script files accept file URLs", "[repl-script]") {
    QTemporaryDir dir;
    const QUrl url = QUrl::fromLocalFile(dir.filePath("u.scm"));
    REQUIRE(saveReplScript(url, "x").value("ok").toBool());
    REQUIRE(saveReplScript(url.toString(), "y").value("ok").toBool());
    CHECK(loadReplScript(url).value("text").toString() == "y");
    CHECK(loadReplScript(url.toString()).value("ok").toBool());
    CHECK_FALSE(loadReplScript(QUrl("https://example.com/a.scm")).value("ok").toBool());
    CHECK_FALSE(saveReplScript(QString(), "x").value("ok").toBool());
}

TEST_CASE("REPL script load normalises line endings", "[repl-script]") {
    QTemporaryDir dir;
    const QString path = dir.filePath("crlf.scm");
    writeBytes(path, "a\r\nb\rc\n");
    CHECK(loadReplScript(path).value("text").toString() == "a\nb\nc\n");
}

TEST_CASE("REPL script load refuses bad files", "[repl-script]") {
    QTemporaryDir dir;
    const QString big = dir.filePath("big.scm");
    writeBytes(big, QByteArray(int(kMaxReplScriptBytes) + 1, 'a'));
    auto r = loadReplScript(big);
    CHECK_FALSE(r.value("ok").toBool());
    CHECK_FALSE(r.value("error").toString().isEmpty());

    const QString atLimit = dir.filePath("limit.scm");
    writeBytes(atLimit, QByteArray(int(kMaxReplScriptBytes), 'a'));
    CHECK(loadReplScript(atLimit).value("ok").toBool());

    const QString bad = dir.filePath("bad.scm");
    writeBytes(bad, QByteArray("ok \xff\xfe bad"));
    r = loadReplScript(bad);
    CHECK_FALSE(r.value("ok").toBool());
    CHECK_FALSE(r.value("error").toString().isEmpty());

    r = loadReplScript(dir.path());
    CHECK_FALSE(r.value("ok").toBool());
    r = loadReplScript(dir.filePath("missing.scm"));
    CHECK_FALSE(r.value("ok").toBool());
}

TEST_CASE("REPL script save reports an unwritable target", "[repl-script]") {
    QTemporaryDir dir;
    const auto r = saveReplScript(dir.filePath("no/such/folder/a.scm"), "x");
    CHECK_FALSE(r.value("ok").toBool());
    CHECK_FALSE(r.value("error").toString().isEmpty());
    // A directory is not a file either.
    CHECK_FALSE(saveReplScript(dir.path(), "x").value("ok").toBool());
}

TEST_CASE("REPL script suffix follows the language", "[repl-script]") {
    CHECK(replScriptSuffixForLanguage("zinc-repl", "scheme") == "scm");
    CHECK(replScriptSuffixForLanguage("zinc-repl-gambit", "") == "scm");
    CHECK(replScriptSuffixForLanguage("zinc-repl:p/x", "python") == "py");
    CHECK(replScriptSuffixForLanguage("zinc-repl:p/x", "") == "txt");
}
