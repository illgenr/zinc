// OS-level defence in depth of the helper: private frame channels and the Linux Landlock
// sandbox (src/extensions/HostSandbox.hpp), checked through the real helper process.

#include "extensions/ExtensionProtocol.hpp"
#include "extensions/HostSandbox.hpp"
#include "fixtures.hpp"

#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>

#include <catch2/catch_test_macros.hpp>

using namespace zinc::extensions;
using namespace zinc::extensions::test;

namespace {

struct HelperOutput {
    bool finished = false;
    QByteArray out;
    QByteArray err;
};

HelperOutput runHelper(const QStringList& args, const QByteArray& input,
                       const QProcessEnvironment& env = QProcessEnvironment::systemEnvironment()) {
    QProcess process;
    process.setProcessEnvironment(env);
    process.start(QStringLiteral(ZINC_EXTENSION_HOST_PATH), args);
    HelperOutput result;
    if (!process.waitForStarted(10000)) return result;
    process.write(input);
    process.closeWriteChannel();
    result.finished = process.waitForFinished(30000);
    result.out = process.readAllStandardOutput();
    result.err = process.readAllStandardError();
    return result;
}

QJsonObject firstFrameObject(const QByteArray& out) {
    QByteArray rest = out;
    for (;;) {
        const FrameRead frame = decodeFrame(rest, limits::kMaxRequestFrameBytes);
        REQUIRE(frame.status == FrameStatus::Complete);
        if (parseHelperControlFrame(frame.payload)) {
            rest.remove(0, frame.consumed);  // skip "ready"
            continue;
        }
        return QJsonDocument::fromJson(frame.payload).object();
    }
}

QByteArray requestFrame() {
    const RunRequest request = sourceRequest(
        "(define-command \"c\" (lambda () (message \"ok\")))", "c", {kCapSelectionRead});
    return encodeFrame(serializeRequest(request));
}

QProcessEnvironment envWith(const char* name, const char* value) {
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("ZINC_EXTENSION_NO_SANDBOX"));
    if (value) env.insert(QString::fromLatin1(name), QString::fromLatin1(value));
    return env;
}

}  // namespace

TEST_CASE("stray writes to stdout cannot corrupt the frame channel", "[extensions][sandbox]") {
    const HelperOutput run = runHelper({QStringLiteral("--selftest-stray-stdout")}, requestFrame());
    REQUIRE(run.finished);
    const FrameRead ready = decodeFrame(run.out, limits::kMaxRequestFrameBytes);
    REQUIRE(ready.status == FrameStatus::Complete);
    CHECK(parseHelperControlFrame(ready.payload).has_value());
    const QByteArray rest = run.out.mid(ready.consumed);
    const FrameRead frame = decodeFrame(rest, limits::kMaxRequestFrameBytes);
    REQUIRE(frame.status == FrameStatus::Complete);
    CHECK(frame.payload.size() + 4 == rest.size());  // nothing but the two frames on stdout
    CHECK(QJsonDocument::fromJson(frame.payload).object().value(QStringLiteral("ok")).toBool());
    CHECK(run.err.contains("STRAY printf output"));  // diagnostics stream got it
    CHECK(run.err.contains("STRAY write output"));
}

TEST_CASE("the landlock masks follow the kernel ABI", "[extensions][sandbox]") {
    CHECK(landlockMasksForAbi(0).fs == 0);
    CHECK(landlockMasksForAbi(1).fs == 0x1fff);
    CHECK(landlockMasksForAbi(1).attrSize == 8);
    CHECK(landlockMasksForAbi(3).fs == 0x7fff);
    CHECK(landlockMasksForAbi(4).net == 3);
    CHECK(landlockMasksForAbi(4).attrSize == 16);
    CHECK(landlockMasksForAbi(5).fs == 0xffff);
    CHECK(landlockMasksForAbi(6).scoped == 3);
    CHECK(landlockMasksForAbi(6).attrSize == 24);
}

#if defined(Q_OS_LINUX)
TEST_CASE("the sandboxed helper cannot open files or connect", "[extensions][sandbox]") {
    const HelperOutput run = runHelper({QStringLiteral("--selftest-sandbox")}, {}, envWith("", nullptr));
    REQUIRE(run.finished);
    const QJsonObject summary = firstFrameObject(run.out);
    if (!summary.value(QStringLiteral("applied")).toBool()) {
        WARN("Landlock not available here: " << summary.value(QStringLiteral("detail")).toString().toStdString());
        return;
    }
    CHECK_FALSE(summary.value(QStringLiteral("openAllowed")).toBool());
    CHECK_FALSE(summary.value(QStringLiteral("createAllowed")).toBool());
    if (summary.value(QStringLiteral("abi")).toInt() >= 4) {
        CHECK_FALSE(summary.value(QStringLiteral("connectAllowed")).toBool());
    }
    CHECK(summary.value(QStringLiteral("fd0Eof")).toBool());
}

TEST_CASE("ZINC_EXTENSION_NO_SANDBOX leaves the helper unrestricted", "[extensions][sandbox]") {
    const HelperOutput run =
        runHelper({QStringLiteral("--selftest-sandbox")}, {}, envWith("ZINC_EXTENSION_NO_SANDBOX", "1"));
    REQUIRE(run.finished);
    const QJsonObject summary = firstFrameObject(run.out);
    CHECK_FALSE(summary.value(QStringLiteral("applied")).toBool());
    CHECK(summary.value(QStringLiteral("createAllowed")).toBool());
}

TEST_CASE("a sandboxed one-shot run still succeeds", "[extensions][sandbox]") {
    auto env = envWith("ZINC_EXTENSION_HOST_STATS", "1");
    const HelperOutput run = runHelper({}, requestFrame(), env);
    REQUIRE(run.finished);
    CHECK(firstFrameObject(run.out).value(QStringLiteral("ok")).toBool());
    CHECK(run.err.contains("sandbox"));
}
#endif
