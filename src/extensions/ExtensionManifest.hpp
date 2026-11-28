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

struct Contributions {
    QList<ToolbarContribution> toolbar;
    QList<ContextMenuContribution> contextMenu;
    QList<StatusBarContribution> statusBar;
    QList<PanelContribution> panels;

    bool empty() const {
        return toolbar.isEmpty() && contextMenu.isEmpty() && statusBar.isEmpty() && panels.isEmpty();
    }
    bool operator==(const Contributions&) const = default;
};

inline constexpr int kMaxToolbarItems = 8;
inline constexpr int kMaxContextMenuItems = 8;
inline constexpr int kMaxStatusItems = 4;
inline constexpr int kMaxPanels = 4;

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

}  // namespace zinc::extensions
