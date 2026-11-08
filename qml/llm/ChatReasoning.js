.pragma library

// Pure helpers for model reasoning ("thinking") in chat replies.

const openTag = "<think>"
const closeTag = "</think>"

// Length of the end of `text` that could be the start of `tag`, so a tag split across
// stream chunks is held back instead of shown.
function partialTagLength(text, tag) {
    for (let n = Math.min(tag.length - 1, text.length); n > 0; --n) {
        if (text.slice(text.length - n) === tag.slice(0, n)) return n
    }
    return 0
}

function withoutPartialTag(text, tag) {
    return text.slice(0, text.length - partialTagLength(text, tag))
}

// Splits the answer text received so far into { reasoning, answer }. Reasoning is a
// leading <think>...</think> block, or everything before a </think> that has no opening
// tag (the chat template opened it, as LFM and Qwen templates do). The result changes as
// more text streams in, so callers recompute it from the whole text each time.
function splitThinking(raw) {
    const text = String(raw || "")
    const lead = text.length - text.replace(/^\s+/, "").length
    const rest = text.slice(lead)

    if (rest.startsWith(openTag)) {
        const inner = rest.slice(openTag.length)
        const close = inner.indexOf(closeTag)
        if (close < 0) return { reasoning: withoutPartialTag(inner, closeTag).trim(), answer: "" }
        return { reasoning: inner.slice(0, close).trim(), answer: inner.slice(close + closeTag.length).replace(/^\s+/, "") }
    }
    if (openTag.startsWith(rest) && rest !== "") return { reasoning: "", answer: "" }

    const close = text.indexOf(closeTag)
    if (close >= 0 && text.lastIndexOf(openTag, close) < 0) {
        return { reasoning: text.slice(0, close).trim(), answer: text.slice(close + closeTag.length).replace(/^\s+/, "") }
    }
    return { reasoning: "", answer: text }
}

// What happens to a reply's reasoning: kept in a "collapsed" or "expanded" toggle block
// above the answer, or shown while streaming and then removed ("discard").
function traceMode(value) {
    return value === "expanded" || value === "discard" ? value : "collapsed"
}
