.pragma library

function columnLabel(index) {
    let label = ""
    for (let n = index + 1; n > 0; n = Math.floor((n - 1) / 26))
        label = String.fromCharCode(65 + (n - 1) % 26) + label
    return label
}

// A small expression parser: formula text is never executed as JavaScript.
function display(rows, row, column) {
    const visiting = new Set()
    function columnIndex(label) {
        return label.split("").reduce((n, ch) => n * 26 + ch.charCodeAt(0) - 64, 0) - 1
    }
    function cell(r, c, sum) {
        if (r < 0 || r >= rows.length || c < 0 || c >= rows[0].length) throw "#REF!"
        const key = r + ":" + c
        if (visiting.has(key)) throw "#CYCLE!"
        const raw = rows[r][c].trim()
        if (!raw.startsWith("=")) {
            if (raw === "") return 0
            const value = Number(raw)
            if (!Number.isFinite(value)) {
                if (sum) return 0
                throw "#VALUE!"
            }
            return value
        }
        visiting.add(key)
        const result = evaluate(raw.slice(1))
        visiting.delete(key)
        return result
    }
    function evaluate(source) {
        const tokens = source.toUpperCase().match(/(?:\d+(?:\.\d*)?|\.\d+)(?:E[+-]?\d+)?|[A-Z]+[0-9]*|[^\s]/g) || []
        let position = 0
        function take(token) {
            if (tokens[position] !== token) return false
            ++position
            return true
        }
        function endpoint(token) {
            const match = /^([A-Z]+)?([1-9][0-9]*)?$/.exec(token || "")
            if (!match || (!match[1] && !match[2])) throw "#REF!"
            return { row: match[2] ? Number(match[2]) - 1 : null,
                     column: match[1] ? columnIndex(match[1]) : null }
        }
        function range() {
            const start = endpoint(tokens[position++])
            ++position // colon
            const end = endpoint(tokens[position++])
            if ((start.row === null) !== (end.row === null) ||
                (start.column === null) !== (end.column === null)) throw "#REF!"
            const top = start.row === null ? 0 : Math.min(start.row, end.row)
            const bottom = end.row === null ? rows.length - 1 : Math.max(start.row, end.row)
            const left = start.column === null ? 0 : Math.min(start.column, end.column)
            const right = end.column === null ? rows[0].length - 1 : Math.max(start.column, end.column)
            if (bottom >= rows.length || right >= rows[0].length) throw "#REF!"
            let total = 0
            for (let r = top; r <= bottom; ++r)
                for (let c = left; c <= right; ++c) total += cell(r, c, true)
            return total
        }
        function primary() {
            if (take("(")) {
                const value = expression()
                if (!take(")")) throw "#ERROR!"
                return value
            }
            if (take("SUM")) {
                if (!take("(")) throw "#ERROR!"
                let total = 0
                if (take(")")) return total
                do {
                    if (tokens[position + 1] === ":") total += range()
                    else if (/^[A-Z]+[1-9][0-9]*$/.test(tokens[position] || "") &&
                             [",", ")"].indexOf(tokens[position + 1]) >= 0) {
                        const ref = endpoint(tokens[position++])
                        total += cell(ref.row, ref.column, true)
                    } else total += expression()
                } while (take(","))
                if (!take(")")) throw "#ERROR!"
                return total
            }
            const token = tokens[position++] || ""
            if (/^[A-Z]+[1-9][0-9]*$/.test(token)) {
                const ref = endpoint(token)
                return cell(ref.row, ref.column, false)
            }
            if (!/^(?:\d+(?:\.\d*)?|\.\d+)(?:E[+-]?\d+)?$/.test(token)) throw "#ERROR!"
            return Number(token)
        }
        function power() {
            const value = primary()
            return take("^") ? Math.pow(value, unary()) : value
        }
        function unary() {
            if (take("+")) return unary()
            if (take("-")) return -unary()
            return power()
        }
        function product() {
            let value = unary()
            while (tokens[position] === "*" || tokens[position] === "/") {
                const op = tokens[position++]
                const rhs = unary()
                if (op === "/" && rhs === 0) throw "#DIV/0!"
                value = op === "*" ? value * rhs : value / rhs
            }
            return value
        }
        function expression() {
            let value = product()
            while (tokens[position] === "+" || tokens[position] === "-") {
                const op = tokens[position++]
                const rhs = product()
                value = op === "+" ? value + rhs : value - rhs
            }
            return value
        }
        const result = expression()
        if (position !== tokens.length) throw "#ERROR!"
        if (!Number.isFinite(result)) throw "#NUM!"
        return result
    }
    const raw = rows[row][column]
    if (!raw.trim().startsWith("=")) return raw
    try { return String(cell(row, column, false)) }
    catch (error) { return typeof error === "string" ? error : "#ERROR!" }
}
