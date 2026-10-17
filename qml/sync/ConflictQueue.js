// Pure queue logic for the sync conflict dialog.
.pragma library

// A page is pending when its conflict is already shown or queued, so the
// pageConflictsChanged + pageConflictDetected pair can't queue it twice.
function isPending(activePageId, queue, pageId) {
    if (!pageId) return false
    if (activePageId === pageId) return true
    return (queue || []).some(conflict => !!conflict && conflict.pageId === pageId)
}

// Returns the first queued conflict still outstanding and the queue after it,
// dropping entries resolved while they waited.
function nextOutstanding(queue, isOutstanding) {
    const entries = queue || []
    const index = entries.findIndex(conflict => !!conflict && !!conflict.pageId && isOutstanding(conflict.pageId))
    if (index < 0) return { next: null, remaining: [] }
    return { next: entries[index], remaining: entries.slice(index + 1) }
}
