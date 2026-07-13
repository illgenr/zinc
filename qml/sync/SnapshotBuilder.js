.pragma library
/**
 * SnapshotBuilder - Shared logic for building and chunking PagesSnapshot payloads.
 * Used by Main.qml (live sync) and PairingDialog.qml (pairing sync).
 */

/**
 * Build base payload object. Options may include:
 * - workspaceId (required)
 * - workspaceProposal, workspaceDecisionLocked, deviceName, userName,
 *   sharePairingRequested (optional, for pairing)
 * - full, pages, deletedPages, notebooks, deletedNotebooks, attachments
 */
function buildPayloadBase(workspaceId, options) {
    var opts = options || {}
    var payload = {
        v: 3,
        full: opts.full === true,
        pages: opts.pages || [],
        deletedPages: opts.deletedPages || [],
        notebooks: opts.notebooks || [],
        deletedNotebooks: opts.deletedNotebooks || [],
        attachments: opts.attachments || []
    }
    if (opts.shareChannelId !== undefined) {
        payload.shareChannelId = opts.shareChannelId
    } else {
        payload.workspaceId = workspaceId
    }
    if (opts.workspaceProposal !== undefined) {
        payload.workspaceProposal = opts.workspaceProposal
    }
    if (opts.workspaceDecisionLocked !== undefined) {
        payload.workspaceDecisionLocked = opts.workspaceDecisionLocked
    }
    if (opts.deviceName !== undefined) {
        payload.deviceName = opts.deviceName
    }
    if (opts.userName !== undefined) {
        payload.userName = opts.userName
    }
    if (opts.sharePairingRequested !== undefined) {
        payload.sharePairingRequested = opts.sharePairingRequested
    }
    if (opts.directSharePairing !== undefined) {
        payload.directSharePairing = opts.directSharePairing
    }
    return payload
}

/**
 * Compute payload size in bytes (JSON string length).
 */
function payloadSize(payload) {
    return JSON.stringify(payload).length
}

/**
 * Advance cursor from a list of items. Returns { cursorAt, cursorId }.
 */
function advanceCursorFrom(items, cursorAt, cursorId, cursorAtField, idField) {
    if (!items) return { cursorAt: cursorAt, cursorId: cursorId }
    for (var i = 0; i < items.length; i++) {
        var entry = items[i]
        var updatedAt = entry[cursorAtField] || ""
        var entryId = entry[idField] || ""
        if (cursorAt === "" || updatedAt > cursorAt || (updatedAt === cursorAt && entryId > cursorId)) {
            cursorAt = updatedAt
            cursorId = entryId
        }
    }
    return { cursorAt: cursorAt, cursorId: cursorId }
}

/**
 * Collect attachment IDs referenced in page content.
 */
function collectAttachmentIdsFromPages(pages) {
    var unique = {}
    var out = []
    if (!pages) return out
    var re = new RegExp("image://attachments/([0-9a-fA-F-]{36})", "g")
    for (var i = 0; i < pages.length; i++) {
        var p = pages[i] || {}
        var md = p.contentMarkdown || ""
        var m
        while ((m = re.exec(md)) !== null) {
            var id = m[1] || ""
            if (id !== "" && !unique[id]) {
                unique[id] = true
                out.push(id)
            }
        }
    }
    return out
}

/**
 * Filter attachments to only those not yet sent to peer (after cursor).
 * Avoids re-sending the same image blobs on every page update.
 */
function filterAttachmentsNotYetSent(attachments, cursorAt, cursorId, cursorAtField, idField) {
    if (!attachments || attachments.length === 0) return attachments
    if (!cursorAt || cursorAt === "") return attachments
    var out = []
    for (var i = 0; i < attachments.length; i++) {
        var entry = attachments[i] || {}
        var updatedAt = entry[cursorAtField] || ""
        var entryId = (entry.attachmentId || entry.id || "").toString()
        if (updatedAt > cursorAt || (updatedAt === cursorAt && entryId > cursorId)) {
            out.push(entry)
        }
    }
    return out
}

/**
 * Merge two attachment lists, deduplicating by id.
 */
function mergeAttachments(primaryList, extraList) {
    var seen = {}
    var out = []

    function add(list) {
        if (!list) return
        for (var i = 0; i < list.length; i++) {
            var entry = list[i] || {}
            var id = entry.attachmentId || entry.id || ""
            if (id === "" || seen[id]) continue
            seen[id] = true
            out.push(entry)
        }
    }

    add(primaryList)
    add(extraList)
    return out
}

/**
 * Build and emit chunked payloads. Calls sendChunk(payload) for each chunk.
 * Returns the updated chunkIndex (for tracking full flag).
 * basePayload: object from buildPayloadBase
 * itemsByCategory: { pages, deletedPages, notebooks, deletedNotebooks, attachments }
 * full: whether this is a full sync
 * maxPayloadBytes: max size per chunk
 * sendChunk: function(payload) to send each chunk
 */
function emitChunkedPayloads(basePayload, itemsByCategory, full, maxPayloadBytes, sendChunk) {
    var chunkIndex = 0
    var items = itemsByCategory || {}

    function emitChunk(category, chunkItems) {
        if (!chunkItems || chunkItems.length === 0) return
        var payload = {}
        for (var k in basePayload) payload[k] = basePayload[k]
        payload.pages = []
        payload.deletedPages = []
        payload.notebooks = []
        payload.deletedNotebooks = []
        payload.attachments = []
        if (category === "pages") payload.pages = chunkItems
        else if (category === "deletedPages") payload.deletedPages = chunkItems
        else if (category === "notebooks") payload.notebooks = chunkItems
        else if (category === "deletedNotebooks") payload.deletedNotebooks = chunkItems
        else payload.attachments = chunkItems
        payload.full = full && chunkIndex === 0
        sendChunk(payload)
        chunkIndex++
    }

    function emitChunkedList(categoryItems, category) {
        if (!categoryItems || categoryItems.length === 0) return
        var current = []
        for (var i = 0; i < categoryItems.length; i++) {
            var next = current.concat([categoryItems[i]])
            var chunkFull = full && chunkIndex === 0
            var payload = {}
            for (var k in basePayload) payload[k] = basePayload[k]
            payload.pages = []
            payload.deletedPages = []
            payload.notebooks = []
            payload.deletedNotebooks = []
            payload.attachments = []
            if (category === "pages") payload.pages = next
            else if (category === "deletedPages") payload.deletedPages = next
            else if (category === "notebooks") payload.notebooks = next
            else if (category === "deletedNotebooks") payload.deletedNotebooks = next
            else payload.attachments = next
            payload.full = chunkFull
            var size = payloadSize(payload)
            if (current.length > 0 && size > maxPayloadBytes) {
                var flushPayload = {}
                for (var k in basePayload) flushPayload[k] = basePayload[k]
                flushPayload.pages = []
                flushPayload.deletedPages = []
                flushPayload.notebooks = []
                flushPayload.deletedNotebooks = []
                flushPayload.attachments = []
                if (category === "pages") flushPayload.pages = current
                else if (category === "deletedPages") flushPayload.deletedPages = current
                else if (category === "notebooks") flushPayload.notebooks = current
                else if (category === "deletedNotebooks") flushPayload.deletedNotebooks = current
                else flushPayload.attachments = current
                flushPayload.full = full && chunkIndex === 0
                sendChunk(flushPayload)
                chunkIndex++
                current = [categoryItems[i]]
            } else {
                current = next
            }
        }
        if (current.length > 0) {
            var payload = {}
            for (var k in basePayload) payload[k] = basePayload[k]
            payload.pages = []
            payload.deletedPages = []
            payload.notebooks = []
            payload.deletedNotebooks = []
            payload.attachments = []
            if (category === "pages") payload.pages = current
            else if (category === "deletedPages") payload.deletedPages = current
            else if (category === "notebooks") payload.notebooks = current
            else if (category === "deletedNotebooks") payload.deletedNotebooks = current
            else payload.attachments = current
            payload.full = full && chunkIndex === 0
            sendChunk(payload)
            chunkIndex++
        }
    }

    emitChunkedList(items.pages || [], "pages")
    emitChunkedList(items.deletedPages || [], "deletedPages")
    emitChunkedList(items.notebooks || [], "notebooks")
    emitChunkedList(items.deletedNotebooks || [], "deletedNotebooks")
    emitChunkedList(items.attachments || [], "attachments")

    return chunkIndex
}
