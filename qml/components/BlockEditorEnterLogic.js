// Shared pure logic used by BlockEditor for Enter-key behavior.
.pragma library

function orderedListItem(content) {
    const line = content || ""
    const match = line.match(/^(\s*)(\d+)([.)])\s+([\s\S]*)$/)
    if (!match) return null
    return {
        indent: match[1] || "",
        number: parseInt(match[2], 10),
        delimiter: match[3] || ".",
        text: match[4] || "",
    }
}

function bulletListMarker(content) {
    const line = content || ""
    const match = line.match(/^(\s*)([-*•])\s+([\s\S]*)$/)
    if (!match) return null
    return {
        indent: match[1] || "",
        marker: match[2] || "-",
        text: match[3] || "",
    }
}

function enterAction(params) {
    const blockIndex = params && ("blockIndex" in params) ? params.blockIndex : -1
    const cursorPos = params && ("cursorPos" in params) ? params.cursorPos : -1
    const blockType = params && ("blockType" in params) ? (params.blockType || "paragraph") : "paragraph"
    const content = params && ("content" in params) ? (params.content || "") : ""
    const trimmed = content.trim()

    if (blockIndex < 0) {
        return { kind: "noop" }
    }

    if (blockType === "todo" && content.length === 0) {
        return { kind: "convertTodoToParagraph" }
    }

    if (blockType === "bulleted" && (trimmed === "" || trimmed === "•" || trimmed === "-" || trimmed === "*")) {
        return { kind: "convertBulletedToParagraph" }
    }

    const bullet = blockType === "bulleted" ? bulletListMarker(content) : null
    const ordered = blockType === "code" ? null : orderedListItem(content)
    if (ordered && ordered.text.trim() === "") {
        return { kind: "convertNumberedToParagraph" }
    }

    if (blockType === "kanban" || blockType === "recurring" || blockType === "calendar" || blockType === "code") {
        return {
            kind: "insert",
            insertIndex: blockIndex + 1,
            newBlockType: "paragraph",
            initialContent: "",
            focusCursorPos: 0,
        }
    }

    const insertAbove = cursorPos === 0 && content.length > 0
    const insertIndex = insertAbove ? blockIndex : (blockIndex + 1)
    const continuesOrdered = ordered && !insertAbove
    const newBlockType = (blockType === "todo") ? "todo" : (blockType === "bulleted" ? "bulleted" : "paragraph")
    const initialContent = continuesOrdered
        ? (ordered.indent + (ordered.number + 1) + ordered.delimiter + " ")
        : (blockType === "bulleted" ? ((bullet ? bullet.indent + bullet.marker : "-") + " ") : "")
    const focusCursorPos = continuesOrdered ? initialContent.length : (blockType === "bulleted" ? initialContent.length : 0)

    return {
        kind: "insert",
        insertIndex: insertIndex,
        newBlockType: newBlockType,
        initialContent: initialContent,
        focusCursorPos: focusCursorPos,
    }
}
