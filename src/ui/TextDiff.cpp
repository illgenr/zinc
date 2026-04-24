#include "ui/TextDiff.hpp"
#include "core/text_diff.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

namespace zinc::ui {
namespace {

QString patch_to_json(const zinc::LinePatch& patch) {
    QJsonObject obj;

    QJsonArray repArr;
    for (const auto& replacement : patch.replacements) {
        QJsonArray inner;
        inner.append(static_cast<qint64>(replacement.line_index));
        inner.append(static_cast<qint64>(replacement.start));
        inner.append(static_cast<qint64>(replacement.delete_count));
        inner.append(QString::fromStdString(replacement.insert_text));
        repArr.append(inner);
    }
    if (!repArr.isEmpty()) {
        obj.insert(QStringLiteral("rep"), repArr);
    }

    QJsonArray insArr;
    for (const auto& [idx, lines] : patch.inserts) {
        QJsonArray inner;
        inner.append(static_cast<qint64>(idx));
        QJsonArray linesArr;
        for (const auto& line : lines) {
            linesArr.append(QString::fromStdString(line));
        }
        inner.append(linesArr);
        insArr.append(inner);
    }
    if (!insArr.isEmpty()) {
        obj.insert(QStringLiteral("ins"), insArr);
    }

    QJsonArray delArr;
    for (const size_t i : patch.deletes) {
        delArr.append(static_cast<qint64>(i));
    }
    if (!delArr.isEmpty()) {
        obj.insert(QStringLiteral("del"), delArr);
    }

    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

std::optional<zinc::LinePatch> patch_from_json(const QString& json) {
    QJsonParseError err;
    const auto doc = QJsonDocument::fromJson(json.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::nullopt;
    }

    const auto obj = doc.object();
    zinc::LinePatch patch;

    const auto repVal = obj.value(QStringLiteral("rep"));
    if (repVal.isArray()) {
        for (const auto& v : repVal.toArray()) {
            if (!v.isArray()) continue;
            const auto arr = v.toArray();
            if (arr.size() < 4) continue;
            patch.replacements.push_back(zinc::LinePatch::Replacement{
                .line_index = static_cast<size_t>(arr[0].toInteger(0)),
                .start = static_cast<size_t>(arr[1].toInteger(0)),
                .delete_count = static_cast<size_t>(arr[2].toInteger(0)),
                .insert_text = arr[3].toString().toStdString(),
            });
        }
    }

    const auto insVal = obj.value(QStringLiteral("ins"));
    if (insVal.isArray()) {
        for (const auto& v : insVal.toArray()) {
            if (!v.isArray()) continue;
            const auto arr = v.toArray();
            if (arr.size() < 2) continue;
            const size_t idx = static_cast<size_t>(arr[0].toInteger(0));
            std::vector<std::string> lines;
            if (arr[1].isArray()) {
                for (const auto& lineVal : arr[1].toArray()) {
                    lines.push_back(lineVal.toString().toStdString());
                }
            }
            patch.inserts.emplace_back(idx, std::move(lines));
        }
    }

    const auto delVal = obj.value(QStringLiteral("del"));
    if (delVal.isArray()) {
        for (const auto& v : delVal.toArray()) {
            patch.deletes.push_back(static_cast<size_t>(v.toInteger(0)));
        }
    }

    return patch;
}

} // namespace

TextDiff::TextDiff(QObject* parent) : QObject(parent) {}

TextDiff* TextDiff::create(QQmlEngine* engine, QJSEngine*) {
    return new TextDiff(engine);
}

QString TextDiff::computeContentPatch(const QString& baseMarkdown,
                                      const QString& targetMarkdown) {
    const auto base = baseMarkdown.toStdString();
    const auto target = targetMarkdown.toStdString();

    const auto patch = zinc::compute_line_patch(base, target);
    if (!patch) {
        return {};
    }

    if (patch->replacements.empty() && patch->inserts.empty() && patch->deletes.empty()) {
        return {};
    }

    return patch_to_json(*patch);
}

QString TextDiff::applyContentPatch(const QString& baseMarkdown,
                                    const QString& patchJson) {
    if (patchJson.trimmed().isEmpty()) {
        return baseMarkdown;
    }

    const auto patch = patch_from_json(patchJson);
    if (!patch) {
        return {};
    }

    const auto base = baseMarkdown.toStdString();
    const auto result = zinc::apply_line_patch(base, *patch);
    if (!result) {
        return {};
    }

    return QString::fromStdString(*result);
}

QString TextDiff::applyContentPatchStatic(const QString& baseMarkdown,
                                          const QString& patchJson) {
    TextDiff diff;
    return diff.applyContentPatch(baseMarkdown, patchJson);
}

} // namespace zinc::ui
