#include "extensions/UiSchema.hpp"

#include "extensions/ExtensionProtocol.hpp"

#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace zinc::extensions {

namespace {

using Check = std::optional<QString>;

qsizetype bytes(const QString& s) { return s.toUtf8().size(); }

bool hasOnly(const QJsonObject& object, const QSet<QString>& allowed) {
    const QStringList keys = object.keys();
    return std::all_of(keys.cbegin(), keys.cend(), [&](const QString& k) { return allowed.contains(k); });
}

bool validId(const QString& id) {
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9]+(?:-[a-z0-9]+)*$"));
    return bytes(id) <= limits::kMaxUiIdBytes && pattern.match(id).hasMatch();
}

// A required string field of at most `maxBytes`.
Check requireString(const QJsonObject& object, const QString& key, qsizetype maxBytes, QString* out = nullptr) {
    const QJsonValue value = object.value(key);
    if (!value.isString()) {
        return QStringLiteral("%1 must be a string").arg(key);
    }
    if (bytes(value.toString()) > maxBytes) {
        return QStringLiteral("%1 is too long").arg(key);
    }
    if (out) {
        *out = value.toString();
    }
    return std::nullopt;
}

Check requireId(const QJsonObject& object, const QString& key, QString* out = nullptr) {
    const QJsonValue value = object.value(key);
    if (!value.isString() || !validId(value.toString())) {
        return QStringLiteral("%1 must be a lowercase ID such as \"side-panel\"").arg(key);
    }
    if (out) {
        *out = value.toString();
    }
    return std::nullopt;
}

// A required array of at most `maxCount` entries.
Check requireArray(const QJsonObject& object, const QString& key, int maxCount, QJsonArray* out) {
    const QJsonValue value = object.value(key);
    if (!value.isArray()) {
        return QStringLiteral("%1 must be an array").arg(key);
    }
    if (value.toArray().size() > maxCount) {
        return QStringLiteral("%1 has too many entries").arg(key);
    }
    *out = value.toArray();
    return std::nullopt;
}

Check validateStringArray(const QJsonArray& array, qsizetype maxBytes, const QString& what) {
    for (const QJsonValue& item : array) {
        if (!item.isString() || bytes(item.toString()) > maxBytes) {
            return QStringLiteral("%1 must be short strings").arg(what);
        }
    }
    return std::nullopt;
}

Check validateTextElement(const QJsonObject& e) {
    if (!hasOnly(e, {"type", "text"})) {
        return QStringLiteral("unknown field in a text element");
    }
    return requireString(e, QStringLiteral("text"), limits::kMaxUiTextBytes);
}

Check validateInputElement(const QJsonObject& e, QSet<QString>& ids) {
    if (!hasOnly(e, {"type", "id", "label", "default", "multiline"})) {
        return QStringLiteral("unknown field in an input element");
    }
    QString id;
    if (auto err = requireId(e, QStringLiteral("id"), &id)) return err;
    if (ids.contains(id)) return QStringLiteral("element ID \"%1\" used twice").arg(id);
    ids.insert(id);
    if (auto err = requireString(e, QStringLiteral("label"), limits::kMaxUiLabelBytes)) return err;
    if (e.contains(QStringLiteral("default"))) {
        if (auto err = requireString(e, QStringLiteral("default"), limits::kMaxUiTextBytes)) return err;
    }
    if (e.contains(QStringLiteral("multiline")) && !e.value(QStringLiteral("multiline")).isBool()) {
        return QStringLiteral("multiline must be a boolean");
    }
    return std::nullopt;
}

Check validateChoiceElement(const QJsonObject& e, QSet<QString>& ids) {
    if (!hasOnly(e, {"type", "id", "label", "options", "default"})) {
        return QStringLiteral("unknown field in a choice element");
    }
    QString id;
    if (auto err = requireId(e, QStringLiteral("id"), &id)) return err;
    if (ids.contains(id)) return QStringLiteral("element ID \"%1\" used twice").arg(id);
    ids.insert(id);
    if (auto err = requireString(e, QStringLiteral("label"), limits::kMaxUiLabelBytes)) return err;
    QJsonArray options;
    if (auto err = requireArray(e, QStringLiteral("options"), limits::kMaxChoiceOptions, &options)) return err;
    if (options.isEmpty()) return QStringLiteral("a choice needs at least one option");
    if (auto err = validateStringArray(options, limits::kMaxUiCellBytes, QStringLiteral("options"))) return err;
    if (e.contains(QStringLiteral("default"))) {
        const QJsonValue d = e.value(QStringLiteral("default"));
        if (!d.isString() || !options.contains(d)) return QStringLiteral("default must be one of the options");
    }
    return std::nullopt;
}

Check validateCheckboxElement(const QJsonObject& e, QSet<QString>& ids) {
    if (!hasOnly(e, {"type", "id", "label", "default"})) {
        return QStringLiteral("unknown field in a checkbox element");
    }
    QString id;
    if (auto err = requireId(e, QStringLiteral("id"), &id)) return err;
    if (ids.contains(id)) return QStringLiteral("element ID \"%1\" used twice").arg(id);
    ids.insert(id);
    if (auto err = requireString(e, QStringLiteral("label"), limits::kMaxUiLabelBytes)) return err;
    if (e.contains(QStringLiteral("default")) && !e.value(QStringLiteral("default")).isBool()) {
        return QStringLiteral("default must be a boolean");
    }
    return std::nullopt;
}

Check validateListElement(const QJsonObject& e) {
    if (!hasOnly(e, {"type", "items"})) return QStringLiteral("unknown field in a list element");
    QJsonArray items;
    if (auto err = requireArray(e, QStringLiteral("items"), limits::kMaxListItems, &items)) return err;
    return validateStringArray(items, limits::kMaxUiCellBytes, QStringLiteral("items"));
}

Check validateTableElement(const QJsonObject& e) {
    if (!hasOnly(e, {"type", "columns", "rows"})) return QStringLiteral("unknown field in a table element");
    QJsonArray columns;
    if (auto err = requireArray(e, QStringLiteral("columns"), limits::kMaxTableColumns, &columns)) return err;
    if (columns.isEmpty()) return QStringLiteral("a table needs at least one column");
    if (auto err = validateStringArray(columns, limits::kMaxUiCellBytes, QStringLiteral("columns"))) return err;
    QJsonArray rows;
    if (auto err = requireArray(e, QStringLiteral("rows"), limits::kMaxTableRows, &rows)) return err;
    for (const QJsonValue& row : rows) {
        if (!row.isArray() || row.toArray().size() != columns.size()) {
            return QStringLiteral("every table row needs one cell per column");
        }
        if (auto err = validateStringArray(row.toArray(), limits::kMaxUiCellBytes, QStringLiteral("cells"))) return err;
    }
    return std::nullopt;
}

Check validateButtonElement(const QJsonObject& e) {
    if (!hasOnly(e, {"type", "label", "command"})) return QStringLiteral("unknown field in a button element");
    if (auto err = requireString(e, QStringLiteral("label"), limits::kMaxUiLabelBytes)) return err;
    return requireId(e, QStringLiteral("command"));
}

Check validateElements(const QJsonArray& elements, bool inDialog) {
    QSet<QString> ids;
    for (const QJsonValue& value : elements) {
        if (!value.isObject()) return QStringLiteral("every element must be an object");
        const QJsonObject e = value.toObject();
        const QString type = e.value(QStringLiteral("type")).toString();
        Check err;
        if (type == QLatin1String("text")) {
            err = validateTextElement(e);
        } else if (inDialog && type == QLatin1String("input")) {
            err = validateInputElement(e, ids);
        } else if (inDialog && type == QLatin1String("choice")) {
            err = validateChoiceElement(e, ids);
        } else if (inDialog && type == QLatin1String("checkbox")) {
            err = validateCheckboxElement(e, ids);
        } else if (!inDialog && type == QLatin1String("heading")) {
            err = validateTextElement(e);
        } else if (!inDialog && type == QLatin1String("list")) {
            err = validateListElement(e);
        } else if (!inDialog && type == QLatin1String("table")) {
            err = validateTableElement(e);
        } else if (!inDialog && type == QLatin1String("code")) {
            err = validateTextElement(e);
        } else if (!inDialog && type == QLatin1String("button")) {
            err = validateButtonElement(e);
        } else {
            return QStringLiteral("unknown element type \"%1\"").arg(type);
        }
        if (err) return err;
    }
    return std::nullopt;
}

Check validateButtons(const QJsonArray& buttons) {
    if (buttons.isEmpty()) return QStringLiteral("a dialog needs at least one button");
    QSet<QString> ids;
    for (const QJsonValue& value : buttons) {
        const QJsonObject b = value.toObject();
        if (!value.isObject() || !hasOnly(b, {"id", "label"})) return QStringLiteral("malformed dialog button");
        QString id;
        if (auto err = requireId(b, QStringLiteral("id"), &id)) return err;
        if (ids.contains(id)) return QStringLiteral("button ID \"%1\" used twice").arg(id);
        ids.insert(id);
        if (auto err = requireString(b, QStringLiteral("label"), limits::kMaxUiLabelBytes)) return err;
    }
    return std::nullopt;
}

Check checkTotalSize(const QJsonObject& result) {
    if (serializedSize(result) > limits::kMaxUiResultBytes) {
        return QStringLiteral("the result is too large");
    }
    return std::nullopt;
}

}  // namespace

qsizetype serializedSize(const QJsonObject& object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact).size();
}

Check validateShowDialog(const QJsonObject& result) {
    if (!hasOnly(result, {"kind", "title", "elements", "buttons"})) {
        return QStringLiteral("showDialog has unexpected fields");
    }
    if (auto err = requireString(result, QStringLiteral("title"), limits::kMaxUiTitleBytes)) return err;
    QJsonArray elements;
    if (auto err = requireArray(result, QStringLiteral("elements"), limits::kMaxDialogElements, &elements)) return err;
    QJsonArray buttons;
    if (auto err = requireArray(result, QStringLiteral("buttons"), limits::kMaxDialogButtons, &buttons)) return err;
    if (auto err = validateElements(elements, true)) return err;
    if (auto err = validateButtons(buttons)) return err;
    return checkTotalSize(result);
}

Check validateUpdatePanel(const QJsonObject& result) {
    if (!hasOnly(result, {"kind", "panel", "content"})) {
        return QStringLiteral("updatePanel has unexpected fields");
    }
    if (auto err = requireId(result, QStringLiteral("panel"))) return err;
    QJsonArray content;
    if (auto err = requireArray(result, QStringLiteral("content"), limits::kMaxPanelElements, &content)) return err;
    if (auto err = validateElements(content, false)) return err;
    return checkTotalSize(result);
}

Check validateSetStatus(const QJsonObject& result) {
    if (!hasOnly(result, {"kind", "item", "text"})) {
        return QStringLiteral("setStatus has unexpected fields");
    }
    if (auto err = requireId(result, QStringLiteral("item"))) return err;
    return requireString(result, QStringLiteral("text"), limits::kMaxStatusTextBytes);
}

QStringList panelButtonCommands(const QJsonObject& updatePanel) {
    QStringList commands;
    for (const QJsonValue& value : updatePanel.value(QStringLiteral("content")).toArray()) {
        const QJsonObject e = value.toObject();
        if (e.value(QStringLiteral("type")).toString() == QLatin1String("button")) {
            commands.append(e.value(QStringLiteral("command")).toString());
        }
    }
    return commands;
}

zinc::Result<QJsonObject, QString> buildDialogInput(const QJsonObject& dialog, const QString& buttonId,
                                                    const QJsonObject& values) {
    using R = zinc::Result<QJsonObject, QString>;
    const QJsonArray buttons = dialog.value(QStringLiteral("buttons")).toArray();
    const bool known = std::any_of(buttons.cbegin(), buttons.cend(), [&](const QJsonValue& b) {
        return b.toObject().value(QStringLiteral("id")).toString() == buttonId;
    });
    if (!known) {
        return R::err(QStringLiteral("unknown dialog button"));
    }
    QJsonObject out;
    for (const QJsonValue& value : dialog.value(QStringLiteral("elements")).toArray()) {
        const QJsonObject e = value.toObject();
        const QString type = e.value(QStringLiteral("type")).toString();
        const QString id = e.value(QStringLiteral("id")).toString();
        const QJsonValue given = values.value(id);
        if (type == QLatin1String("input")) {
            if (!given.isUndefined() && (!given.isString() || bytes(given.toString()) > limits::kMaxUiTextBytes)) {
                return R::err(QStringLiteral("invalid value for \"%1\"").arg(id));
            }
            out.insert(id, given.isUndefined() ? e.value(QStringLiteral("default")).toString() : given.toString());
        } else if (type == QLatin1String("choice")) {
            const QJsonArray options = e.value(QStringLiteral("options")).toArray();
            if (!given.isUndefined() && (!given.isString() || !options.contains(given))) {
                return R::err(QStringLiteral("invalid value for \"%1\"").arg(id));
            }
            out.insert(id, given.isUndefined()
                               ? (e.contains(QStringLiteral("default")) ? e.value(QStringLiteral("default"))
                                                                        : options.first())
                               : given);
        } else if (type == QLatin1String("checkbox")) {
            if (!given.isUndefined() && !given.isBool()) {
                return R::err(QStringLiteral("invalid value for \"%1\"").arg(id));
            }
            out.insert(id, given.isUndefined() ? e.value(QStringLiteral("default")).toBool(false) : given.toBool());
        }
    }
    return R::ok(QJsonObject{{QStringLiteral("button"), buttonId}, {QStringLiteral("values"), out}});
}

}  // namespace zinc::extensions
