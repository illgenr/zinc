.pragma library

function appendStyle(match, style) {
    if (!match || match.length === 0) return match
    if (match.match(/\sstyle\s*=/i)) {
        return match.replace(/\sstyle\s*=\s*"([^"]*)"/i, function(_, existing) {
            const separator = existing.length > 0 && existing[existing.length - 1] !== ";" ? ";" : ""
            return " style=\"" + existing + separator + style + "\""
        })
    }
    return match.substring(0, match.length - 1) + " style=\"" + style + "\">"
}

function styleTags(html, tagNames, style) {
    let out = html || ""
    for (let i = 0; i < tagNames.length; i++) {
        const tag = tagNames[i]
        const re = new RegExp("<" + tag + "(\\s[^>]*)?>", "gi")
        out = out.replace(re, function(match) { return appendStyle(match, style) })
    }
    return out
}

function fontStyle(fontFamily, pixelSize, extra) {
    let style = "font-family:" + fontFamily + ";font-size:" + pixelSize + "px;"
    if (extra && extra.length > 0) style += extra
    return style
}

function bodyText(html, fontFamily, pixelSize, extra) {
    return styleTags(html, ["p", "li"], fontStyle(fontFamily, pixelSize, extra))
}

function headingText(html, fontFamily, level, h1Size, h2Size, h3Size) {
    const size = level === 1 ? h1Size : (level === 2 ? h2Size : h3Size)
    return bodyText(html, fontFamily, size, "font-weight:700;")
}

function escapeHtml(text) {
    return (text || "")
        .replace(/&/g, "&amp;")
        .replace(/</g, "&lt;")
        .replace(/>/g, "&gt;")
        .replace(/"/g, "&quot;")
}

function listLine(line) {
    const bullet = (line || "").match(/^(\s*)([-*•])\s+([\s\S]*)$/)
    if (bullet) {
        return {
            indent: Math.floor((bullet[1] || "").length / 2),
            marker: "•",
            text: bullet[3] || "",
        }
    }
    const ordered = (line || "").match(/^(\s*)(\d+[.)])\s+([\s\S]*)$/)
    if (ordered) {
        return {
            indent: Math.floor((ordered[1] || "").length / 2),
            marker: ordered[2] || "1.",
            text: ordered[3] || "",
        }
    }
    return null
}

function isListText(markdown) {
    const lines = (markdown || "").split("\n")
    let hasList = false
    for (let i = 0; i < lines.length; i++) {
        if (lines[i].trim().length === 0) continue
        if (!listLine(lines[i])) return false
        hasList = true
    }
    return hasList
}

function plainListText(markdown, fontFamily, pixelSize, extra, renderInline) {
    const baseStyle = fontStyle(fontFamily, pixelSize, extra)
    const formatInline = typeof renderInline === "function" ? renderInline : escapeHtml
    const markerWidth = 26
    const indentWidth = 22
    const rows = (markdown || "").split("\n").map(function(line) {
        if (line.trim().length === 0) {
            return "<div style=\"" + baseStyle + "\">&nbsp;</div>"
        }
        const item = listLine(line)
        if (!item) {
            return "<div style=\"" + baseStyle + "\">" + formatInline(line) + "</div>"
        }
        const margin = item.indent * indentWidth
        return "<div style=\"" + baseStyle + "margin-left:" + margin + "px;\">" +
               "<span style=\"display:inline-block;width:" + markerWidth + "px;\">" +
               escapeHtml(item.marker) + "&nbsp;</span>" +
               formatInline(item.text) +
               "</div>"
    })
    return rows.join("")
}
