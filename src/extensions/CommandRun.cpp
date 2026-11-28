#include "extensions/CommandRun.hpp"

#include "extensions/UiSchema.hpp"

#include <algorithm>

namespace zinc::extensions {

int commandTimeoutMs(SchemeRuntimeKind runtime) {
    return runtime == SchemeRuntimeKind::Gambit ? 10000 : limits::kDefaultTimeoutMs;
}

RunRequest buildCommandRequest(const CommandSpec& spec, const QString& source,
                               const QString& selection, const QString& initPath,
                               const QJsonObject& dialog) {
    RunRequest request;
    request.packageId = spec.packageId;
    request.entry = spec.entry;
    request.source = source;
    request.command = spec.commandId;
    request.capabilities = spec.capabilities;
    request.input = buildCommandInput(spec.commandId, spec.capabilities, selection, dialog);
    request.timeoutMs = commandTimeoutMs(spec.runtime);
    if (spec.runtime == SchemeRuntimeKind::Gambit) {
        request.initPath = initPath;
    }
    return request;
}

StaleReason checkTarget(const CommandTarget& captured, const LiveTarget& live) {
    if (live.pageId != captured.pageId) return StaleReason::PageChanged;
    if (live.generation != captured.generation) return StaleReason::EditorReloaded;
    if (!live.editable) return StaleReason::NotWritable;
    if (live.anchorId != captured.anchorId || live.textAtRange != captured.text) {
        return StaleReason::SelectionChanged;
    }
    // A caret (empty range) has no text to compare, so it must not have moved.
    if (captured.text.isEmpty() && live.selectionStart != captured.start) {
        return StaleReason::SelectionChanged;
    }
    return StaleReason::Fresh;
}

QString staleReasonId(StaleReason reason) {
    switch (reason) {
    case StaleReason::Fresh: return QStringLiteral("fresh");
    case StaleReason::PageChanged: return QStringLiteral("page-changed");
    case StaleReason::EditorReloaded: return QStringLiteral("editor-reloaded");
    case StaleReason::SelectionChanged: return QStringLiteral("selection-changed");
    case StaleReason::NotWritable: return QStringLiteral("not-writable");
    }
    return QStringLiteral("fresh");
}

namespace {

Disposition failed(const QString& code) {
    Disposition d;
    d.kind = DispositionKind::Failed;
    d.code = code;
    return d;
}

Disposition payloadDisposition(DispositionKind kind, const QJsonObject& payload) {
    Disposition d;
    d.kind = kind;
    d.payload = payload;
    return d;
}

// One already validated result against what the command and its package declare.
Disposition decidePart(const CommandResult& result, const CommandSpec& spec,
                       const CommandTarget& captured) {
    switch (result.kind) {
    case ResultKind::Message: {
        Disposition d;
        d.kind = DispositionKind::ShowMessage;
        d.text = result.text;
        return d;
    }
    case ResultKind::ReplaceSelection: {
        if (!spec.allows(kCapSelectionReplace) || !captured.editable) {
            return failed(codes::kUnauthorizedResult);
        }
        Disposition d;
        d.kind = DispositionKind::ApplyReplace;
        d.text = result.text;
        return d;
    }
    case ResultKind::ShowDialog:
        return spec.allows(kCapUiDialog) ? payloadDisposition(DispositionKind::ShowDialog, result.payload)
                                         : failed(codes::kUnauthorizedResult);
    case ResultKind::UpdatePanel: {
        const auto buttons = panelButtonCommands(result.payload);
        const bool ownsButtons = std::all_of(buttons.cbegin(), buttons.cend(), [&](const QString& command) {
            return spec.commandIds.contains(command);
        });
        const bool ownsPanel = spec.panelIds.contains(result.payload.value(QStringLiteral("panel")).toString());
        return spec.allows(kCapUiPanel) && ownsPanel && ownsButtons
            ? payloadDisposition(DispositionKind::UpdatePanel, result.payload)
            : failed(codes::kUnauthorizedResult);
    }
    case ResultKind::SetStatus:
        return spec.allows(kCapUiStatusBar) && spec.statusIds.contains(result.payload.value(QStringLiteral("item")).toString())
            ? payloadDisposition(DispositionKind::SetStatus, result.payload)
            : failed(codes::kUnauthorizedResult);
    case ResultKind::Effects:
        break;  // resultParts() has flattened these
    }
    return failed(codes::kMalformedResult);
}

}  // namespace

QList<Disposition> decideAll(const RunOutcome& outcome, const CommandSpec& spec,
                             const CommandTarget& captured) {
    if (!outcome.ok()) {
        const ExtensionError error = outcome.error.value_or(ExtensionError{});
        if (error.code == codes::kCancelled) {
            return {Disposition{DispositionKind::Dropped, {}, {}, {}, {}}};
        }
        Disposition d;
        d.kind = DispositionKind::Failed;
        d.code = error.code;
        d.detail = error.message;
        return {d};
    }
    QList<Disposition> out;
    for (const CommandResult& part : resultParts(*outcome.result)) {
        const Disposition d = decidePart(part, spec, captured);
        if (d.kind == DispositionKind::Failed) {
            return {d};  // zero effects
        }
        out.append(d);
    }
    return out;
}

Disposition decideOutcome(const RunOutcome& outcome, const CommandSpec& spec,
                          const CommandTarget& captured) {
    const QList<Disposition> all = decideAll(outcome, spec, captured);
    return all.isEmpty() ? Disposition{} : all.first();
}

}  // namespace zinc::extensions
