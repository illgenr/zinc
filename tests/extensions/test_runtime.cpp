#include "extensions/ExtensionHostClient.hpp"
#include "extensions/ExtensionRuntime.hpp"

#include <QCoreApplication>
#include <QDir>

#include <catch2/catch_test_macros.hpp>

using namespace zinc::extensions;

TEST_CASE("runtime ids round trip", "[extensions][runtime]") {
    for (auto kind : {SchemeRuntimeKind::Biwa, SchemeRuntimeKind::Gambit}) {
        CHECK(parseSchemeRuntimeId(schemeRuntimeId(kind)) == kind);
    }
    CHECK(schemeRuntimeId(SchemeRuntimeKind::Biwa) == "biwa");
    CHECK(schemeRuntimeId(SchemeRuntimeKind::Gambit) == "gambit");
    CHECK_FALSE(parseSchemeRuntimeId("Gambit").has_value());
    CHECK_FALSE(parseSchemeRuntimeId("").has_value());
    CHECK_FALSE(parseSchemeRuntimeId("scheme").has_value());
}

TEST_CASE("helper names and override variables per runtime", "[extensions][runtime]") {
    CHECK(helperFileName(SchemeRuntimeKind::Biwa).startsWith("zinc-extension-host"));
    CHECK(helperFileName(SchemeRuntimeKind::Gambit).startsWith("zinc-extension-host-gambit"));
    CHECK(helperOverrideEnvVar(SchemeRuntimeKind::Biwa) == "ZINC_EXTENSION_HOST");
    CHECK(helperOverrideEnvVar(SchemeRuntimeKind::Gambit) == "ZINC_EXTENSION_HOST_GAMBIT");
}

TEST_CASE("defaultHelperProgram honours each runtime's override", "[extensions][runtime]") {
    const QByteArray oldBiwa = qgetenv("ZINC_EXTENSION_HOST");
    const QByteArray oldGambit = qgetenv("ZINC_EXTENSION_HOST_GAMBIT");
    qunsetenv("ZINC_EXTENSION_HOST");
    qunsetenv("ZINC_EXTENSION_HOST_GAMBIT");

    const QDir appDir(QCoreApplication::applicationDirPath());
    CHECK(ExtensionHostClient::defaultHelperProgram() ==
          appDir.filePath(helperFileName(SchemeRuntimeKind::Biwa)));
    CHECK(ExtensionHostClient::defaultHelperProgram(SchemeRuntimeKind::Gambit) ==
          appDir.filePath(helperFileName(SchemeRuntimeKind::Gambit)));

    qputenv("ZINC_EXTENSION_HOST", "/x/biwa");
    CHECK(ExtensionHostClient::defaultHelperProgram() == "/x/biwa");
    CHECK(ExtensionHostClient::defaultHelperProgram(SchemeRuntimeKind::Gambit) ==
          appDir.filePath(helperFileName(SchemeRuntimeKind::Gambit)));

    qputenv("ZINC_EXTENSION_HOST_GAMBIT", "/x/gambit");
    CHECK(ExtensionHostClient::defaultHelperProgram(SchemeRuntimeKind::Gambit) == "/x/gambit");
    CHECK(ExtensionHostClient::defaultHelperProgram() == "/x/biwa");

    qputenv("ZINC_EXTENSION_HOST_GAMBIT", "");
    CHECK(ExtensionHostClient::defaultHelperProgram(SchemeRuntimeKind::Gambit) ==
          appDir.filePath(helperFileName(SchemeRuntimeKind::Gambit)));

    const auto restore = [](const char* name, const QByteArray& value) {
        if (value.isNull()) qunsetenv(name); else qputenv(name, value);
    };
    restore("ZINC_EXTENSION_HOST", oldBiwa);
    restore("ZINC_EXTENSION_HOST_GAMBIT", oldGambit);
}

TEST_CASE("REPL cell languages map to runtimes", "[extensions][runtime]") {
    CHECK(replRuntimeForLanguage("zinc-repl") == SchemeRuntimeKind::Biwa);
    CHECK(replRuntimeForLanguage("zinc-repl-gambit") == SchemeRuntimeKind::Gambit);
    CHECK_FALSE(replRuntimeForLanguage("scheme").has_value());
    CHECK_FALSE(replRuntimeForLanguage("").has_value());
    CHECK_FALSE(replRuntimeForLanguage("Zinc-Repl").has_value());
    for (auto kind : {SchemeRuntimeKind::Biwa, SchemeRuntimeKind::Gambit}) {
        CHECK(replRuntimeForLanguage(replLanguageFor(kind)) == kind);
    }
    CHECK(replLanguageFor(SchemeRuntimeKind::Biwa) == "zinc-repl");
}
