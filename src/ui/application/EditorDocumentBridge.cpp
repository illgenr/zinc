#include "ui/application/EditorDocumentBridge.hpp"

#include <QTextCursor>
#include <QTextDocument>
#include <QUuid>
#include <QVariantList>
#include <QVariantMap>

#include "application/DocumentTransform.hpp"
#include "ui/MarkdownBlocks.hpp"
#include "ui/application/MarkdownSplice.hpp"

namespace zinc::ui {

using namespace application;

namespace {

QVariantMap blockRowMap(const BlockSpec& spec, const QString& blockId = {}) {
    QVariantMap row{
        {QStringLiteral("blockType"), spec.type},
        {QStringLiteral("content"), blockContent(spec)},
        {QStringLiteral("depth"), 0},
        {QStringLiteral("checked"), spec.type == QLatin1String("todo") ? spec.checked : false},
        {QStringLiteral("collapsed"), false},
        {QStringLiteral("language"), spec.type == QLatin1String("code") ? spec.language : QString()},
        {QStringLiteral("headingLevel"), spec.type == QLatin1String("heading") ? spec.headingLevel : 0},
    };
    if (!blockId.isEmpty()) row.insert(QStringLiteral("blockId"), blockId);
    return row;
}

} // namespace

EditorDocumentBridge::EditorDocumentBridge(QObject* parent) : LiveDocumentEndpoint(parent) {}

EditorDocumentBridge::~EditorDocumentBridge() {
    LiveDocumentRegistry::instance().unregisterEndpoint(this);
}

void EditorDocumentBridge::setHost(QObject* host) {
    if (host_ == host) return;
    host_ = host;
    emit hostChanged();
}

void EditorDocumentBridge::setKind(const QString& kind) {
    const bool markdown = kind == QLatin1String("markdown");
    if (markdown_ == markdown) return;
    markdown_ = markdown;
    emit kindChanged();
}

void EditorDocumentBridge::setBlockModelObject(QObject* object) {
    auto* model = qobject_cast<BlockModel*>(object);
    if (model_ == model) return;
    model_ = model;
    emit blockModelChanged();
}

void EditorDocumentBridge::setTextDocument(QQuickTextDocument* document) {
    if (textDocument_ == document) return;
    QObject::disconnect(contentsConnection_);
    textDocument_ = document;
    if (textDocument_ && textDocument_->textDocument()) {
        // Every change of the text (typing, loads, API edits) starts a new text state: a Markdown handle
        // is valid for exactly one of them.
        contentsConnection_ = connect(textDocument_->textDocument(), &QTextDocument::contentsChanged, this, [this] { ++textSeq_; });
    }
    emit textDocumentChanged();
}

QVariant EditorDocumentBridge::hostProperty(const char* name) const {
    return host_ ? host_->property(name) : QVariant();
}

bool EditorDocumentBridge::dirty() const { return hostProperty("dirty").toBool(); }

QString EditorDocumentBridge::liveText() const {
    QVariant out;
    if (host_ && QMetaObject::invokeMethod(host_, "liveText", Q_RETURN_ARG(QVariant, out))) return out.toString();
    return {};
}

void EditorDocumentBridge::registerNow() {
    const auto reg = LiveDocumentRegistry::instance().registerEndpoint(this);
    registrationId_ = reg.id;
    order_ = reg.order;
    emit registrationChanged();
}

void EditorDocumentBridge::beginLoad(const QString& pageId) {
    LiveDocumentRegistry::instance().unregisterEndpoint(this);
    registrationId_.clear();
    pageId_ = pageId;
    loading_ = true;
    epoch_ = 1;
    registerNow();
}

void EditorDocumentBridge::endLoad() {
    loading_ = false;
    LiveDocumentRegistry::instance().changed(pageId_);
}

void EditorDocumentBridge::unregister() {
    LiveDocumentRegistry::instance().unregisterEndpoint(this);
    registrationId_.clear();
    pageId_.clear();
    loading_ = false;
    emit registrationChanged();
}

void EditorDocumentBridge::bumpEpoch() { ++epoch_; }

QString EditorDocumentBridge::handleForBlock(const QString& blockId) const {
    if (!registered() || markdown_ || blockId.isEmpty() || !hasBlock(blockId)) return {};
    BlockHandle h;
    h.kind = BlockHandle::Kind::Block;
    h.registrationId = registrationId_;
    h.epoch = epoch();
    h.blockId = blockId;
    return encodeBlockHandle(h);
}

QString EditorDocumentBridge::handleForOrdinal(int ordinal) const {
    if (!registered() || !markdown_ || ordinal < 0) return {};
    BlockHandle h;
    h.kind = BlockHandle::Kind::Text;
    h.registrationId = registrationId_;
    h.epoch = epoch();
    h.textSeq = textSeq_;
    h.ordinal = ordinal;
    return encodeBlockHandle(h);
}

EndpointInfo EditorDocumentBridge::info() const {
    EndpointInfo i;
    i.registrationId = registrationId_;
    i.kind = markdown_ ? EndpointKind::Markdown : EndpointKind::Block;
    i.tabId = hostProperty("cursorTabId").toString();
    i.pageId = pageId_;
    const bool loading = loading_ || (markdown_ && hostProperty("loadingContent").toBool());
    i.state = loading ? EndpointState::Loading : dirty() ? EndpointState::Dirty : EndpointState::Clean;
    i.readOnly = hostProperty("readOnly").toBool() || hostProperty("isFilePage").toBool();
    i.visible = hostProperty("visible").toBool() && hostProperty("enabled").toBool();
    i.registrationOrder = order_;
    return i;
}

QString EditorDocumentBridge::baselineMarkdown() const { return hostProperty("lastSavedMarkdown").toString(); }

QString EditorDocumentBridge::currentMarkdown() const {
    if (!dirty()) return baselineMarkdown();
    return markdown_ ? liveText() : (model_ ? model_->serializeContentToMarkdown() : QString());
}

quint64 EditorDocumentBridge::epoch() const { return markdown_ ? epoch_ : (model_ ? model_->epoch() : 0); }

bool EditorDocumentBridge::hasBlock(const QString& blockId) const {
    return !markdown_ && model_ && model_->indexForBlockId(blockId) >= 0;
}

ApiResult<QList<BlockItem>> EditorDocumentBridge::listBlocks() const {
    QList<BlockItem> items;
    if (!markdown_) {
        if (!model_) return ApiResult<QList<BlockItem>>::ok(items);
        const int count = model_->count();
        items.reserve(count);
        for (int i = 0; i < count; ++i) {
            const auto row = model_->get(i);
            const auto blockId = row.value(QStringLiteral("blockId")).toString();
            items.append(blockItemFromMap(row, handleForBlock(blockId)));
        }
        return ApiResult<QList<BlockItem>>::ok(std::move(items));
    }
    const auto text = liveText();
    const auto parsed = MarkdownBlocks().parseWithSpans(text);
    items.reserve(parsed.size());
    for (int i = 0; i < parsed.size(); ++i) {
        items.append(blockItemFromMap(parsed.at(i).toMap(), handleForOrdinal(i)));
    }
    return ApiResult<QList<BlockItem>>::ok(std::move(items));
}

ApiResult<QList<InsertedBlock>> EditorDocumentBridge::insertAfter(const BlockHandle& target, const QList<BlockSpec>& blocks) {
    return markdown_ ? insertIntoText(target, blocks) : insertIntoBlocks(target, blocks);
}

void EditorDocumentBridge::applyTextEdit(QTextDocument* doc, qsizetype removeStart, qsizetype removeEnd, const QString& insertText) {
    if (removeStart == removeEnd && insertText.isEmpty()) return;
    QVariant caret;
    if (host_) QMetaObject::invokeMethod(host_, "documentCaretState", Q_RETURN_ARG(QVariant, caret));

    QTextCursor cursor(doc);
    cursor.beginEditBlock();
    cursor.setPosition(static_cast<int>(removeStart));
    if (removeEnd > removeStart) {
        cursor.setPosition(static_cast<int>(removeEnd), QTextCursor::KeepAnchor);
    }
    cursor.insertText(insertText);
    cursor.endEditBlock();

    if (host_ && caret.isValid()) QMetaObject::invokeMethod(host_, "restoreDocumentCaret", Q_ARG(QVariant, caret));
}

ApiResult<QString> EditorDocumentBridge::updateBlock(const BlockHandle& target, const BlockSpec& block) {
    if (!markdown_) {
        if (target.kind != BlockHandle::Kind::Block) {
            return fail<QString>(ErrorCode::StaleTarget, QStringLiteral("The target is no longer valid"), // i18n-ignore: API protocol text stays English
                                 QJsonObject{{QStringLiteral("reason"), QStringLiteral("handle-expired")}});
        }
        const QVariantMap plan{{QStringLiteral("kind"), QStringLiteral("updateBlock")},
                               {QStringLiteral("blockId"), target.blockId},
                               {QStringLiteral("block"), blockRowMap(block)}};
        QVariant applied;
        const bool invoked = host_ && QMetaObject::invokeMethod(host_, "applyDocumentEdit", Q_RETURN_ARG(QVariant, applied), Q_ARG(QVariant, plan));
        if (!invoked || !applied.toBool()) {
            return fail<QString>(ErrorCode::StaleTarget, QStringLiteral("The editor did not accept the edit"), // i18n-ignore: API protocol text stays English
                                 QJsonObject{{QStringLiteral("reason"), QStringLiteral("block-deleted")}});
        }
        return ApiResult<QString>::ok(encodeBlockHandle(target));
    }

    auto* doc = textDocument_ ? textDocument_->textDocument() : nullptr;
    if (!doc || target.kind != BlockHandle::Kind::Text) {
        return fail<QString>(ErrorCode::UnsupportedOperation, QStringLiteral("The block cannot be updated in this page's Markdown"), // i18n-ignore: API protocol text stays English
                             QJsonObject{{QStringLiteral("reason"), QStringLiteral("no-document")}});
    }
    const auto text = liveText();
    if (doc->toPlainText() != text) {
        return fail<QString>(ErrorCode::UnsupportedOperation, QStringLiteral("The block cannot be updated in this page's Markdown"), // i18n-ignore: API protocol text stays English
                             QJsonObject{{QStringLiteral("reason"), QStringLiteral("text-model-mismatch")}});
    }
    const auto planned = planMarkdownUpdate(text, target.ordinal, block);
    if (planned.is_err()) return ApiResult<QString>::err(planned.unwrap_err());
    const auto& plan = planned.unwrap();
    applyTextEdit(doc, plan.removeStart, plan.removeEnd, plan.insertText);
    return ApiResult<QString>::ok(handleForOrdinal(plan.resultOrdinal));
}

ApiResult<bool> EditorDocumentBridge::deleteBlock(const BlockHandle& target) {
    if (!markdown_) {
        if (target.kind != BlockHandle::Kind::Block) {
            return fail<bool>(ErrorCode::StaleTarget, QStringLiteral("The target is no longer valid"), // i18n-ignore: API protocol text stays English
                              QJsonObject{{QStringLiteral("reason"), QStringLiteral("handle-expired")}});
        }
        const QVariantMap plan{{QStringLiteral("kind"), QStringLiteral("deleteBlock")},
                               {QStringLiteral("blockId"), target.blockId}};
        QVariant applied;
        const bool invoked = host_ && QMetaObject::invokeMethod(host_, "applyDocumentEdit", Q_RETURN_ARG(QVariant, applied), Q_ARG(QVariant, plan));
        if (!invoked || !applied.toBool()) {
            return fail<bool>(ErrorCode::StaleTarget, QStringLiteral("The editor did not accept the edit"), // i18n-ignore: API protocol text stays English
                              QJsonObject{{QStringLiteral("reason"), QStringLiteral("block-deleted")}});
        }
        return ApiResult<bool>::ok(true);
    }

    auto* doc = textDocument_ ? textDocument_->textDocument() : nullptr;
    if (!doc || target.kind != BlockHandle::Kind::Text) {
        return fail<bool>(ErrorCode::UnsupportedOperation, QStringLiteral("The block cannot be deleted in this page's Markdown"), // i18n-ignore: API protocol text stays English
                          QJsonObject{{QStringLiteral("reason"), QStringLiteral("no-document")}});
    }
    const auto text = liveText();
    if (doc->toPlainText() != text) {
        return fail<bool>(ErrorCode::UnsupportedOperation, QStringLiteral("The block cannot be deleted in this page's Markdown"), // i18n-ignore: API protocol text stays English
                          QJsonObject{{QStringLiteral("reason"), QStringLiteral("text-model-mismatch")}});
    }
    const auto planned = planMarkdownDelete(text, target.ordinal);
    if (planned.is_err()) return ApiResult<bool>::err(planned.unwrap_err());
    const auto& plan = planned.unwrap();
    applyTextEdit(doc, plan.removeStart, plan.removeEnd, plan.insertText);
    return ApiResult<bool>::ok(true);
}

ApiResult<QString> EditorDocumentBridge::moveBlock(const BlockHandle& from, const BlockHandle& target, bool before) {
    if (!markdown_) {
        if (from.kind != BlockHandle::Kind::Block || target.kind != BlockHandle::Kind::Block) {
            return fail<QString>(ErrorCode::StaleTarget, QStringLiteral("The target is no longer valid"), // i18n-ignore: API protocol text stays English
                                 QJsonObject{{QStringLiteral("reason"), QStringLiteral("handle-expired")}});
        }
        const QVariantMap plan{{QStringLiteral("kind"), QStringLiteral("moveBlock")},
                               {QStringLiteral("blockId"), from.blockId},
                               {QStringLiteral("targetBlockId"), target.blockId},
                               {QStringLiteral("position"), before ? QStringLiteral("before") : QStringLiteral("after")}};
        QVariant applied;
        const bool invoked = host_ && QMetaObject::invokeMethod(host_, "applyDocumentEdit", Q_RETURN_ARG(QVariant, applied), Q_ARG(QVariant, plan));
        if (!invoked || !applied.toBool()) {
            return fail<QString>(ErrorCode::StaleTarget, QStringLiteral("The editor did not accept the edit"), // i18n-ignore: API protocol text stays English
                                 QJsonObject{{QStringLiteral("reason"), QStringLiteral("block-deleted")}});
        }
        return ApiResult<QString>::ok(encodeBlockHandle(from));
    }

    auto* doc = textDocument_ ? textDocument_->textDocument() : nullptr;
    if (!doc || from.kind != BlockHandle::Kind::Text || target.kind != BlockHandle::Kind::Text) {
        return fail<QString>(ErrorCode::UnsupportedOperation, QStringLiteral("The block cannot be moved in this page's Markdown"), // i18n-ignore: API protocol text stays English
                             QJsonObject{{QStringLiteral("reason"), QStringLiteral("no-document")}});
    }
    const auto text = liveText();
    if (doc->toPlainText() != text) {
        return fail<QString>(ErrorCode::UnsupportedOperation, QStringLiteral("The block cannot be moved in this page's Markdown"), // i18n-ignore: API protocol text stays English
                             QJsonObject{{QStringLiteral("reason"), QStringLiteral("text-model-mismatch")}});
    }
    const auto planned = planMarkdownMove(text, from.ordinal, target.ordinal, before);
    if (planned.is_err()) return ApiResult<QString>::err(planned.unwrap_err());
    const auto& plan = planned.unwrap();
    applyTextEdit(doc, plan.removeStart, plan.removeEnd, plan.insertText);
    return ApiResult<QString>::ok(handleForOrdinal(plan.resultOrdinal));
}

ApiResult<bool> EditorDocumentBridge::replaceMarkdown(const QString& markdown) {
    if (!markdown_) {
        const auto parsed = MarkdownBlocks().parse(markdown);
        QVariantList rows;
        rows.reserve(parsed.size());
        for (const auto& entry : parsed) {
            auto map = entry.toMap();
            if (map.value(QStringLiteral("blockId")).toString().isEmpty()) {
                map.insert(QStringLiteral("blockId"), QUuid::createUuid().toString(QUuid::WithoutBraces));
            }
            rows.append(std::move(map));
        }
        if (rows.isEmpty()) {
            rows.append(QVariantMap{{QStringLiteral("blockId"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
                                    {QStringLiteral("blockType"), QStringLiteral("paragraph")},
                                    {QStringLiteral("content"), QString()},
                                    {QStringLiteral("depth"), 0},
                                    {QStringLiteral("checked"), false},
                                    {QStringLiteral("collapsed"), false},
                                    {QStringLiteral("language"), QString()},
                                    {QStringLiteral("headingLevel"), 0}});
        }
        const QVariantMap plan{{QStringLiteral("kind"), QStringLiteral("replaceAll")},
                               {QStringLiteral("blocks"), rows}};
        QVariant applied;
        const bool invoked = host_ && QMetaObject::invokeMethod(host_, "applyDocumentEdit", Q_RETURN_ARG(QVariant, applied), Q_ARG(QVariant, plan));
        if (!invoked || !applied.toBool()) {
            return fail<bool>(ErrorCode::InternalError, QStringLiteral("The editor did not accept the edit")); // i18n-ignore: API protocol text stays English
        }
        return ApiResult<bool>::ok(true);
    }

    auto* doc = textDocument_ ? textDocument_->textDocument() : nullptr;
    if (!doc) {
        return fail<bool>(ErrorCode::UnsupportedOperation, QStringLiteral("The Markdown document is not available"), // i18n-ignore: API protocol text stays English
                          QJsonObject{{QStringLiteral("reason"), QStringLiteral("no-document")}});
    }
    QVariant caret;
    if (host_) QMetaObject::invokeMethod(host_, "documentCaretState", Q_RETURN_ARG(QVariant, caret));
    QTextCursor cursor(doc);
    cursor.beginEditBlock();
    cursor.select(QTextCursor::Document);
    cursor.insertText(markdown);
    cursor.endEditBlock();
    if (host_ && caret.isValid()) QMetaObject::invokeMethod(host_, "restoreDocumentCaret", Q_ARG(QVariant, caret));
    return ApiResult<bool>::ok(true);
}

ApiResult<QList<InsertedBlock>> EditorDocumentBridge::insertIntoBlocks(const BlockHandle& target, const QList<BlockSpec>& blocks) {
    using R = ApiResult<QList<InsertedBlock>>;
    if (target.kind != BlockHandle::Kind::Block) {
        return fail<QList<InsertedBlock>>(ErrorCode::StaleTarget, QStringLiteral("The target is no longer valid"), // i18n-ignore: API protocol text stays English
                                          QJsonObject{{QStringLiteral("reason"), QStringLiteral("handle-expired")}});
    }
    QVariantList rows;
    QList<InsertedBlock> inserted;
    for (const auto& spec : blocks) {
        const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        rows.append(blockRowMap(spec, id));
        BlockHandle h;
        h.kind = BlockHandle::Kind::Block;
        h.registrationId = registrationId_;
        h.epoch = epoch();
        h.blockId = id;
        inserted.append(InsertedBlock{encodeBlockHandle(h), spec.type});
    }
    const QVariantMap plan{{QStringLiteral("kind"), QStringLiteral("insertAfter")},
                           {QStringLiteral("afterBlockId"), target.blockId},
                           {QStringLiteral("blocks"), rows}};
    QVariant applied;
    const bool invoked = host_ && QMetaObject::invokeMethod(host_, "applyDocumentEdit", Q_RETURN_ARG(QVariant, applied), Q_ARG(QVariant, plan));
    if (!invoked || !applied.toBool()) {
        return fail<QList<InsertedBlock>>(ErrorCode::StaleTarget, QStringLiteral("The editor did not accept the edit"), // i18n-ignore: API protocol text stays English
                                          QJsonObject{{QStringLiteral("reason"), QStringLiteral("block-deleted")}});
    }
    return R::ok(std::move(inserted));
}

ApiResult<QList<InsertedBlock>> EditorDocumentBridge::insertIntoText(const BlockHandle& target, const QList<BlockSpec>& blocks) {
    using R = ApiResult<QList<InsertedBlock>>;
    auto* doc = textDocument_ ? textDocument_->textDocument() : nullptr;
    const auto unsupported = [](const QString& why) {
        return fail<QList<InsertedBlock>>(ErrorCode::UnsupportedOperation, QStringLiteral("The block cannot be placed exactly in this page's Markdown"), // i18n-ignore: API protocol text stays English
                                          QJsonObject{{QStringLiteral("reason"), why}});
    };
    if (!doc || target.kind != BlockHandle::Kind::Text) return unsupported(QStringLiteral("no-document"));

    // Parse the exact text snapshot now (never the editor's debounced block spans).
    const auto text = liveText();
    if (doc->toPlainText() != text) return unsupported(QStringLiteral("text-model-mismatch"));
    const auto planned = planMarkdownInsert(text, target.ordinal, blocks);
    if (planned.is_err()) return R::err(planned.unwrap_err());
    const auto& plan = planned.unwrap();

    // The editor's own caret must not move: a caret exactly at the insertion point would be pushed past
    // the new text by Qt, so it is put back (no focus change either way).
    QVariant caret;
    if (host_) QMetaObject::invokeMethod(host_, "documentCaretState", Q_RETURN_ARG(QVariant, caret));

    QTextCursor cursor(doc);
    cursor.setPosition(static_cast<int>(plan.position));
    cursor.beginEditBlock();
    cursor.insertText(plan.text);
    cursor.endEditBlock();

    if (host_ && caret.isValid()) QMetaObject::invokeMethod(host_, "restoreDocumentCaret", Q_ARG(QVariant, caret));

    QList<InsertedBlock> inserted;
    for (int i = 0; i < blocks.size(); ++i) {
        BlockHandle h;
        h.kind = BlockHandle::Kind::Text;
        h.registrationId = registrationId_;
        h.epoch = epoch_;
        h.textSeq = textSeq_;
        h.ordinal = plan.firstNewOrdinal + i;
        inserted.append(InsertedBlock{encodeBlockHandle(h), blocks.at(i).type});
    }
    return R::ok(std::move(inserted));
}

ApiResult<QList<InsertedBlock>> EditorDocumentBridge::applyBatch(const QList<DocumentEditStep>& steps) {
    using R = ApiResult<QList<InsertedBlock>>;
    if (!markdown_) {
        if (!model_) {
            return fail<QList<InsertedBlock>>(ErrorCode::StaleTarget, QStringLiteral("The target is no longer valid"), // i18n-ignore: API protocol text stays English
                                              QJsonObject{{QStringLiteral("reason"), QStringLiteral("page-closed")}});
        }
        // Simulate all steps against the current block-ID list before mutating anything.
        QStringList simIds;
        const int initialCount = model_->count();
        simIds.reserve(initialCount);
        for (int i = 0; i < initialCount; ++i) simIds.append(model_->blockId(i));

        QVariantList batchOps;
        batchOps.reserve(steps.size());
        QList<InsertedBlock> inserted;

        const auto staleDeleted = []() {
            return fail<QList<InsertedBlock>>(ErrorCode::StaleTarget, QStringLiteral("The target block no longer exists"), // i18n-ignore: API protocol text stays English
                                              QJsonObject{{QStringLiteral("reason"), QStringLiteral("block-deleted")}});
        };

        for (const auto& step : steps) {
            const auto h = decodeBlockHandle(step.handle);
            if (!h || h->kind != BlockHandle::Kind::Block) {
                return fail<QList<InsertedBlock>>(ErrorCode::StaleTarget, QStringLiteral("The target is no longer valid"), // i18n-ignore: API protocol text stays English
                                                  QJsonObject{{QStringLiteral("reason"), QStringLiteral("handle-expired")}});
            }
            const int idx = static_cast<int>(simIds.indexOf(h->blockId));
            if (idx < 0) return staleDeleted();

            switch (step.kind) {
            case DocumentEditStep::Kind::InsertAfter: {
                QVariantList rows;
                rows.reserve(step.blocks.size());
                for (int k = 0; k < step.blocks.size(); ++k) {
                    const auto& spec = step.blocks.at(k);
                    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
                    rows.append(blockRowMap(spec, id));
                    simIds.insert(idx + 1 + k, id);
                    BlockHandle ih;
                    ih.kind = BlockHandle::Kind::Block;
                    ih.registrationId = registrationId_;
                    ih.epoch = epoch();
                    ih.blockId = id;
                    inserted.append(InsertedBlock{encodeBlockHandle(ih), spec.type});
                }
                batchOps.append(QVariantMap{{QStringLiteral("kind"), QStringLiteral("insertAfter")},
                                            {QStringLiteral("afterBlockId"), h->blockId},
                                            {QStringLiteral("blocks"), rows}});
                break;
            }
            case DocumentEditStep::Kind::Update: {
                batchOps.append(QVariantMap{{QStringLiteral("kind"), QStringLiteral("updateBlock")},
                                            {QStringLiteral("blockId"), h->blockId},
                                            {QStringLiteral("block"), blockRowMap(step.block)}});
                break;
            }
            case DocumentEditStep::Kind::Delete: {
                simIds.removeAt(idx);
                batchOps.append(QVariantMap{{QStringLiteral("kind"), QStringLiteral("deleteBlock")},
                                            {QStringLiteral("blockId"), h->blockId}});
                break;
            }
            case DocumentEditStep::Kind::Move: {
                const auto th = decodeBlockHandle(step.targetHandle);
                if (!th || th->kind != BlockHandle::Kind::Block) {
                    return fail<QList<InsertedBlock>>(ErrorCode::StaleTarget, QStringLiteral("The target is no longer valid"), // i18n-ignore: API protocol text stays English
                                                      QJsonObject{{QStringLiteral("reason"), QStringLiteral("handle-expired")}});
                }
                const int targetIdx = static_cast<int>(simIds.indexOf(th->blockId));
                if (targetIdx < 0) return staleDeleted();
                if (idx == targetIdx) {
                    return fail<QList<InsertedBlock>>(ErrorCode::InvalidArguments, QStringLiteral("handle and targetHandle must refer to different blocks"), // i18n-ignore: API protocol text stays English
                                                      QJsonObject{{QStringLiteral("reason"), QStringLiteral("same-block")}});
                }
                const bool beforePos = step.position == QLatin1String("before");
                const int toIdx = beforePos
                    ? (idx < targetIdx ? targetIdx - 1 : targetIdx)
                    : (idx < targetIdx ? targetIdx : targetIdx + 1);
                if (idx != toIdx) {
                    const QString movedId = simIds.takeAt(idx);
                    simIds.insert(toIdx, movedId);
                }
                batchOps.append(QVariantMap{{QStringLiteral("kind"), QStringLiteral("moveBlock")},
                                            {QStringLiteral("blockId"), h->blockId},
                                            {QStringLiteral("targetBlockId"), th->blockId},
                                            {QStringLiteral("position"), beforePos ? QStringLiteral("before") : QStringLiteral("after")}});
                break;
            }
            }
        }

        const QVariantMap plan{{QStringLiteral("kind"), QStringLiteral("batch")},
                               {QStringLiteral("operations"), batchOps}};
        QVariant applied;
        const bool invoked = host_ && QMetaObject::invokeMethod(host_, "applyDocumentEdit", Q_RETURN_ARG(QVariant, applied), Q_ARG(QVariant, plan));
        if (!invoked || !applied.toBool()) {
            return fail<QList<InsertedBlock>>(ErrorCode::StaleTarget, QStringLiteral("The editor did not accept the edit"), // i18n-ignore: API protocol text stays English
                                              QJsonObject{{QStringLiteral("reason"), QStringLiteral("block-deleted")}});
        }
        return R::ok(std::move(inserted));
    }

    auto* doc = textDocument_ ? textDocument_->textDocument() : nullptr;
    if (!doc) {
        return fail<QList<InsertedBlock>>(ErrorCode::UnsupportedOperation, QStringLiteral("The batch cannot be applied in this page's Markdown"), // i18n-ignore: API protocol text stays English
                                          QJsonObject{{QStringLiteral("reason"), QStringLiteral("no-document")}});
    }
    const auto text = liveText();
    if (doc->toPlainText() != text) {
        return fail<QList<InsertedBlock>>(ErrorCode::UnsupportedOperation, QStringLiteral("The batch cannot be applied in this page's Markdown"), // i18n-ignore: API protocol text stays English
                                          QJsonObject{{QStringLiteral("reason"), QStringLiteral("text-model-mismatch")}});
    }
    const auto planned = planMarkdownBatch(text, steps);
    if (planned.is_err()) return R::err(planned.unwrap_err());
    const auto& plan = planned.unwrap();

    applyTextEdit(doc, plan.removeStart, plan.removeEnd, plan.insertText);

    QList<InsertedBlock> inserted;
    inserted.reserve(plan.insertedOrdinals.size());
    for (const auto& [ordinal, type] : plan.insertedOrdinals) {
        inserted.append(InsertedBlock{handleForOrdinal(ordinal), type});
    }
    return R::ok(std::move(inserted));
}

ApiResult<bool> EditorDocumentBridge::replaceSelection(const QString& anchorId, int start, int end,
                                                       const QString& expectedText,
                                                       const QString& replacementText) {
    if (!markdown_) {
        if (!model_) {
            return fail<bool>(ErrorCode::StaleTarget, QStringLiteral("The target is no longer valid"), // i18n-ignore: API protocol text stays English
                              QJsonObject{{QStringLiteral("reason"), QStringLiteral("page-closed")}});
        }
        const int rowIdx = anchorId.isEmpty() ? -1 : model_->indexForBlockId(anchorId);
        if (rowIdx < 0) {
            return fail<bool>(ErrorCode::StaleTarget, QStringLiteral("The target block no longer exists"), // i18n-ignore: API protocol text stays English
                              QJsonObject{{QStringLiteral("reason"), QStringLiteral("block-deleted")}});
        }
        const QString current = model_->get(rowIdx).value(QStringLiteral("content")).toString();
        if (start < 0 || end < start || end > current.size()
            || current.mid(start, end - start) != expectedText) {
            return fail<bool>(ErrorCode::StaleTarget, QStringLiteral("The selection changed before it could be replaced"), // i18n-ignore: API protocol text stays English
                              QJsonObject{{QStringLiteral("reason"), QStringLiteral("selection-changed")}});
        }
        const QVariantMap plan{{QStringLiteral("kind"), QStringLiteral("replaceSelection")},
                               {QStringLiteral("blockId"), anchorId},
                               {QStringLiteral("start"), start},
                               {QStringLiteral("end"), end},
                               {QStringLiteral("text"), replacementText}};
        QVariant applied;
        const bool invoked = host_ && QMetaObject::invokeMethod(host_, "applyDocumentEdit", Q_RETURN_ARG(QVariant, applied), Q_ARG(QVariant, plan));
        if (!invoked || !applied.toBool()) {
            return fail<bool>(ErrorCode::StaleTarget, QStringLiteral("The editor did not accept the edit"), // i18n-ignore: API protocol text stays English
                              QJsonObject{{QStringLiteral("reason"), QStringLiteral("selection-changed")}});
        }
        return ApiResult<bool>::ok(true);
    }

    auto* doc = textDocument_ ? textDocument_->textDocument() : nullptr;
    if (!doc) {
        return fail<bool>(ErrorCode::UnsupportedOperation, QStringLiteral("The Markdown document is not available"), // i18n-ignore: API protocol text stays English
                          QJsonObject{{QStringLiteral("reason"), QStringLiteral("no-document")}});
    }
    const QString docText = doc->toPlainText();
    if (start < 0 || end < start || end > docText.size()
        || docText.mid(start, end - start) != expectedText) {
        return fail<bool>(ErrorCode::StaleTarget, QStringLiteral("The selection changed before it could be replaced"), // i18n-ignore: API protocol text stays English
                          QJsonObject{{QStringLiteral("reason"), QStringLiteral("selection-changed")}});
    }
    applyTextEdit(doc, start, end, replacementText);
    return ApiResult<bool>::ok(true);
}

void EditorDocumentBridge::syncFromStorage() {
    if (host_ && !dirty()) QMetaObject::invokeMethod(host_, "syncFromStorage");
}

bool EditorDocumentBridge::flush() {
    QVariant ok;
    if (!host_ || !QMetaObject::invokeMethod(host_, "flushIfDirty", Q_RETURN_ARG(QVariant, ok))) return false;
    return ok.toBool();
}

} // namespace zinc::ui
