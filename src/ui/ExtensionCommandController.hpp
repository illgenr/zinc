#pragma once

#include "extensions/CommandRun.hpp"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantMap>

#include <memory>
#include <optional>

class QQuickTextDocument;

namespace zinc::extensions {
class ExtensionHostClient;
}

namespace zinc::ui {

class ExtensionRegistry;

/**
 * Runs installed extension commands for one editor (plan/desktop-extensions.md, phases 2 and 3).
 *
 * Every entry point (the Zinc menu, the editors' context menus, later toolbar buttons and
 * panels) calls run() with the command's package and command IDs and the target its editor
 * captured BEFORE the menu took focus. The controller looks the command up in the registry
 * (enabled, valid packages only), sends the command only the input its capabilities allow, runs
 * it on the helper of the package's runtime (extensions/ExtensionHostClient), and reports:
 *
 *  - notice(map): plain text for the user. `kind` is "message" (a command's `message` result),
 *    "error" (the command failed: timeout, crash, scheme-error, malformed or unauthorized
 *    result; zero effects), "stale" (a result was not applied because the target changed; carries
 *    packageId and commandId so the UI can offer to rerun) or "info" (e.g. already running).
 *  - replaceReady(target, text, command): a `replaceSelection` result, only for commands with
 *    selection.replace and an editable captured target. The editor must check verifyTarget() against
 *    its live state, then apply the text through its own edit path (one undoable edit,
 *    normal dirty/save handling), or call rejectReplace(). The controller never saves a page.
 *
 * Declarative UI results (plan/desktop-extensions.md, section Declarative UI): the controller also
 * routes `updatePanel` and `setStatus` into the registry's session state (only for panels and
 * status items the package declares), and `showDialog` to the editor's dialog:
 *  - dialogRequested(map): {packageId, commandId, commandTitle, title, elements, buttons} (validated
 *    plain data; the dialog component draws it as plain text with Zinc's own controls).
 *  - submitDialog(buttonId, values) reruns the same command with the dialog answer in its input and
 *    the ORIGINAL captured target, so a replaceSelection result still goes through verifyTarget().
 *    Values the dialog did not show are dropped; an invalid answer shows an error and runs nothing.
 *  - cancelDialog() (or Cancel, disabling the package, cancelAll()) drops the dialog; nothing runs.
 * An `effects` result is applied all or nothing.
 *
 * One run at a time per controller (`busy`); a second run() reports "info". Disabling or
 * removing a package cancels its pending run and drops the result; cancelAll() (tab or window
 * closing, page change) drops it too. Destroying the controller kills the helper.
 *
 * Builds without ZINC_HAS_EXTENSIONS get available == false, and run() does nothing.
 */
class ExtensionCommandController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QObject* registry READ registry WRITE setRegistry NOTIFY registryChanged)
    Q_PROPERTY(bool available READ available NOTIFY registryChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    // Title of the running command, for the busy indicator.
    Q_PROPERTY(QString busyTitle READ busyTitle NOTIFY busyChanged)

public:
    explicit ExtensionCommandController(QObject* parent = nullptr);
    ~ExtensionCommandController() override;

    QObject* registry() const;
    void setRegistry(QObject* registry);
    bool available() const;
    bool busy() const { return pending_.has_value(); }
    QString busyTitle() const { return pending_ ? pending_->spec.title : QString(); }

    // `target` keys: pageId, anchorId, text, start, end, editable, generation (see CommandTarget).
    // False when nothing was started (unavailable, unknown or disabled command, busy).
    Q_INVOKABLE bool run(const QString& packageId, const QString& commandId, const QVariantMap& target);
    Q_INVOKABLE void cancelAll();
    // Rerun the command that showed the open dialog with the user's answer (see above). False when
    // there is no dialog, or the answer does not fit it.
    Q_INVOKABLE bool submitDialog(const QString& buttonId, const QVariantMap& values);
    Q_INVOKABLE void cancelDialog();
    Q_PROPERTY(bool dialogOpen READ dialogOpen NOTIFY dialogOpenChanged)
    bool dialogOpen() const { return dialog_.has_value(); }
    // "" when a replacement for `captured` may still be applied to `live` ({pageId, anchorId,
    // textAtRange, selectionStart, editable, generation}); otherwise a reason id such as
    // "selection-changed" (see staleReasonId()).
    Q_INVOKABLE QString verifyTarget(const QVariantMap& captured, const QVariantMap& live) const;
    // The editor decided not to apply a replacement: shows the "stale" or "error" notice.
    Q_INVOKABLE void rejectReplace(const QVariantMap& command, const QString& reason);

    // Replaces [start, end) of `document` with `text` as ONE undoable edit of the document's own
    // undo stack, so it takes the editor's normal change, dirty and autosave path. Refuses (false,
    // no change) when the range is out of bounds or its current text is not `expected`.
    Q_INVOKABLE bool replaceRange(QQuickTextDocument* document, int start, int end,
                                  const QString& expected, const QString& text) const;

    // Tests: stand-in helper programs per runtime ("biwa" / "gambit").
    void setHelperProgram(const QString& runtimeId, const QString& program);

    static extensions::CommandTarget targetFromVariant(const QVariantMap& map);
    static extensions::LiveTarget liveFromVariant(const QVariantMap& map);
    // User-facing (translated) text of a failed run.
    static QString errorText(const QString& title, const QString& code, const QString& detail);

signals:
    void registryChanged();
    void busyChanged();
    void notice(const QVariantMap& notice);
    void replaceReady(const QVariantMap& target, const QString& text, const QVariantMap& command);
    void dialogRequested(const QVariantMap& dialog);
    void dialogOpenChanged();

private:
    struct Pending {
        extensions::CommandSpec spec;
        extensions::CommandTarget target;
        quint64 token = 0;
    };

    struct OpenDialog {
        extensions::CommandSpec spec;
        extensions::CommandTarget target;
        QJsonObject payload;  // the validated showDialog result
    };

    bool start(const extensions::CommandSpec& spec, const extensions::CommandTarget& captured,
               const QJsonObject& dialogAnswer);
    void apply(const extensions::Disposition& disposition, const Pending& done);
    void setDialog(std::optional<OpenDialog> dialog);
    void onRegistryChanged();
    void setPending(std::optional<Pending> pending);
    void emitNotice(const QString& kind, const QString& text, const QString& packageId = {},
                    const QString& commandId = {});
    static QVariantMap commandVariant(const extensions::CommandSpec& spec);

    QPointer<ExtensionRegistry> registry_;
    std::unique_ptr<extensions::ExtensionHostClient> client_;
    QHash<QString, QString> helperPrograms_;
    std::optional<Pending> pending_;
    std::optional<OpenDialog> dialog_;
    quint64 nextToken_ = 1;
};

}  // namespace zinc::ui
