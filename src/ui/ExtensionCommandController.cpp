#include "ui/ExtensionCommandController.hpp"

#include "ui/ExtensionRegistry.hpp"

#include <QCoreApplication>
#include <QFileInfo>
#include <QPointer>
#include <QQuickTextDocument>
#include <QTextCursor>
#include <QTextDocument>

#if defined(ZINC_HAS_EXTENSIONS)
#include "application/ApiError.hpp"
#include "application/BlockHandle.hpp"
#include "application/Dispatcher.hpp"
#include "extensions/ExtensionHostClient.hpp"
#include "extensions/GambitInit.hpp"
#include "extensions/UiSchema.hpp"
#include "ui/application/LiveDocumentRegistry.hpp"
#include "ui/application/ScriptApi.hpp"
#else
// ExtensionHostClient is not built without extensions, but the member's unique_ptr still needs a
// complete type where the constructor and destructor are defined.
namespace zinc::extensions {
class ExtensionHostClient {};
}  // namespace zinc::extensions
#endif

namespace zinc::ui {

using extensions::CommandSpec;
using extensions::CommandTarget;
using extensions::DispositionKind;
using extensions::LiveTarget;

ExtensionCommandController::ExtensionCommandController(QObject* parent) : QObject(parent) {}

ExtensionCommandController::~ExtensionCommandController() = default;

QObject* ExtensionCommandController::registry() const { return registry_.data(); }

void ExtensionCommandController::setRegistry(QObject* registry) {
    auto* next = qobject_cast<ExtensionRegistry*>(registry);
    if (next == registry_.data()) {
        return;
    }
    if (registry_) {
        disconnect(registry_, nullptr, this, nullptr);
    }
    registry_ = next;
    if (registry_) {
        connect(registry_, &ExtensionRegistry::extensionsChanged, this,
                &ExtensionCommandController::onRegistryChanged);
    }
    emit registryChanged();
}

bool ExtensionCommandController::available() const {
    return registry_ && registry_->available();
}

void ExtensionCommandController::setHelperProgram(const QString& runtimeId, const QString& program) {
    helperPrograms_.insert(runtimeId, program);
}

CommandTarget ExtensionCommandController::targetFromVariant(const QVariantMap& map) {
    CommandTarget target;
    target.pageId = map.value(QStringLiteral("pageId")).toString();
    target.anchorId = map.value(QStringLiteral("anchorId")).toString();
    target.text = map.value(QStringLiteral("text")).toString();
    target.start = map.value(QStringLiteral("start")).toInt();
    target.end = map.value(QStringLiteral("end")).toInt();
    target.editable = map.value(QStringLiteral("editable")).toBool();
    target.generation = map.value(QStringLiteral("generation")).toInt();
    return target;
}

LiveTarget ExtensionCommandController::liveFromVariant(const QVariantMap& map) {
    LiveTarget live;
    live.pageId = map.value(QStringLiteral("pageId")).toString();
    live.anchorId = map.value(QStringLiteral("anchorId")).toString();
    live.textAtRange = map.value(QStringLiteral("textAtRange")).toString();
    live.selectionStart = map.value(QStringLiteral("selectionStart")).toInt();
    live.editable = map.value(QStringLiteral("editable")).toBool();
    live.generation = map.value(QStringLiteral("generation")).toInt();
    return live;
}

QVariantMap ExtensionCommandController::commandVariant(const CommandSpec& spec) {
    return {{QStringLiteral("packageId"), spec.packageId},
            {QStringLiteral("commandId"), spec.commandId},
            {QStringLiteral("title"), spec.title}};
}

QString ExtensionCommandController::errorText(const QString& title, const QString& code,
                                              const QString& detail) {
    namespace codes = extensions::codes;
    if (code == codes::kTimeout) {
        return tr("“%1” took too long and was stopped.").arg(title);
    }
    if (code == codes::kHelperNotFound || code == codes::kRuntimeUnavailable) {
        return tr("“%1” could not run because the extension helper is not available.").arg(title);
    }
    if (code == codes::kMalformedResult || code == codes::kUnauthorizedResult
        || code == codes::kInvalidResult || code == codes::kCapabilityDenied
        || code == codes::kProtocolError) {
        return tr("“%1” returned a result Zinc cannot use. Nothing was changed.").arg(title);
    }
    if (code == codes::kRequestTooLarge) {
        return tr("“%1” cannot run on a selection this large.").arg(title);
    }
    if (code == codes::kBusy) {
        return tr("Too many extension commands are running. Try again in a moment.");
    }
    if (detail.isEmpty()) {
        return tr("“%1” failed. Nothing was changed.").arg(title);
    }
    return tr("“%1” failed: %2").arg(title, detail);
}

void ExtensionCommandController::emitNotice(const QString& kind, const QString& text,
                                            const QString& packageId, const QString& commandId) {
    emit notice({{QStringLiteral("kind"), kind},
                 {QStringLiteral("text"), text},
                 {QStringLiteral("packageId"), packageId},
                 {QStringLiteral("commandId"), commandId}});
}

void ExtensionCommandController::setPending(std::optional<Pending> pending) {
    const bool was = busy();
    pending_ = std::move(pending);
    if (was != busy()) {
        emit busyChanged();
    }
}

bool ExtensionCommandController::run(const QString& packageId, const QString& commandId,
                                     const QVariantMap& target) {
#if defined(ZINC_HAS_EXTENSIONS)
    if (!available()) {
        return false;
    }
    const auto spec = registry_->commandSpec(packageId, commandId);
    if (!spec) {
        emitNotice(QStringLiteral("error"), tr("That extension command is no longer available."));
        return false;
    }
    return start(*spec, targetFromVariant(target), {});
#else
    Q_UNUSED(packageId)
    Q_UNUSED(commandId)
    Q_UNUSED(target)
    return false;
#endif
}

bool ExtensionCommandController::start(const CommandSpec& spec, const CommandTarget& captured,
                                       const QJsonObject& dialogAnswer) {
#if defined(ZINC_HAS_EXTENSIONS)
    if (busy()) {
        emitNotice(QStringLiteral("info"),
                   tr("“%1” is still running.").arg(pending_->spec.title));
        return false;
    }
    const QString source = ExtensionRegistry::readEntrySource(spec);
    if (source.isEmpty()) {
        emitNotice(QStringLiteral("error"), errorText(spec.title, extensions::codes::kHelperFailed,
                                                      tr("its script could not be read")));
        return false;
    }
    if (!client_) {
        client_ = std::make_unique<extensions::ExtensionHostClient>();
    }
    const QString runtimeId = extensions::schemeRuntimeId(spec.runtime);
    client_->setHelperProgram(helperPrograms_.value(
        runtimeId, extensions::ExtensionHostClient::defaultHelperProgram(spec.runtime)));
    const QString initPath =
        spec.runtime == extensions::SchemeRuntimeKind::Gambit ? extensions::gambitInitPath() : QString();
    const auto request =
        extensions::buildCommandRequest(spec, source, captured.text, initPath, dialogAnswer);

    const quint64 token = nextToken_++;
    setPending(Pending{spec, captured, token});
    QPointer<ExtensionCommandController> self(this);

    extensions::ApiHandler apiHandler;
    if (ScriptApi::available()) {
        struct CommandScript {
            ScriptOrigin origin;
            application::RequestLedger ledger;
            QSet<QString> capabilities;
            QString caller;
        };
        auto script = std::make_shared<CommandScript>();
        script->origin.workspace = ScriptApi::workspaceToken();
        script->origin.pageId = captured.pageId;
        script->origin.generation = token;
        if (!captured.pageId.isEmpty()) {
            application::SelectionContext sel;
            sel.anchorId = captured.anchorId;
            sel.text = captured.text;
            sel.start = captured.start;
            sel.end = captured.end;
            sel.editable = captured.editable;
            script->origin.selection = std::move(sel);
        }
        if (!captured.pageId.isEmpty() && !captured.anchorId.isEmpty()) {
            LiveDocumentEndpoint* chosen = nullptr;
            for (LiveDocumentEndpoint* ep : LiveDocumentRegistry::instance().endpointsFor(captured.pageId)) {
                const auto info = ep->info();
                if (info.kind != application::EndpointKind::Block || !ep->hasBlock(captured.anchorId)) {
                    continue;
                }
                if (!chosen || (info.visible && !chosen->info().visible)) {
                    chosen = ep;
                }
            }
            if (chosen) {
                application::BlockHandle h;
                h.kind = application::BlockHandle::Kind::Block;
                h.registrationId = chosen->info().registrationId;
                h.epoch = chosen->epoch();
                h.blockId = captured.anchorId;
                script->origin.blockHandle = application::encodeBlockHandle(h);
                script->origin.epoch = h.epoch;
            }
        }
        script->capabilities = ScriptApi::extensionCapabilitiesFor(spec.capabilities);
        script->caller = QStringLiteral("extension:%1/%2").arg(spec.packageId, spec.commandId);  // i18n-ignore: API caller id
        apiHandler = [self, token, script](const extensions::ApiCall& call, extensions::ApiCompletion done) {
            extensions::ApiAnswer answer;
            if (!self || !self->pending_ || self->pending_->token != token || call.cancelled()) {
                answer.error = QJsonObject{
                    {QStringLiteral("code"), QStringLiteral("cancelled")},  // i18n-ignore: API protocol text
                    {QStringLiteral("message"), QStringLiteral("The command was stopped")},  // i18n-ignore: API protocol text
                };
                done(answer);
                return;
            }
            const application::ResponseEnvelope response = ScriptApi::call(
                script->origin, script->ledger, call.evalId, call.apiId, call.method,
                call.params, false, script->capabilities, script->caller);
            answer.ok = response.ok;
            if (response.ok) {
                answer.result = response.result;
            } else {
                answer.error = application::errorToJson(response.error);
            }
            done(answer);
        };
    }

    client_->run(
        request,
        [self, token](const extensions::RunOutcome& outcome) {
            if (!self || !self->pending_ || self->pending_->token != token) {
                return;  // cancelled or superseded: drop the result
            }
            const Pending done = *self->pending_;
            self->setPending(std::nullopt);
            // All or nothing: decideAll() answers a single Failed when any effect is not allowed.
            for (const auto& disposition : extensions::decideAll(outcome, done.spec, done.target)) {
                self->apply(disposition, done);
            }
        },
        std::move(apiHandler));
    return true;
#else
    Q_UNUSED(spec)
    Q_UNUSED(captured)
    Q_UNUSED(dialogAnswer)
    return false;
#endif
}

void ExtensionCommandController::apply(const extensions::Disposition& disposition, const Pending& done) {
    switch (disposition.kind) {
    case DispositionKind::Dropped:
        break;
    case DispositionKind::ShowMessage:
        emitNotice(QStringLiteral("message"), disposition.text);
        break;
    case DispositionKind::ApplyReplace:
        emit replaceReady(
            {{QStringLiteral("pageId"), done.target.pageId},
             {QStringLiteral("anchorId"), done.target.anchorId},
             {QStringLiteral("text"), done.target.text},
             {QStringLiteral("start"), done.target.start},
             {QStringLiteral("end"), done.target.end},
             {QStringLiteral("editable"), done.target.editable},
             {QStringLiteral("generation"), done.target.generation}},
            disposition.text, commandVariant(done.spec));
        break;
    case DispositionKind::ShowDialog: {
        setDialog(OpenDialog{done.spec, done.target, disposition.payload});
        QVariantMap dialog = disposition.payload.toVariantMap();
        dialog.remove(QStringLiteral("kind"));
        dialog.insert(QStringLiteral("packageId"), done.spec.packageId);
        dialog.insert(QStringLiteral("commandId"), done.spec.commandId);
        dialog.insert(QStringLiteral("commandTitle"), done.spec.title);
        emit dialogRequested(dialog);
        break;
    }
    case DispositionKind::UpdatePanel:
    case DispositionKind::SetStatus:
        if (registry_) {
            registry_->applyUiResult(done.spec.packageId, disposition.payload);
        }
        break;
    case DispositionKind::Failed:
        emitNotice(QStringLiteral("error"), errorText(done.spec.title, disposition.code, disposition.detail));
        break;
    }
}

void ExtensionCommandController::setDialog(std::optional<OpenDialog> dialog) {
    const bool was = dialogOpen();
    dialog_ = std::move(dialog);
    if (was != dialogOpen()) {
        emit dialogOpenChanged();
    }
}

bool ExtensionCommandController::submitDialog(const QString& buttonId, const QVariantMap& values) {
#if defined(ZINC_HAS_EXTENSIONS)
    if (!dialog_) {
        return false;
    }
    const OpenDialog open = *dialog_;
    const auto answer = extensions::buildDialogInput(open.payload, buttonId, QJsonObject::fromVariantMap(values));
    setDialog(std::nullopt);
    if (answer.is_err()) {
        emitNotice(QStringLiteral("error"), tr("“%1” could not use that answer. Nothing was changed.").arg(open.spec.title));
        return false;
    }
    // The package may have been disabled while the dialog was open.
    const auto spec = registry_ ? registry_->commandSpec(open.spec.packageId, open.spec.commandId) : std::nullopt;
    if (!spec) {
        emitNotice(QStringLiteral("error"), tr("That extension command is no longer available."));
        return false;
    }
    return start(*spec, open.target, answer.unwrap());
#else
    Q_UNUSED(buttonId)
    Q_UNUSED(values)
    return false;
#endif
}

void ExtensionCommandController::cancelDialog() {
    setDialog(std::nullopt);
}

void ExtensionCommandController::cancelAll() {
#if defined(ZINC_HAS_EXTENSIONS)
    // Forget the run first, so the cancellation callback finds nothing to report.
    setPending(std::nullopt);
    setDialog(std::nullopt);
    if (client_) {
        client_->cancelAll();
    }
#endif
}

void ExtensionCommandController::onRegistryChanged() {
#if defined(ZINC_HAS_EXTENSIONS)
    if (dialog_ && (!registry_ || !registry_->commandSpec(dialog_->spec.packageId, dialog_->spec.commandId))) {
        setDialog(std::nullopt);  // its package was disabled or removed
    }
    if (!pending_) {
        return;
    }
    if (!registry_ || !registry_->commandSpec(pending_->spec.packageId, pending_->spec.commandId)) {
        const QString packageId = pending_->spec.packageId;
        setPending(std::nullopt);
        if (client_) {
            client_->cancelPackage(packageId);
        }
    }
#endif
}

QString ExtensionCommandController::verifyTarget(const QVariantMap& captured,
                                                 const QVariantMap& live) const {
#if defined(ZINC_HAS_EXTENSIONS)
    const auto reason = extensions::checkTarget(targetFromVariant(captured), liveFromVariant(live));
    return reason == extensions::StaleReason::Fresh ? QString() : extensions::staleReasonId(reason);
#else
    Q_UNUSED(captured);
    Q_UNUSED(live);
    return QStringLiteral("unavailable");  // nothing runs without extensions, so nothing is fresh
#endif
}

bool ExtensionCommandController::replaceRange(QQuickTextDocument* document, int start, int end,
                                              const QString& expected, const QString& text) const {
    QTextDocument* doc = document ? document->textDocument() : nullptr;
    if (!doc || start < 0 || end < start) {
        return false;
    }
    const QString current = doc->toPlainText();
    if (end > current.size() || current.mid(start, end - start) != expected) {
        return false;
    }
    QTextCursor cursor(doc);
    cursor.setPosition(start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    cursor.beginEditBlock();
    cursor.insertText(text);
    cursor.endEditBlock();
    return true;
}

void ExtensionCommandController::rejectReplace(const QVariantMap& command, const QString& reason) {
#if !defined(ZINC_HAS_EXTENSIONS)
    Q_UNUSED(command);
    Q_UNUSED(reason);
    return;
#else
    const QString packageId = command.value(QStringLiteral("packageId")).toString();
    const QString commandId = command.value(QStringLiteral("commandId")).toString();
    const QString title = command.value(QStringLiteral("title")).toString();
    if (reason == extensions::staleReasonId(extensions::StaleReason::NotWritable)) {
        emitNotice(QStringLiteral("error"), tr("This page cannot be edited, so “%1” changed nothing.").arg(title));
        return;
    }
    emitNotice(QStringLiteral("stale"),
               tr("The text changed while “%1” was running, so its result was not applied. Run it again?")
                   .arg(title),
               packageId, commandId);
#endif
}

}  // namespace zinc::ui
