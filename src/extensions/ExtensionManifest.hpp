#pragma once

// manifest.json for an extension package (API version 1). Pure parsing and validation.

#include "core/result.hpp"
#include "extensions/ExtensionRuntime.hpp"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

namespace zinc::extensions {

inline constexpr qsizetype kMaxManifestBytes = 64 * 1024;
inline constexpr int kMaxCommandsPerPackage = 32;

struct ManifestCommand {
    QString id;
    QString title;
    QStringList capabilities;

    bool operator==(const ManifestCommand&) const = default;
};

struct Manifest {
    QString id;
    QString version;
    int apiVersion = 0;
    QString name;
    QString description;
    QString entry;
    SchemeRuntimeKind runtime = SchemeRuntimeKind::Biwa;  // absent in manifest.json means Biwa
    QList<ManifestCommand> commands;

    bool operator==(const Manifest&) const = default;
};

// One validation problem: a stable code and the JSON path it applies to ("$.commands[0].id").
struct ManifestIssue {
    QString code;
    QString path;
    QString message;

    bool operator==(const ManifestIssue&) const = default;
};

using ManifestIssues = QList<ManifestIssue>;

Result<Manifest, ManifestIssues> parseManifest(const QByteArray& json);

QStringList knownCapabilities();

// "org.example.sort-lines/sort"
QString qualifiedCommandId(const QString& packageId, const QString& commandId);

}  // namespace zinc::extensions
