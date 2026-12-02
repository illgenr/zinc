#pragma once

// One per BlockEditor / MarkdownEditor instance (QML: `EditorDocumentBridge { host: root ... }`). It makes
// the editor a LiveDocumentEndpoint: it registers at the start of loadPage() (before the editor reads
// storage), unregisters on clearPage() and destruction, reports the editor's state, and applies API
// edits through the editor's own paths (docs/application-api-ownership.md sections 3, 6, 8). Undo,
// dirty and save logic stay in the editor; the bridge only reads its properties and calls its functions
// (`applyDocumentEdit`, `flushIfDirty`, `syncFromStorage`, and for Markdown `liveText`,
// `documentCaretState`, `restoreDocumentCaret`).

#include <QPointer>
#include <QQuickTextDocument>

#include "ui/application/LiveDocumentRegistry.hpp"
#include "ui/models/BlockModel.hpp"

namespace zinc::ui {

class EditorDocumentBridge : public LiveDocumentEndpoint {
    Q_OBJECT
    Q_PROPERTY(QObject* host READ host WRITE setHost NOTIFY hostChanged)
    // "block" (needs blockModel) or "markdown" (needs textDocument).
    Q_PROPERTY(QString kind READ kind WRITE setKind NOTIFY kindChanged)
    Q_PROPERTY(QObject* blockModel READ blockModelObject WRITE setBlockModelObject NOTIFY blockModelChanged)
    Q_PROPERTY(QQuickTextDocument* textDocument READ textDocument WRITE setTextDocument NOTIFY textDocumentChanged)
    Q_PROPERTY(QString registrationId READ registrationId NOTIFY registrationChanged)
    Q_PROPERTY(bool registered READ registered NOTIFY registrationChanged)

public:
    explicit EditorDocumentBridge(QObject* parent = nullptr);
    ~EditorDocumentBridge() override;

    [[nodiscard]] QObject* host() const { return host_; }
    void setHost(QObject* host);
    [[nodiscard]] QString kind() const { return markdown_ ? QStringLiteral("markdown") : QStringLiteral("block"); }
    void setKind(const QString& kind);
    [[nodiscard]] QObject* blockModelObject() const { return model_; }
    void setBlockModelObject(QObject* model);
    [[nodiscard]] QQuickTextDocument* textDocument() const { return textDocument_; }
    void setTextDocument(QQuickTextDocument* document);
    [[nodiscard]] QString registrationId() const { return registrationId_; }
    [[nodiscard]] bool registered() const { return !registrationId_.isEmpty(); }

    // Called by the editor around loadPage(): register (a new registration, so older handles are
    // stale-target) before storage is read, report Loading until endLoad().
    Q_INVOKABLE void beginLoad(const QString& pageId);
    Q_INVOKABLE void endLoad();
    // clearPage(): the editor holds no page any more.
    Q_INVOKABLE void unregister();
    // Markdown mode: the text was replaced wholesale (load from storage); older handles expire.
    Q_INVOKABLE void bumpEpoch();
    // Handle of a block of this editor, for the host to bind an origin to (block mode: by block ID;
    // Markdown mode: by position in the current text).
    Q_INVOKABLE QString handleForBlock(const QString& blockId) const;
    Q_INVOKABLE QString handleForOrdinal(int ordinal) const;

    // LiveDocumentEndpoint
    [[nodiscard]] application::EndpointInfo info() const override;
    [[nodiscard]] QString currentMarkdown() const override;
    [[nodiscard]] QString baselineMarkdown() const override;
    [[nodiscard]] quint64 epoch() const override;
    [[nodiscard]] quint64 textSeq() const override { return textSeq_; }
    [[nodiscard]] bool hasBlock(const QString& blockId) const override;
    [[nodiscard]] application::ApiResult<QList<application::BlockItem>> listBlocks() const override;
    [[nodiscard]] application::ApiResult<QList<application::InsertedBlock>> insertAfter(
        const application::BlockHandle& target, const QList<application::BlockSpec>& blocks) override;
    [[nodiscard]] application::ApiResult<QString> updateBlock(
        const application::BlockHandle& target, const application::BlockSpec& block) override;
    [[nodiscard]] application::ApiResult<bool> deleteBlock(const application::BlockHandle& target) override;
    [[nodiscard]] application::ApiResult<QString> moveBlock(
        const application::BlockHandle& from, const application::BlockHandle& target, bool before) override;
    [[nodiscard]] application::ApiResult<bool> replaceMarkdown(const QString& markdown) override;
    [[nodiscard]] application::ApiResult<QList<application::InsertedBlock>> applyBatch(
        const QList<application::DocumentEditStep>& steps) override;
    [[nodiscard]] application::ApiResult<bool> replaceSelection(
        const QString& anchorId, int start, int end, const QString& expectedText,
        const QString& replacementText) override;
    void syncFromStorage() override;
    [[nodiscard]] bool flush() override;

signals:
    void hostChanged();
    void kindChanged();
    void blockModelChanged();
    void textDocumentChanged();
    void registrationChanged();

private:
    [[nodiscard]] QVariant hostProperty(const char* name) const;
    [[nodiscard]] bool dirty() const;
    [[nodiscard]] QString liveText() const;
    void registerNow();
    application::ApiResult<QList<application::InsertedBlock>> insertIntoBlocks(const application::BlockHandle& target,
                                                                               const QList<application::BlockSpec>& blocks);
    application::ApiResult<QList<application::InsertedBlock>> insertIntoText(const application::BlockHandle& target,
                                                                             const QList<application::BlockSpec>& blocks);
    void applyTextEdit(QTextDocument* doc, qsizetype removeStart, qsizetype removeEnd, const QString& insertText);

    QPointer<QObject> host_;
    QPointer<BlockModel> model_;
    QPointer<QQuickTextDocument> textDocument_;
    QMetaObject::Connection contentsConnection_;
    bool markdown_ = false;
    bool loading_ = false;
    QString pageId_;
    QString registrationId_;
    int order_ = 0;
    quint64 epoch_ = 1;    // Markdown mode
    quint64 textSeq_ = 0;  // Markdown mode
};

} // namespace zinc::ui
