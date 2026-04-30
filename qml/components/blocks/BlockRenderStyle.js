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
