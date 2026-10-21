.pragma library
// Pure helpers for moving and resizing the desktop settings dialog.
// Rects are plain { x, y, width, height } objects in the dialog's parent coordinates.

function clamp(value, low, high) {
    return Math.max(low, Math.min(high, value))
}

function centeredRect(width, height, boundsWidth, boundsHeight) {
    return {
        x: (boundsWidth - width) / 2,
        y: (boundsHeight - height) / 2,
        width: width,
        height: height
    }
}

function movedRect(rect, dx, dy) {
    return { x: rect.x + dx, y: rect.y + dy, width: rect.width, height: rect.height }
}

// edges: { left, right, top, bottom } — which sides follow the pointer.
function resizedRect(rect, edges, dx, dy, minWidth, minHeight) {
    const right = rect.x + rect.width
    const bottom = rect.y + rect.height
    const width = edges.left ? Math.max(minWidth, rect.width - dx)
                : edges.right ? Math.max(minWidth, rect.width + dx)
                : rect.width
    const height = edges.top ? Math.max(minHeight, rect.height - dy)
                 : edges.bottom ? Math.max(minHeight, rect.height + dy)
                 : rect.height
    return {
        x: edges.left ? right - width : rect.x,
        y: edges.top ? bottom - height : rect.y,
        width: width,
        height: height
    }
}

// Keeps the rect inside the bounds, shrinking it (not below the minimum) when the bounds are smaller.
function fitRect(rect, minWidth, minHeight, boundsWidth, boundsHeight) {
    const width = clamp(rect.width, Math.min(minWidth, boundsWidth), Math.max(0, boundsWidth))
    const height = clamp(rect.height, Math.min(minHeight, boundsHeight), Math.max(0, boundsHeight))
    return {
        x: clamp(rect.x, 0, Math.max(0, boundsWidth - width)),
        y: clamp(rect.y, 0, Math.max(0, boundsHeight - height)),
        width: width,
        height: height
    }
}

function cursorForEdges(edges) {
    if (!edges) return Qt.ArrowCursor
    const horizontal = !!(edges.left || edges.right)
    const vertical = !!(edges.top || edges.bottom)
    if (horizontal && vertical) {
        return (!!edges.left === !!edges.top) ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
    }
    return horizontal ? Qt.SizeHorCursor : Qt.SizeVerCursor
}
