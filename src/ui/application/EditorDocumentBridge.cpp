#include "ui/application/EditorDocumentBridge.hpp"

#include <QTextCursor>
#include <QTextDocument>
#include <QUuid>
#include <QVariantList>
#include <QVariantMap>

#include "application/DocumentTransform.hpp"
#include "ui/application/MarkdownSplice.hpp"

namespace zinc::ui {

using namespace application;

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

ApiResult<QList<InsertedBlock>> EditorDocumentBridge::insertAfter(const BlockHandle& target, const QList<BlockSpec>& blocks) {
    return markdown_ ? insertIntoText(target, blocks) : insertIntoBlocks(target, blocks);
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
        const bool code = spec.type == QLatin1String("code");
        rows.append(QVariantMap{{QStringLiteral("blockId"), id},
                                {QStringLiteral("blockType"), spec.type},
                                {QStringLiteral("content"), blockContent(spec)},
                                {QStringLiteral("depth"), 0},
                                {QStringLiteral("checked"), false},
                                {QStringLiteral("collapsed"), false},
                                {QStringLiteral("language"), code ? spec.language : QString()},
                                {QStringLiteral("headingLevel"), 0}});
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

void EditorDocumentBridge::syncFromStorage() {
    if (host_ && !dirty()) QMetaObject::invokeMethod(host_, "syncFromStorage");
}

bool EditorDocumentBridge::flush() {
    QVariant ok;
    if (!host_ || !QMetaObject::invokeMethod(host_, "flushIfDirty", Q_RETURN_ARG(QVariant, ok))) return false;
    return ok.toBool();
}

} // namespace zinc::ui
