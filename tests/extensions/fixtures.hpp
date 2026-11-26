#pragma once

#include "extensions/ExtensionManifest.hpp"
#include "extensions/ExtensionProtocol.hpp"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include "catch_qt.hpp"

#include <catch2/catch_test_macros.hpp>

namespace zinc::extensions::test {

inline QString fixturePath(const QString& relative) {
    return QStringLiteral(ZINC_EXTENSION_FIXTURES_DIR "/") + relative;
}

inline QByteArray readFixture(const QString& relative) {
    QFile file(fixturePath(relative));
    REQUIRE(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

inline QJsonObject readFixtureObject(const QString& relative) {
    const QJsonDocument doc = QJsonDocument::fromJson(readFixture(relative));
    REQUIRE(doc.isObject());
    return doc.object();
}

// A run request for a fixture package command, as the app will build it.
inline RunRequest fixtureRequest(const QString& package, const QString& command,
                                 const QString& selection) {
    const auto manifest = parseManifest(readFixture(package + QStringLiteral("/manifest.json")));
    REQUIRE(manifest.is_ok());
    const Manifest& m = manifest.unwrap();
    QStringList capabilities;
    for (const auto& c : m.commands) {
        if (c.id == command) capabilities = c.capabilities;
    }
    RunRequest request;
    request.packageId = m.id;
    request.entry = m.entry;
    request.source = QString::fromUtf8(readFixture(package + QStringLiteral("/") + m.entry));
    request.command = command;
    request.capabilities = capabilities;
    request.input = buildCommandInput(command, capabilities, selection);
    return request;
}

// A request running inline Scheme source with the given capabilities.
inline RunRequest sourceRequest(const QString& source, const QString& command,
                                const QStringList& capabilities, const QString& selection = {}) {
    RunRequest request;
    request.packageId = QStringLiteral("org.example.test");
    request.entry = QStringLiteral("main.scm");
    request.source = source;
    request.command = command;
    request.capabilities = capabilities;
    request.input = buildCommandInput(command, capabilities, selection);
    return request;
}

}  // namespace zinc::extensions::test
