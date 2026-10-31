.pragma library

// Pure helpers for the calendar block. A calendar is
// { view, year, month, start, mondayFirst, weekNumbers, crossPast, source, scope, days }
// where view is "month", "week" or "year", month is 1-12, start is the first day of a week view
// and days maps "yyyy-MM-dd" to a list of item strings. With source "journal" the days show the
// notes instead (DataStore.journalEntries): day pages and dated lines, from every page or, with
// scope "page", from the calendar's page and the pages under it. Dates are handled as ISO strings and
// computed in UTC so daylight-saving changes never shift a day. Every helper returns a new
// calendar and never mutates its input. The period rules match MarkdownBlocks.cpp, which writes
// the same grid as Markdown tables.

const views = ["month", "week", "year"]

function pad(number, width) {
    const text = String(number)
    return text.length >= width ? text : "0".repeat(width - text.length) + text
}

function isoOfUtc(date) {
    return pad(date.getUTCFullYear(), 4) + "-" + pad(date.getUTCMonth() + 1, 2) + "-" + pad(date.getUTCDate(), 2)
}

// A local JS Date (e.g. new Date()) as the user's calendar day.
function isoOf(date) {
    return pad(date.getFullYear(), 4) + "-" + pad(date.getMonth() + 1, 2) + "-" + pad(date.getDate(), 2)
}

function isValidIso(text) {
    const m = /^(\d{4})-(\d{2})-(\d{2})$/.exec(String(text || ""))
    if (!m) return false
    return isoOfUtc(utcOf(text)) === text
}

function utcOf(iso) {
    const parts = String(iso).split("-").map(Number)
    return new Date(Date.UTC(parts[0], parts[1] - 1, parts[2]))
}

function makeIso(year, month, day) {
    return isoOfUtc(new Date(Date.UTC(year, month - 1, day)))
}

function addDays(iso, count) {
    const date = utcOf(iso)
    date.setUTCDate(date.getUTCDate() + count)
    return isoOfUtc(date)
}

// 0 is Sunday, as in Date.getDay() and Qt's QML Locale.dayName().
function dayOfWeek(iso) {
    return utcOf(iso).getUTCDay()
}

function weekStart(iso, mondayFirst) {
    const day = dayOfWeek(iso)
    return addDays(iso, -(mondayFirst ? (day + 6) % 7 : day))
}

function isoWeekNumber(iso) {
    const date = utcOf(iso)
    date.setUTCDate(date.getUTCDate() + 3 - (date.getUTCDay() + 6) % 7) // Thursday of the ISO week
    const firstThursday = new Date(Date.UTC(date.getUTCFullYear(), 0, 4))
    firstThursday.setUTCDate(firstThursday.getUTCDate() + 3 - (firstThursday.getUTCDay() + 6) % 7)
    return 1 + Math.round((date - firstThursday) / (7 * 86400000))
}

function daysInMonth(year, month) {
    return new Date(Date.UTC(year, month, 0)).getUTCDate()
}

// Weekday indexes (0 = Sunday) in display order.
function weekdayOrder(mondayFirst) {
    return mondayFirst ? [1, 2, 3, 4, 5, 6, 0] : [0, 1, 2, 3, 4, 5, 6]
}

function today() {
    return isoOf(new Date())
}

function cleanItems(items) {
    return Array.isArray(items)
        ? items.map(item => String(item === undefined || item === null ? "" : item)) : []
}

function normalize(parsed, todayIso) {
    const source = parsed && typeof parsed === "object" ? parsed : {}
    const now = isValidIso(todayIso) ? todayIso : today()
    const mondayFirst = !!source.mondayFirst
    const year = Number(source.year)
    const month = Number(source.month)
    const days = {}
    const sourceDays = source.days && typeof source.days === "object" ? source.days : {}
    Object.keys(sourceDays).forEach(key => {
        const items = cleanItems(sourceDays[key])
        if (isValidIso(key) && items.length > 0) days[key] = items
    })
    return {
        view: views.indexOf(source.view) >= 0 ? source.view : "month",
        year: Number.isInteger(year) && year >= 1 && year <= 9999 ? year : Number(now.slice(0, 4)),
        month: Number.isInteger(month) && month >= 1 && month <= 12 ? month : Number(now.slice(5, 7)),
        start: isValidIso(source.start) ? source.start : weekStart(now, mondayFirst),
        mondayFirst: mondayFirst,
        weekNumbers: !!source.weekNumbers,
        crossPast: !!source.crossPast,
        source: source.source === "journal" ? "journal" : "calendar",
        scope: source.source === "journal" && source.scope === "page" ? "page" : "all",
        days: days
    }
}

function parse(content, todayIso) {
    try {
        return normalize(JSON.parse(content || ""), todayIso)
    } catch (e) {
        return normalize(null, todayIso)
    }
}

// A new calendar for the period that contains `todayIso`; source is "calendar" (the default) or "journal".
function create(view, todayIso, source) {
    return normalize({ view: view, source: source }, todayIso)
}

function isJournal(calendar) {
    return calendar.source === "journal"
}

function withFields(calendar, fields) {
    return Object.assign({}, calendar, fields)
}

function monthPeriod(year, month, mondayFirst) {
    const first = makeIso(year, month, 1)
    const last = makeIso(year, month, daysInMonth(year, month))
    const weeks = []
    for (let day = weekStart(first, mondayFirst); day <= last; day = addDays(day, 7)) weeks.push(day)
    return { year: year, month: month, first: first, last: last, weekStarts: weeks }
}

// What decides the grid; items and display options do not. The UI rebuilds the grid only when
// this changes, so typing in a day never recreates the cells.
function periodKey(calendar) {
    return JSON.stringify({
        view: calendar.view,
        year: calendar.view === "week" ? 0 : calendar.year,
        month: calendar.view === "month" ? calendar.month : 0,
        start: calendar.view === "week" ? calendar.start : "",
        mondayFirst: calendar.mondayFirst
    })
}

// [{ year, month, first, last, weeks: [{ number, days: [{ iso, day, inPeriod }] }] }]; a week
// view has one period with month 0 and a single week.
function periodsOfKey(key) {
    const k = JSON.parse(key)
    let raw = []
    if (k.view === "week") {
        raw = [{ year: Number(k.start.slice(0, 4)), month: 0, first: k.start, last: addDays(k.start, 6), weekStarts: [k.start] }]
    } else if (k.view === "year") {
        for (let m = 1; m <= 12; ++m) raw.push(monthPeriod(k.year, m, k.mondayFirst))
    } else {
        raw = [monthPeriod(k.year, k.month, k.mondayFirst)]
    }
    return raw.map(period => ({
        year: period.year,
        month: period.month,
        first: period.first,
        last: period.last,
        weeks: period.weekStarts.map(start => {
            const days = []
            for (let d = 0; d < 7; ++d) {
                const iso = addDays(start, d)
                days.push({ iso: iso, day: Number(iso.slice(8, 10)), inPeriod: iso >= period.first && iso <= period.last })
            }
            // ISO week of the week's Monday, whichever day the week starts on.
            return { number: isoWeekNumber(k.mondayFirst ? start : addDays(start, 1)), days: days }
        })
    }))
}

function periods(calendar) {
    return periodsOfKey(periodKey(calendar))
}

function bounds(calendar) {
    const list = periods(calendar)
    return { first: list[0].first, last: list[list.length - 1].last }
}

function inPeriod(calendar, iso) {
    const b = bounds(calendar)
    return iso >= b.first && iso <= b.last
}

function isBlank(item) {
    return String(item).trim().length === 0
}

// Blank items (just added, not typed yet) and days outside the period are not stored;
// the Markdown tables hold no others.
function serialize(calendar) {
    const out = { view: calendar.view }
    if (calendar.view === "week") out.start = calendar.start
    else out.year = calendar.year
    if (calendar.view === "month") out.month = calendar.month
    if (calendar.mondayFirst) out.mondayFirst = true
    if (calendar.weekNumbers) out.weekNumbers = true
    if (calendar.crossPast) out.crossPast = true
    if (isJournal(calendar)) out.source = "journal"
    if (isJournal(calendar) && calendar.scope === "page") out.scope = "page"
    const b = bounds(calendar)
    const days = {}
    Object.keys(calendar.days).sort().forEach(key => {
        const items = calendar.days[key].filter(item => !isBlank(item))
        if (key >= b.first && key <= b.last && items.length > 0) days[key] = items
    })
    out.days = days
    return JSON.stringify(out)
}

function itemsOn(calendar, iso) {
    return calendar.days[iso] || []
}

function itemCount(calendar) {
    if (isJournal(calendar)) return 0
    const b = bounds(calendar)
    return Object.keys(calendar.days)
        .filter(key => key >= b.first && key <= b.last)
        .reduce((sum, key) => sum + calendar.days[key].filter(item => !isBlank(item)).length, 0)
}

function withItemsOn(calendar, iso, items) {
    const days = Object.assign({}, calendar.days)
    if (items.length > 0) days[iso] = items
    else delete days[iso]
    return withFields(calendar, { days: days })
}

// Inserts an item at `index` (clamped) on a day; returns { calendar, index }.
function insertItem(calendar, iso, index, text) {
    if (!inPeriod(calendar, iso)) return { calendar: calendar, index: -1 }
    const items = itemsOn(calendar, iso).slice()
    const at = Math.max(0, Math.min(index, items.length))
    items.splice(at, 0, String(text || ""))
    return { calendar: withItemsOn(calendar, iso, items), index: at }
}

function setItem(calendar, iso, index, text) {
    const items = itemsOn(calendar, iso)
    if (index < 0 || index >= items.length) return calendar
    return withItemsOn(calendar, iso, items.map((item, i) => i === index ? String(text) : item))
}

function removeItem(calendar, iso, index) {
    const items = itemsOn(calendar, iso)
    if (index < 0 || index >= items.length) return calendar
    return withItemsOn(calendar, iso, items.filter((_, i) => i !== index))
}

function isPast(iso, todayIso) {
    return iso < todayIso
}

// Changing the period would drop the items, so it is offered only while the calendar is empty.
function canShift(calendar) {
    return itemCount(calendar) === 0
}

function shift(calendar, delta) {
    if (calendar.view === "week") return withFields(calendar, { start: addDays(calendar.start, 7 * delta) })
    if (calendar.view === "year") return withFields(calendar, { year: Math.max(1, Math.min(9999, calendar.year + delta)) })
    const index = calendar.year * 12 + (calendar.month - 1) + delta
    return withFields(calendar, { year: Math.floor(index / 12), month: index % 12 + 1 })
}

// A week view keeps six of its days: starting on Monday drops its Sunday, starting on Sunday
// drops the Sunday at its end and adds the one before.
function droppedDayForWeekStart(calendar, mondayFirst) {
    if (calendar.view !== "week" || calendar.mondayFirst === !!mondayFirst) return ""
    return mondayFirst ? calendar.start : addDays(calendar.start, 6)
}

function canSetMondayFirst(calendar, mondayFirst) {
    if (isJournal(calendar)) return true
    const dropped = droppedDayForWeekStart(calendar, mondayFirst)
    return dropped === "" || itemsOn(calendar, dropped).length === 0
}

function setMondayFirst(calendar, mondayFirst) {
    const next = !!mondayFirst
    if (calendar.mondayFirst === next || !canSetMondayFirst(calendar, next)) return calendar
    if (calendar.view !== "week") return withFields(calendar, { mondayFirst: next })
    return withFields(calendar, { mondayFirst: next, start: addDays(calendar.start, next ? 1 : -1) })
}

// Switches where the items live. Switching to the journal returns the calendar's own items as
// `moved` ([{ date, text }]) for the caller to add to the day pages; the calendar keeps none.
function setSource(calendar, source) {
    const journal = source === "journal"
    if (journal === isJournal(calendar)) return { calendar: calendar, moved: [] }
    const b = bounds(calendar)
    const moved = journal
        ? Object.keys(calendar.days).sort()
            .filter(key => key >= b.first && key <= b.last)
            .reduce((all, key) => all.concat(calendar.days[key].filter(item => !isBlank(item))
                                                 .map(item => ({ date: key, text: String(item).trim() }))), [])
        : []
    return {
        calendar: withFields(calendar, { source: journal ? "journal" : "calendar", scope: "all", days: {} }),
        moved: moved
    }
}

// DataStore.journalEntries() items by date, in their order. The list may arrive from C++ as an
// array-like sequence rather than a JS array.
function journalByDay(entries) {
    const items = entries && entries.items ? Array.from(entries.items) : []
    return items.reduce((byDay, item) => {
        byDay[item.date] = (byDay[item.date] || []).concat([item])
        return byDay
    }, {})
}
