#pragma once

// manifest.json for an extension package. Pure parsing and validation.
//
// API version 1: commands run in the Scheme helper (entry + commands required).
// API version 2 (plan/language-providers.md, milestone 2): everything v1 has, plus
// "contributes.repls", language providers for REPL cells. A v2 package may be provider-only
// (neither "entry" nor "commands"), but "entry" and "commands" come together. Version 1
// manifests parse exactly as before and may not contribute repls.

#include "core/result.hpp"
#include "extensions/ExtensionRuntime.hpp"

#include <QByteArray>
#include <QList>
#include <QMap>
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

// "contributes": declarative UI contribution points. Metadata only: nothing here runs code.
struct ToolbarContribution {
    QString command;  // a command ID of this package
    QString icon;     // as written: a host icon name or a short glyph; "" = none
    QString tooltip;
    bool operator==(const ToolbarContribution&) const = default;
};

struct ContextMenuContribution {
    QString command;
    QString when;  // "selection" or "always"
    bool operator==(const ContextMenuContribution&) const = default;
};

struct StatusBarContribution {
    QString id;
    QString text;     // initial text, until a command sets another with setStatus
    QString command;  // optional: run when the item is clicked
    bool operator==(const StatusBarContribution&) const = default;
};

struct PanelContribution {
    QString id;
    QString title;
    QString icon;
    bool operator==(const PanelContribution&) const = default;
};

// How to start a provider's adapter on one platform: `command` is a bare program name looked up
// on PATH ("python3") or a path inside the package ("./bin/adapter"); each of `args` is a literal
// flag ("-u", "--quiet") or a path inside the package. Never a shell command line.
struct ReplLaunchSpec {
    QString command;
    QStringList args;
    bool operator==(const ReplLaunchSpec&) const = default;
};

// "contributes.repls": a language a REPL cell can run through an external adapter process.
struct ReplContribution {
    QString id;           // provider ID within the package, [a-z0-9-]+
    QString label;        // shown in the /repl menu and on the cell
    QString description;  // optional one-liner for the menu
    QString language;     // optional language tag ("python"), reserved for highlighting
    int protocol = 0;     // provider protocol major (ProviderProtocol.hpp); 1
    QMap<QString, ReplLaunchSpec> entry;  // platform key (knownPlatformKeys()) -> launch
    bool operator==(const ReplContribution&) const = default;
};

// "contributes.languageServices" (milestone 5, docs/language-service-protocol.md): a long-lived
// helper process that answers completion and hover for the cells of the listed REPL fences.
struct LanguageServiceContribution {
    QString id;           // service ID within the package, same namespace as repl IDs
    QString label;
    QString description;
    QStringList fences;   // 1..kMaxServiceFences REPL fences
    int protocol = 0;     // language service protocol major; 1
    QMap<QString, ReplLaunchSpec> entry;
    bool operator==(const LanguageServiceContribution&) const = default;
};

struct Contributions {
    QList<ReplContribution> repls;
    QList<LanguageServiceContribution> languageServices;
    QList<ToolbarContribution> toolbar;
    QList<ContextMenuContribution> contextMenu;
    QList<StatusBarContribution> statusBar;
    QList<PanelContribution> panels;

    bool empty() const {
        return repls.isEmpty() && languageServices.isEmpty() && toolbar.isEmpty() && contextMenu.isEmpty() && statusBar.isEmpty() && panels.isEmpty();
    }
    bool operator==(const Contributions&) const = default;
};

inline constexpr int kMaxToolbarItems = 8;
inline constexpr int kMaxContextMenuItems = 8;
inline constexpr int kMaxStatusItems = 4;
inline constexpr int kMaxPanels = 4;
inline constexpr int kMaxReplsPerPackage = 4;
inline constexpr int kMaxReplArgs = 16;
inline constexpr int kMaxLanguageServicesPerPackage = 2;
inline constexpr int kMaxServiceFences = 8;

// The manifest "apiVersion"s this Zinc reads. (The Scheme command API, kApiVersion in
// ExtensionProtocol.hpp, is still 1.)
inline constexpr int kManifestApiVersion1 = 1;
inline constexpr int kManifestApiVersion2 = 2;

struct Manifest {
    QString id;
    QString version;
    int apiVersion = 0;
    QString name;
    QString description;
    QString entry;
    SchemeRuntimeKind runtime = SchemeRuntimeKind::Biwa;  // absent in manifest.json means Biwa
    QList<ManifestCommand> commands;
    Contributions contributes;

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

// Fixed host icon names a contribution may use instead of a glyph, and the glyph each draws.
QStringList knownIconNames();
// The text to draw for `icon` (a known name or a valid glyph); "" for an empty or invalid one.
QString iconGlyph(const QString& icon);
// Valid IDs of items and panels (same shape as command IDs).
bool isValidContributionId(const QString& id);

// "org.example.sort-lines/sort"
QString qualifiedCommandId(const QString& packageId, const QString& commandId);

// ---- REPL providers --------------------------------------------------------------------------

// "linux", "macos", "windows": the keys of a provider's `entry` map.
QStringList knownPlatformKeys();
// This build's key; "" on a platform without one.
QString currentPlatformKey();

// Provider IDs a package may not use: they name Zinc's own runtimes.
QStringList reservedReplProviderIds();
// The persisted code-block language of an external provider: "zinc-repl:<packageId>/<providerId>".
// Both IDs are validated (no whitespace, no backticks), so it is a legal Markdown info string.
QString externalReplFence(const QString& packageId, const QString& providerId);
// "<packageId>/<providerId>"
QString qualifiedReplId(const QString& packageId, const QString& providerId);
// True for "zinc-repl", "zinc-repl-gambit" and anything starting "zinc-repl:" or "zinc-repl-".
bool isReservedReplFence(const QString& fence);

// "zinc-repl", "zinc-repl-gambit" or "zinc-repl:<packageId>/<providerId>" (well-formed ids).
bool isValidServiceFence(const QString& fence);

// Pure checks behind the launch rules, shared with launch-time resolution.
bool isValidReplCommand(const QString& command);   // bare program name or package-relative path
bool isPackageRelativeCommand(const QString& command);  // true when it names a file in the package
bool isValidReplArg(const QString& arg);           // literal flag or package-relative path
bool isLiteralReplFlag(const QString& arg);
// A relative path inside the package: segments of [A-Za-z0-9_][A-Za-z0-9_.-]*, optional "./"
// prefix, no "..", no absolute or drive paths, no backslashes. Returns it normalised (no "./")
// or "" when invalid.
QString normalizedPackagePath(const QString& path);

}  // namespace zinc::extensions
