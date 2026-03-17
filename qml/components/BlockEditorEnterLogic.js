// Shared pure logic used by BlockEditor for Enter-key behavior.
.pragma library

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

    if (blockType === "kanban") {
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
    const newBlockType = (blockType === "todo") ? "todo" : (blockType === "bulleted" ? "bulleted" : "paragraph")
    const initialContent = blockType === "bulleted" ? "• " : ""
    const focusCursorPos = blockType === "bulleted" ? 2 : 0

    return {
        kind: "insert",
        insertIndex: insertIndex,
        newBlockType: newBlockType,
        initialContent: initialContent,
        focusCursorPos: focusCursorPos,
    }
}
