#include "extensions/ExtensionManifest.hpp"

#include "extensions/ExtensionProtocol.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QPair>
#include <QSet>

#include <algorithm>

namespace zinc::extensions {

namespace {

const QRegularExpression kPackageIdPattern(
    QStringLiteral("^[a-z0-9]+(?:-[a-z0-9]+)*(?:\\.[a-z0-9]+(?:-[a-z0-9]+)*)+$"));
const QRegularExpression kCommandIdPattern(QStringLiteral("^[a-z0-9]+(?:-[a-z0-9]+)*$"));
const QRegularExpression kVersionPattern(
    QStringLiteral("^(0|[1-9][0-9]{0,8})\\.(0|[1-9][0-9]{0,8})\\.(0|[1-9][0-9]{0,8})$"));
const QRegularExpression kEntryPattern(QStringLiteral("^[A-Za-z0-9_-]{1,64}\\.scm$"));

constexpr qsizetype kMaxIdLength = 128;
constexpr qsizetype kMaxCommandIdLength = 64;
constexpr qsizetype kMaxTitleLength = 80;
constexpr qsizetype kMaxDescriptionLength = 500;

class Checker {
public:
    void issue(const QString& code, const QString& path, const QString& message) {
        issues.append(ManifestIssue{code, path, message});
    }

    void unknownKeys(const QJsonObject& object, const QSet<QString>& allowed, const QString& path) {
        for (const QString& key : object.keys()) {
            if (!allowed.contains(key)) {
                issue(QStringLiteral("unknown-field"), path + QStringLiteral(".") + key,
                      QStringLiteral("unknown field"));
            }
        }
    }

    QString text(const QJsonObject& object, const QString& key, const QString& path,
                 qsizetype maxLength, bool required = true) {
        const QJsonValue value = object.value(key);
        const QString at = path + QStringLiteral(".") + key;
        if (value.isUndefined() && !required) {
            return {};
        }
        if (!value.isString()) {
            issue(value.isUndefined() ? QStringLiteral("missing-field")
                                      : QStringLiteral("wrong-type"),
                  at, QStringLiteral("expected a string"));
            return {};
        }
        const QString s = value.toString();
        if (s.trimmed().isEmpty() && required) {
            issue(QStringLiteral("empty-field"), at, QStringLiteral("must not be empty"));
        } else if (s.size() > maxLength) {
            issue(QStringLiteral("too-long"), at,
                  QStringLiteral("must be at most %1 characters").arg(maxLength));
        }
        return s;
    }

    void matches(const QString& value, const QRegularExpression& pattern, const QString& code,
                 const QString& path, const QString& message) {
        if (!value.isEmpty() && !pattern.match(value).hasMatch()) {
            issue(code, path, message);
        }
    }

    ManifestIssues issues;
};

QStringList parseCapabilities(Checker& c, const QJsonValue& value, const QString& path) {
    if (!value.isArray()) {
        c.issue(value.isUndefined() ? QStringLiteral("missing-field") : QStringLiteral("wrong-type"),
                path, QStringLiteral("expected an array of capability names"));
        return {};
    }
    const QStringList known = knownCapabilities();
    QStringList out;
    const QJsonArray array = value.toArray();
    for (qsizetype i = 0; i < array.size(); ++i) {
        const QString at = QStringLiteral("%1[%2]").arg(path).arg(i);
        if (!array.at(i).isString()) {
            c.issue(QStringLiteral("wrong-type"), at, QStringLiteral("expected a string"));
            continue;
        }
        const QString cap = array.at(i).toString();
        if (!known.contains(cap)) {
            c.issue(QStringLiteral("unknown-capability"), at,
                    QStringLiteral("unknown capability \"%1\"").arg(cap));
        } else if (out.contains(cap)) {
            c.issue(QStringLiteral("duplicate-capability"), at,
                    QStringLiteral("capability listed twice"));
        } else {
            out.append(cap);
        }
    }
    return out;
}

QList<ManifestCommand> parseCommands(Checker& c, const QJsonValue& value) {
    const QString path = QStringLiteral("$.commands");
    if (!value.isArray()) {
        c.issue(value.isUndefined() ? QStringLiteral("missing-field") : QStringLiteral("wrong-type"),
                path, QStringLiteral("expected an array of commands"));
        return {};
    }
    const QJsonArray array = value.toArray();
    if (array.isEmpty() || array.size() > kMaxCommandsPerPackage) {
        c.issue(QStringLiteral("command-count"), path,
                QStringLiteral("must declare between 1 and %1 commands").arg(kMaxCommandsPerPackage));
    }
    QList<ManifestCommand> out;
    QSet<QString> seen;
    for (qsizetype i = 0; i < array.size(); ++i) {
        const QString at = QStringLiteral("%1[%2]").arg(path).arg(i);
        if (!array.at(i).isObject()) {
            c.issue(QStringLiteral("wrong-type"), at, QStringLiteral("expected an object"));
            continue;
        }
        const QJsonObject object = array.at(i).toObject();
        c.unknownKeys(object, {QStringLiteral("id"), QStringLiteral("title"),
                               QStringLiteral("capabilities")},
                      at);
        ManifestCommand command;
        command.id = c.text(object, QStringLiteral("id"), at, kMaxCommandIdLength);
        c.matches(command.id, kCommandIdPattern, QStringLiteral("invalid-command-id"),
                  at + QStringLiteral(".id"),
                  QStringLiteral("use lowercase letters, digits and single hyphens"));
        if (!command.id.isEmpty() && seen.contains(command.id)) {
            c.issue(QStringLiteral("duplicate-command-id"), at + QStringLiteral(".id"),
                    QStringLiteral("command ID used twice"));
        }
        seen.insert(command.id);
        command.title = c.text(object, QStringLiteral("title"), at, kMaxTitleLength);
        command.capabilities = parseCapabilities(c, object.value(QStringLiteral("capabilities")),
                                                 at + QStringLiteral(".capabilities"));
        out.append(command);
    }
    return out;
}


constexpr qsizetype kMaxTooltipLength = 120;
constexpr qsizetype kMaxStatusTextLength = 200;

const ManifestCommand* findCommand(const QList<ManifestCommand>& commands, const QString& id) {
    for (const auto& c : commands) {
        if (c.id == id) {
            return &c;
        }
    }
    return nullptr;
}

bool anyCommandHas(const QList<ManifestCommand>& commands, const QString& capability) {
    return std::any_of(commands.cbegin(), commands.cend(),
                       [&](const ManifestCommand& c) { return c.capabilities.contains(capability); });
}

// The array at `key` as objects (each element checked), or nothing when absent or malformed.
QList<QPair<QJsonObject, QString>> contributionObjects(Checker& c, const QJsonObject& parent,
                                                      const QString& key, int maxCount) {
    QList<QPair<QJsonObject, QString>> out;
    const QJsonValue value = parent.value(key);
    const QString path = QStringLiteral("$.contributes.") + key;
    if (value.isUndefined()) {
        return out;
    }
    if (!value.isArray()) {
        c.issue(QStringLiteral("wrong-type"), path, QStringLiteral("expected an array"));
        return out;
    }
    const QJsonArray array = value.toArray();
    if (array.size() > maxCount) {
        c.issue(QStringLiteral("too-many"), path,
                QStringLiteral("at most %1 entries are allowed").arg(maxCount));
        return out;
    }
    for (qsizetype i = 0; i < array.size(); ++i) {
        const QString at = QStringLiteral("%1[%2]").arg(path).arg(i);
        if (!array.at(i).isObject()) {
            c.issue(QStringLiteral("wrong-type"), at, QStringLiteral("expected an object"));
            continue;
        }
        out.append({array.at(i).toObject(), at});
    }
    return out;
}

QString optionalIcon(Checker& c, const QJsonObject& object, const QString& at) {
    const QJsonValue value = object.value(QStringLiteral("icon"));
    if (value.isUndefined()) {
        return {};
    }
    const QString path = at + QStringLiteral(".icon");
    if (!value.isString()) {
        c.issue(QStringLiteral("wrong-type"), path, QStringLiteral("expected a string"));
        return {};
    }
    if (iconGlyph(value.toString()).isEmpty()) {
        c.issue(QStringLiteral("invalid-icon"), path,
                QStringLiteral("use a short glyph such as an emoji, or one of: %1")
                    .arg(knownIconNames().join(QStringLiteral(", "))));
        return {};
    }
    return value.toString();
}

// The `command` field: a string naming a command of this package that declares `capability`.
QString commandRef(Checker& c, const QJsonObject& object, const QString& at,
                   const QList<ManifestCommand>& commands, const QString& capability, bool required) {
    const QJsonValue value = object.value(QStringLiteral("command"));
    const QString path = at + QStringLiteral(".command");
    if (value.isUndefined()) {
        if (required) {
            c.issue(QStringLiteral("missing-field"), path, QStringLiteral("expected a string"));
        }
        return {};
    }
    if (!value.isString()) {
        c.issue(QStringLiteral("wrong-type"), path, QStringLiteral("expected a string"));
        return {};
    }
    const ManifestCommand* command = findCommand(commands, value.toString());
    if (!command) {
        c.issue(QStringLiteral("unknown-command"), path,
                QStringLiteral("this package declares no command \"%1\"").arg(value.toString()));
    } else if (!command->capabilities.contains(capability)) {
        c.issue(QStringLiteral("capability-missing"), path,
                QStringLiteral("command \"%1\" must declare the %2 capability").arg(command->id, capability));
    }
    return value.toString();
}

QString contributionId(Checker& c, const QJsonObject& object, const QString& at, QSet<QString>& seen) {
    const QString id = c.text(object, QStringLiteral("id"), at, kMaxCommandIdLength);
    c.matches(id, kCommandIdPattern, QStringLiteral("invalid-id"), at + QStringLiteral(".id"),
              QStringLiteral("use lowercase letters, digits and single hyphens"));
    if (!id.isEmpty() && seen.contains(id)) {
        c.issue(QStringLiteral("duplicate-id"), at + QStringLiteral(".id"), QStringLiteral("ID used twice"));
    }
    seen.insert(id);
    return id;
}

constexpr qsizetype kMaxReplLabelLength = 40;
constexpr qsizetype kMaxReplLanguageLength = 32;
constexpr qsizetype kMaxReplCommandLength = 128;

const QRegularExpression kReplLanguagePattern(QStringLiteral("^[a-z0-9][a-z0-9+#.-]*$"));
const QRegularExpression kBareCommandPattern(QStringLiteral("^[A-Za-z0-9_][A-Za-z0-9_.+-]*$"));
const QRegularExpression kPathSegmentPattern(QStringLiteral("^[A-Za-z0-9_][A-Za-z0-9_.-]*$"));
const QRegularExpression kFlagPattern(QStringLiteral("^--?[A-Za-z0-9][A-Za-z0-9_.=+-]*$"));

ReplLaunchSpec parseReplLaunch(Checker& c, const QJsonValue& value, const QString& at) {
    ReplLaunchSpec launch;
    if (!value.isObject()) {
        c.issue(QStringLiteral("wrong-type"), at, QStringLiteral("expected an object"));
        return launch;
    }
    const QJsonObject object = value.toObject();
    c.unknownKeys(object, {QStringLiteral("command"), QStringLiteral("args")}, at);
    launch.command = c.text(object, QStringLiteral("command"), at, kMaxReplCommandLength);
    if (!launch.command.isEmpty() && !isValidReplCommand(launch.command)) {
        c.issue(QStringLiteral("invalid-command"), at + QStringLiteral(".command"),
                QStringLiteral("use a program name such as python3, or a path inside the package "
                               "such as ./bin/adapter"));
    }
    const QJsonValue args = object.value(QStringLiteral("args"));
    if (args.isUndefined()) {
        return launch;
    }
    const QString argsAt = at + QStringLiteral(".args");
    if (!args.isArray()) {
        c.issue(QStringLiteral("wrong-type"), argsAt, QStringLiteral("expected an array of strings"));
        return launch;
    }
    const QJsonArray array = args.toArray();
    if (array.size() > kMaxReplArgs) {
        c.issue(QStringLiteral("too-many"), argsAt,
                QStringLiteral("at most %1 arguments are allowed").arg(kMaxReplArgs));
        return launch;
    }
    for (qsizetype i = 0; i < array.size(); ++i) {
        const QString argAt = QStringLiteral("%1[%2]").arg(argsAt).arg(i);
        if (!array.at(i).isString()) {
            c.issue(QStringLiteral("wrong-type"), argAt, QStringLiteral("expected a string"));
            continue;
        }
        const QString arg = array.at(i).toString();
        if (!isValidReplArg(arg)) {
            c.issue(QStringLiteral("invalid-arg"), argAt,
                    QStringLiteral("use a plain flag such as -u, or a path inside the package"));
            continue;
        }
        launch.args.append(isLiteralReplFlag(arg) ? arg : normalizedPackagePath(arg));
    }
    return launch;
}

// "protocol" (must be 1) and the per-platform "entry" map, shared by repls and language services.
void parseProtocolAndEntry(Checker& c, const QJsonObject& object, const QString& at, int& protocol_,
                           QMap<QString, ReplLaunchSpec>& entry_) {
    const QJsonValue protocol = object.value(QStringLiteral("protocol"));
    if (!protocol.isDouble() || protocol.toDouble() != protocol.toInt()) {
        c.issue(protocol.isUndefined() ? QStringLiteral("missing-field") : QStringLiteral("wrong-type"),
                at + QStringLiteral(".protocol"), QStringLiteral("expected an integer"));
    } else if (protocol.toInt() != 1) {
        c.issue(QStringLiteral("unsupported-protocol"), at + QStringLiteral(".protocol"),
                QStringLiteral("provider protocol %1 is not supported (this Zinc supports 1)")
                    .arg(protocol.toInt()));
    } else {
        protocol_ = protocol.toInt();
    }

    const QJsonValue entry = object.value(QStringLiteral("entry"));
    const QString entryAt = at + QStringLiteral(".entry");
    if (!entry.isObject()) {
        c.issue(entry.isUndefined() ? QStringLiteral("missing-field") : QStringLiteral("wrong-type"),
                entryAt, QStringLiteral("expected an object keyed by platform"));
    } else {
        const QJsonObject platforms = entry.toObject();
        const QStringList platformKeys = knownPlatformKeys();
        c.unknownKeys(platforms, QSet<QString>(platformKeys.cbegin(), platformKeys.cend()), entryAt);
        for (const QString& key : knownPlatformKeys()) {
            if (platforms.contains(key)) {
                entry_.insert(key, parseReplLaunch(c, platforms.value(key),
                                                       entryAt + QStringLiteral(".") + key));
            }
        }
        if (platforms.isEmpty()) {
            c.issue(QStringLiteral("empty-field"), entryAt,
                    QStringLiteral("name at least one of: %1")
                        .arg(knownPlatformKeys().join(QStringLiteral(", "))));
        }
    }
}

QList<ReplContribution> parseRepls(Checker& c, const QJsonObject& root, QSet<QString>& seen) {
    QList<ReplContribution> out;
    for (const auto& [object, at] :
         contributionObjects(c, root, QStringLiteral("repls"), kMaxReplsPerPackage)) {
        c.unknownKeys(object,
                      {QStringLiteral("id"), QStringLiteral("label"), QStringLiteral("description"),
                       QStringLiteral("language"), QStringLiteral("protocol"), QStringLiteral("entry")},
                      at);
        ReplContribution repl;
        repl.id = contributionId(c, object, at, seen);
        if (reservedReplProviderIds().contains(repl.id)) {
            c.issue(QStringLiteral("reserved-id"), at + QStringLiteral(".id"),
                    QStringLiteral("\"%1\" names a built-in runtime").arg(repl.id));
        }
        repl.label = c.text(object, QStringLiteral("label"), at, kMaxReplLabelLength);
        repl.description = c.text(object, QStringLiteral("description"), at, kMaxTooltipLength, false);
        repl.language = c.text(object, QStringLiteral("language"), at, kMaxReplLanguageLength, false);
        c.matches(repl.language, kReplLanguagePattern, QStringLiteral("invalid-language"),
                  at + QStringLiteral(".language"),
                  QStringLiteral("use lowercase letters, digits and - + # ."));

        parseProtocolAndEntry(c, object, at, repl.protocol, repl.entry);
        out.append(repl);
    }
    return out;
}

QList<LanguageServiceContribution> parseLanguageServices(Checker& c, const QJsonObject& root,
                                                        QSet<QString>& seen) {
    QList<LanguageServiceContribution> out;
    for (const auto& [object, at] :
         contributionObjects(c, root, QStringLiteral("languageServices"), kMaxLanguageServicesPerPackage)) {
        c.unknownKeys(object,
                      {QStringLiteral("id"), QStringLiteral("label"), QStringLiteral("description"),
                       QStringLiteral("fences"), QStringLiteral("protocol"), QStringLiteral("entry")},
                      at);
        LanguageServiceContribution service;
        service.id = contributionId(c, object, at, seen);
        if (reservedReplProviderIds().contains(service.id)) {
            c.issue(QStringLiteral("reserved-id"), at + QStringLiteral(".id"),
                    QStringLiteral("\"%1\" names a built-in runtime").arg(service.id));
        }
        service.label = c.text(object, QStringLiteral("label"), at, kMaxReplLabelLength);
        service.description = c.text(object, QStringLiteral("description"), at, kMaxTooltipLength, false);

        const QJsonValue fences = object.value(QStringLiteral("fences"));
        const QString fencesAt = at + QStringLiteral(".fences");
        if (!fences.isArray()) {
            c.issue(fences.isUndefined() ? QStringLiteral("missing-field") : QStringLiteral("wrong-type"),
                    fencesAt, QStringLiteral("expected an array of REPL fences"));
        } else if (fences.toArray().isEmpty()) {
            c.issue(QStringLiteral("empty-field"), fencesAt, QStringLiteral("name at least one fence"));
        } else if (fences.toArray().size() > kMaxServiceFences) {
            c.issue(QStringLiteral("too-many"), fencesAt,
                    QStringLiteral("at most %1 fences are allowed").arg(kMaxServiceFences));
        } else {
            const QJsonArray array = fences.toArray();
            for (qsizetype i = 0; i < array.size(); ++i) {
                const QString fenceAt = QStringLiteral("%1[%2]").arg(fencesAt).arg(i);
                if (!array.at(i).isString()) {
                    c.issue(QStringLiteral("wrong-type"), fenceAt, QStringLiteral("expected a string"));
                } else if (!isValidServiceFence(array.at(i).toString())) {
                    c.issue(QStringLiteral("invalid-fence"), fenceAt,
                            QStringLiteral("expected zinc-repl, zinc-repl-gambit or zinc-repl:<package>/<provider>"));
                } else if (service.fences.contains(array.at(i).toString())) {
                    c.issue(QStringLiteral("duplicate-fence"), fenceAt, QStringLiteral("fence listed twice"));
                } else {
                    service.fences.append(array.at(i).toString());
                }
            }
        }
        parseProtocolAndEntry(c, object, at, service.protocol, service.entry);
        out.append(service);
    }
    return out;
}

Contributions parseContributions(Checker& c, const QJsonValue& value, const QList<ManifestCommand>& commands,
                                 int apiVersion) {
    Contributions out;
    if (value.isUndefined()) {
        return out;
    }
    if (!value.isObject()) {
        c.issue(QStringLiteral("wrong-type"), QStringLiteral("$.contributes"), QStringLiteral("expected an object"));
        return out;
    }
    const QJsonObject root = value.toObject();
    QSet<QString> allowed{QStringLiteral("toolbar"), QStringLiteral("contextMenu"),
                          QStringLiteral("statusBar"), QStringLiteral("panels")};
    if (apiVersion >= kManifestApiVersion2) {
        allowed.insert(QStringLiteral("repls"));
        allowed.insert(QStringLiteral("languageServices"));
    }
    c.unknownKeys(root, allowed, QStringLiteral("$.contributes"));
    if (apiVersion >= kManifestApiVersion2) {
        // Repls and language services share one id namespace.
        QSet<QString> providerIds;
        out.repls = parseRepls(c, root, providerIds);
        out.languageServices = parseLanguageServices(c, root, providerIds);
    }

    for (const auto& [object, at] : contributionObjects(c, root, QStringLiteral("toolbar"), kMaxToolbarItems)) {
        c.unknownKeys(object, {QStringLiteral("command"), QStringLiteral("icon"), QStringLiteral("tooltip")}, at);
        ToolbarContribution item;
        item.command = commandRef(c, object, at, commands, kCapUiToolbar, true);
        item.icon = optionalIcon(c, object, at);
        item.tooltip = c.text(object, QStringLiteral("tooltip"), at, kMaxTooltipLength, false);
        out.toolbar.append(item);
    }

    for (const auto& [object, at] :
         contributionObjects(c, root, QStringLiteral("contextMenu"), kMaxContextMenuItems)) {
        c.unknownKeys(object, {QStringLiteral("command"), QStringLiteral("when")}, at);
        ContextMenuContribution item;
        item.command = commandRef(c, object, at, commands, kCapUiContextMenu, true);
        item.when = QStringLiteral("always");
        if (const QJsonValue when = object.value(QStringLiteral("when")); !when.isUndefined()) {
            if (!when.isString()) {
                c.issue(QStringLiteral("wrong-type"), at + QStringLiteral(".when"), QStringLiteral("expected a string"));
            } else if (when.toString() != QLatin1String("selection") && when.toString() != QLatin1String("always")) {
                c.issue(QStringLiteral("invalid-when"), at + QStringLiteral(".when"),
                        QStringLiteral("expected \"selection\" or \"always\""));
            } else {
                item.when = when.toString();
            }
        }
        out.contextMenu.append(item);
    }

    QSet<QString> statusIds;
    for (const auto& [object, at] : contributionObjects(c, root, QStringLiteral("statusBar"), kMaxStatusItems)) {
        c.unknownKeys(object, {QStringLiteral("id"), QStringLiteral("text"), QStringLiteral("command")}, at);
        StatusBarContribution item;
        item.id = contributionId(c, object, at, statusIds);
        item.text = c.text(object, QStringLiteral("text"), at, kMaxStatusTextLength);
        item.command = commandRef(c, object, at, commands, kCapUiStatusBar, false);
        if (!anyCommandHas(commands, kCapUiStatusBar)) {
            c.issue(QStringLiteral("capability-missing"), at,
                    QStringLiteral("a status item needs a command with the %1 capability").arg(kCapUiStatusBar));
        }
        out.statusBar.append(item);
    }

    QSet<QString> panelIds;
    for (const auto& [object, at] : contributionObjects(c, root, QStringLiteral("panels"), kMaxPanels)) {
        c.unknownKeys(object, {QStringLiteral("id"), QStringLiteral("title"), QStringLiteral("icon")}, at);
        PanelContribution item;
        item.id = contributionId(c, object, at, panelIds);
        item.title = c.text(object, QStringLiteral("title"), at, kMaxTitleLength);
        item.icon = optionalIcon(c, object, at);
        if (!anyCommandHas(commands, kCapUiPanel)) {
            c.issue(QStringLiteral("capability-missing"), at,
                    QStringLiteral("a panel needs a command with the %1 capability").arg(kCapUiPanel));
        }
        out.panels.append(item);
    }
    return out;
}

}  // namespace

QStringList knownCapabilities() {
    return {kCapSelectionRead,  kCapSelectionReplace, kCapUiToolbar,
            kCapUiContextMenu,  kCapUiStatusBar,      kCapUiPanel,
            kCapUiDialog,       kCapWorkspaceRead,    kCapWorkspaceWrite,
            kCapDocumentRead,   kCapDocumentWrite,    kCapContextRead,
            kCapUiNavigate};
}

namespace {

struct NamedIcon {
    const char* name;
    const char16_t* glyph;
};

// Drawn by Zinc as text; there is no image loading from extensions.
const NamedIcon kIcons[] = {
    {"extension", u"\U0001F9E9"}, {"run", u"\u25B6"},   {"edit", u"\u270E"},   {"list", u"\u2630"},
    {"table", u"\u25A6"},     {"search", u"\U0001F50D"}, {"info", u"\u2139"}, {"star", u"\u2605"},
    {"tag", u"\U0001F3F7"},   {"code", u"</>"},        {"settings", u"\u2699"}, {"check", u"\u2713"},
    {"sort", u"\u21C5"},      {"calc", u"\u2211"},
};

bool looksLikeName(const QString& icon) {
    static const QRegularExpression pattern(QStringLiteral("^[a-z][a-z0-9-]*$"));
    return pattern.match(icon).hasMatch();
}

}  // namespace

QStringList knownIconNames() {
    QStringList names;
    for (const auto& icon : kIcons) {
        names.append(QString::fromLatin1(icon.name));
    }
    return names;
}

QString iconGlyph(const QString& icon) {
    if (icon.isEmpty()) {
        return {};
    }
    if (looksLikeName(icon)) {
        for (const auto& known : kIcons) {
            if (icon == QLatin1String(known.name)) {
                return QString::fromUtf16(known.glyph);
            }
        }
        return {};
    }
    // A short glyph: not a path, a URL or a file name, and (nearly) no ASCII letters or digits.
    if (icon.size() > 8 || icon.contains(QLatin1Char('/')) || icon.contains(QLatin1Char('\\'))
        || icon.contains(QLatin1Char(':')) || icon.contains(QLatin1Char('.'))) {
        return {};
    }
    qsizetype ascii = 0;
    for (const QChar c : icon) {
        if (c.unicode() < 0x20 || c.unicode() == 0x7F) {
            return {};
        }
        if (c.unicode() < 0x80 && c.isLetterOrNumber()) {
            ++ascii;
        }
    }
    return ascii <= 2 ? icon : QString();
}

bool isValidContributionId(const QString& id) {
    return id.size() <= kMaxCommandIdLength && kCommandIdPattern.match(id).hasMatch();
}

QString qualifiedCommandId(const QString& packageId, const QString& commandId) {
    return packageId + QLatin1Char('/') + commandId;
}

QStringList knownPlatformKeys() {
    return {QStringLiteral("linux"), QStringLiteral("macos"), QStringLiteral("windows")};
}

QString currentPlatformKey() {
#if defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("macos");
#elif defined(Q_OS_LINUX)
    return QStringLiteral("linux");
#else
    return {};
#endif
}

QStringList reservedReplProviderIds() {
    return {schemeRuntimeId(SchemeRuntimeKind::Biwa), schemeRuntimeId(SchemeRuntimeKind::Gambit)};
}

QString qualifiedReplId(const QString& packageId, const QString& providerId) {
    return packageId + QLatin1Char('/') + providerId;
}

QString externalReplFence(const QString& packageId, const QString& providerId) {
    return QStringLiteral("zinc-repl:") + qualifiedReplId(packageId, providerId);
}

bool isReservedReplFence(const QString& fence) {
    return fence == replLanguageFor(SchemeRuntimeKind::Biwa)
           || fence == replLanguageFor(SchemeRuntimeKind::Gambit)
           || fence.startsWith(QLatin1String("zinc-repl:")) || fence.startsWith(QLatin1String("zinc-repl-"));
}

QString normalizedPackagePath(const QString& path) {
    QString rest = path;
    if (rest.startsWith(QLatin1String("./"))) {
        rest = rest.mid(2);
    }
    if (rest.isEmpty() || rest.size() > kMaxReplCommandLength) {
        return {};
    }
    for (const QString& segment : rest.split(QLatin1Char('/'))) {
        if (!kPathSegmentPattern.match(segment).hasMatch() || segment.contains(QLatin1String(".."))) {
            return {};
        }
    }
    return rest;
}

bool isPackageRelativeCommand(const QString& command) {
    return command.contains(QLatin1Char('/'));
}

bool isValidServiceFence(const QString& fence) {
    if (fence == QLatin1String("zinc-repl") || fence == QLatin1String("zinc-repl-gambit")) {
        return true;
    }
    static const QLatin1String prefix("zinc-repl:");
    if (!fence.startsWith(prefix) || fence.size() > 160) {
        return false;
    }
    const QString rest = fence.mid(prefix.size());
    const qsizetype slash = rest.indexOf(QLatin1Char('/'));
    if (slash <= 0 || slash == rest.size() - 1 || rest.indexOf(QLatin1Char('/'), slash + 1) >= 0) {
        return false;
    }
    return kPackageIdPattern.match(rest.left(slash)).hasMatch()
           && kCommandIdPattern.match(rest.mid(slash + 1)).hasMatch();
}

bool isValidReplCommand(const QString& command) {
    if (command.isEmpty() || command.size() > kMaxReplCommandLength) {
        return false;
    }
    if (isPackageRelativeCommand(command)) {
        return !normalizedPackagePath(command).isEmpty();
    }
    return kBareCommandPattern.match(command).hasMatch() && !command.contains(QLatin1String(".."));
}

bool isLiteralReplFlag(const QString& arg) {
    return arg.size() <= 64 && kFlagPattern.match(arg).hasMatch() && !arg.contains(QLatin1String(".."));
}

bool isValidReplArg(const QString& arg) {
    return isLiteralReplFlag(arg) || (!arg.startsWith(QLatin1Char('-')) && !normalizedPackagePath(arg).isEmpty());
}

static SchemeRuntimeKind parseRuntime(Checker& c, const QJsonValue& value) {
    if (value.isUndefined()) {
        return SchemeRuntimeKind::Biwa;
    }
    const auto kind = value.isString() ? parseSchemeRuntimeId(value.toString()) : std::nullopt;
    if (!kind) {
        c.issue(QStringLiteral("unsupported-runtime"), QStringLiteral("$.runtime"),
                QStringLiteral("expected \"biwa\" or \"gambit\""));
        return SchemeRuntimeKind::Biwa;
    }
    return *kind;
}

Result<Manifest, ManifestIssues> parseManifest(const QByteArray& json) {
    using R = Result<Manifest, ManifestIssues>;
    const auto single = [](const QString& code, const QString& message) {
        return R::err(ManifestIssues{ManifestIssue{code, QStringLiteral("$"), message}});
    };
    if (json.size() > kMaxManifestBytes) {
        return single(QStringLiteral("too-large"), QStringLiteral("manifest.json is too large"));
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return single(QStringLiteral("invalid-json"),
                      QStringLiteral("invalid JSON at offset %1: %2")
                          .arg(parseError.offset)
                          .arg(parseError.errorString()));
    }
    if (!doc.isObject()) {
        return single(QStringLiteral("wrong-type"), QStringLiteral("expected a JSON object"));
    }

    const QJsonObject root = doc.object();
    const QString at = QStringLiteral("$");
    Checker c;
    c.unknownKeys(root, {QStringLiteral("id"), QStringLiteral("version"),
                         QStringLiteral("apiVersion"), QStringLiteral("name"),
                         QStringLiteral("description"), QStringLiteral("entry"),
                         QStringLiteral("commands"), QStringLiteral("runtime"),
                         QStringLiteral("contributes")},
                  at);

    Manifest manifest;
    const QJsonValue api = root.value(QStringLiteral("apiVersion"));
    if (!api.isDouble() || api.toDouble() != api.toInt()) {
        c.issue(api.isUndefined() ? QStringLiteral("missing-field") : QStringLiteral("wrong-type"),
                QStringLiteral("$.apiVersion"), QStringLiteral("expected an integer"));
    } else if (api.toInt() != kManifestApiVersion1 && api.toInt() != kManifestApiVersion2) {
        // Stop here: other fields are interpreted by the API version.
        return single(QStringLiteral("unsupported-api"),
                      QStringLiteral("apiVersion %1 is not supported (this Zinc supports %2 and %3)")
                          .arg(api.toInt())
                          .arg(kManifestApiVersion1)
                          .arg(kManifestApiVersion2));
    }
    manifest.apiVersion = api.toInt();

    manifest.id = c.text(root, QStringLiteral("id"), at, kMaxIdLength);
    c.matches(manifest.id, kPackageIdPattern, QStringLiteral("invalid-id"), QStringLiteral("$.id"),
              QStringLiteral("use a lowercase reverse-domain ID such as org.example.tools"));
    manifest.version = c.text(root, QStringLiteral("version"), at, 32);
    c.matches(manifest.version, kVersionPattern, QStringLiteral("invalid-version"),
              QStringLiteral("$.version"), QStringLiteral("use MAJOR.MINOR.PATCH"));
    manifest.name = c.text(root, QStringLiteral("name"), at, kMaxTitleLength);
    manifest.description =
        c.text(root, QStringLiteral("description"), at, kMaxDescriptionLength, false);
    // A v2 package that has neither "entry" nor "commands" is provider-only.
    const bool providerOnly = manifest.apiVersion >= kManifestApiVersion2
                              && !root.contains(QStringLiteral("entry"))
                              && !root.contains(QStringLiteral("commands"));
    if (!providerOnly) {
        manifest.entry = c.text(root, QStringLiteral("entry"), at, 64);
        c.matches(manifest.entry, kEntryPattern, QStringLiteral("invalid-entry"),
                  QStringLiteral("$.entry"), QStringLiteral("must name a .scm file in the package folder"));
        manifest.commands = parseCommands(c, root.value(QStringLiteral("commands")));
    }
    manifest.runtime = parseRuntime(c, root.value(QStringLiteral("runtime")));
    manifest.contributes = parseContributions(c, root.value(QStringLiteral("contributes")),
                                              manifest.commands, manifest.apiVersion);
    if (providerOnly && manifest.contributes.repls.isEmpty() && manifest.contributes.languageServices.isEmpty()) {
        c.issue(QStringLiteral("nothing-to-run"), at,
                QStringLiteral("declare \"commands\" (with \"entry\"), \"contributes.repls\" or \"contributes.languageServices\""));
    }

    if (!c.issues.isEmpty()) {
        return R::err(c.issues);
    }
    return R::ok(manifest);
}

}  // namespace zinc::extensions
