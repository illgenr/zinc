// Curated page icon set and pure helpers used by PageIconSelectorPopup.
.pragma library

const defaultIcon = "📄"

// Each entry is [emoji, display name, search keywords].
function entries(rows) {
    return rows.map(function(row) {
        return { icon: row[0], name: row[1], keywords: row[2] }
    })
}

const categories = [
    {
        id: "essentials",
        name: "Essentials",
        glyph: "✨",
        icons: entries([
            ["📄", "Page", "document paper file default"],
            ["📝", "Memo", "note write edit draft"],
            ["📌", "Pin", "pinned important"],
            ["⭐", "Star", "favorite important"],
            ["✨", "Sparkles", "new magic shiny highlight"],
            ["🔥", "Fire", "hot urgent trending"],
            ["💡", "Idea", "lightbulb insight thought"],
            ["🎯", "Target", "goal focus objective"],
            ["✅", "Done", "check task complete"],
            ["🔖", "Bookmark", "saved reference"],
            ["💬", "Speech", "comment chat conversation"],
            ["❓", "Question", "help faq unknown"],
            ["❗", "Exclamation", "important alert warning"],
            ["🚩", "Flag", "milestone marker issue"],
            ["🔒", "Lock", "private secure secret"],
            ["🔑", "Key", "password access credentials"],
            ["📎", "Paperclip", "attachment"],
            ["🧭", "Compass", "direction guide navigation"],
            ["🧩", "Puzzle", "component piece module"],
            ["💎", "Gem", "diamond valuable premium"],
            ["🏆", "Trophy", "win award achievement"],
            ["🎉", "Party", "celebrate celebration tada"],
            ["🔮", "Crystal ball", "future predict vision"],
            ["🗝️", "Old key", "archive legacy secret"]
        ])
    },
    {
        id: "work",
        name: "Work",
        glyph: "💼",
        icons: entries([
            ["💼", "Briefcase", "work business job"],
            ["📈", "Trending up", "growth chart graph metrics"],
            ["📊", "Bar chart", "analytics report stats"],
            ["📋", "Clipboard", "checklist list tasks"],
            ["📁", "Folder", "directory files project"],
            ["📂", "Open folder", "directory files project"],
            ["📦", "Package", "box shipping delivery release"],
            ["📣", "Megaphone", "announcement marketing news"],
            ["🤝", "Handshake", "meeting agreement deal partner"],
            ["🏢", "Office", "building company corporate"],
            ["💰", "Money bag", "finance budget revenue"],
            ["💳", "Card", "credit payment billing"],
            ["🧮", "Abacus", "calculator accounting math"],
            ["🚀", "Rocket", "launch startup ship"],
            ["📚", "Books", "library reading study docs"],
            ["🎓", "Graduation", "school education learning course"],
            ["✉️", "Envelope", "email mail letter"],
            ["📮", "Postbox", "mail inbox send"],
            ["🗳️", "Ballot", "vote decision poll"],
            ["🔍", "Search", "magnifier find research"],
            ["🧑‍💻", "Developer", "programmer coder engineer"],
            ["👥", "Team", "people group users"],
            ["🏦", "Bank", "finance money"],
            ["⚖️", "Scales", "legal law balance justice"]
        ])
    },
    {
        id: "time",
        name: "Time",
        glyph: "📅",
        icons: entries([
            ["📅", "Calendar", "date schedule event"],
            ["📆", "Tear-off calendar", "day date schedule"],
            ["⏰", "Alarm", "reminder wake"],
            ["⏳", "Hourglass", "waiting pending timer"],
            ["⌛", "Hourglass done", "expired time up"],
            ["⌚", "Watch", "time wrist"],
            ["🕒", "Clock", "time hour"],
            ["🔔", "Bell", "notification alert reminder"],
            ["🔁", "Repeat", "recurring loop routine"],
            ["🌅", "Sunrise", "morning daily start"],
            ["☀️", "Sun", "day weather sunny"],
            ["🌙", "Moon", "night evening"],
            ["🗓️", "Spiral calendar", "month planner"],
            ["🎂", "Birthday", "cake anniversary celebrate"],
            ["🧠", "Brain", "mind memory think"],
            ["📰", "Newspaper", "journal daily log news"]
        ])
    },
    {
        id: "life",
        name: "Life",
        glyph: "🏠",
        icons: entries([
            ["🏠", "Home", "house family"],
            ["❤️", "Heart", "love favorite"],
            ["🧡", "Orange heart", "love care"],
            ["💚", "Green heart", "love health"],
            ["💙", "Blue heart", "love calm"],
            ["💜", "Purple heart", "love"],
            ["💪", "Strength", "fitness gym workout muscle"],
            ["🧘", "Meditation", "calm yoga mindfulness"],
            ["🏃", "Running", "run workout exercise"],
            ["🚴", "Cycling", "bike bicycle exercise"],
            ["🍳", "Cooking", "food recipe kitchen"],
            ["🥗", "Salad", "food healthy diet meal"],
            ["🍕", "Pizza", "food dinner"],
            ["☕", "Coffee", "drink cafe morning"],
            ["🍷", "Wine", "drink evening"],
            ["🛒", "Groceries", "shopping cart buy"],
            ["🎁", "Gift", "present birthday wishlist"],
            ["💊", "Medicine", "health pill doctor"],
            ["🩺", "Stethoscope", "health doctor medical"],
            ["🧹", "Chores", "clean broom housework"],
            ["💤", "Sleep", "rest zzz"],
            ["👶", "Baby", "kids family child"],
            ["🐶", "Dog", "pet puppy animal"],
            ["🐱", "Cat", "pet kitten animal"]
        ])
    },
    {
        id: "nature",
        name: "Nature",
        glyph: "🌿",
        icons: entries([
            ["🌱", "Seedling", "plant grow start sprout"],
            ["🌿", "Herb", "plant leaf green"],
            ["🪴", "Potted plant", "plant houseplant garden"],
            ["🌳", "Tree", "forest nature park"],
            ["🌲", "Evergreen", "pine forest tree"],
            ["🍀", "Clover", "luck lucky four leaf"],
            ["🍂", "Autumn", "fall leaves season"],
            ["🌸", "Blossom", "flower spring cherry"],
            ["🌻", "Sunflower", "flower summer"],
            ["🌷", "Tulip", "flower spring"],
            ["🌊", "Wave", "ocean sea water surf"],
            ["🌈", "Rainbow", "color pride weather"],
            ["⚡", "Lightning", "fast power energy electric"],
            ["🌍", "Earth", "world globe planet travel"],
            ["🌋", "Volcano", "mountain eruption"],
            ["🏝️", "Island", "beach vacation holiday"],
            ["🏕️", "Camping", "tent outdoors trip"],
            ["🦋", "Butterfly", "insect change transform"],
            ["🐝", "Bee", "insect busy honey"],
            ["🍎", "Apple", "fruit food teacher"]
        ])
    },
    {
        id: "travel",
        name: "Travel",
        glyph: "🧳",
        icons: entries([
            ["🧳", "Luggage", "trip suitcase packing"],
            ["🛫", "Departure", "flight plane airport travel"],
            ["🗺️", "Map", "travel plan route"],
            ["📍", "Location", "place pin map"],
            ["🚗", "Car", "drive road trip vehicle"],
            ["🚆", "Train", "rail commute travel"],
            ["🚲", "Bicycle", "bike ride"],
            ["⛵", "Sailboat", "boat sea sailing"],
            ["🏨", "Hotel", "stay booking lodging"],
            ["🏛️", "Museum", "classical building history"],
            ["🗼", "Tower", "tokyo paris landmark"],
            ["🗽", "Statue", "new york landmark liberty"],
            ["🏔️", "Mountain", "snow peak hike"],
            ["🎫", "Ticket", "event pass admission"],
            ["🛂", "Passport", "control border visa"],
            ["⛺", "Tent", "camp outdoors"]
        ])
    },
    {
        id: "creative",
        name: "Creative",
        glyph: "🎨",
        icons: entries([
            ["🎨", "Palette", "art design color paint"],
            ["✏️", "Pencil", "sketch draft write"],
            ["🖌️", "Brush", "paint art"],
            ["🖍️", "Crayon", "draw kids color"],
            ["📷", "Camera", "photo photography"],
            ["📸", "Flash camera", "photo snapshot"],
            ["🎵", "Music", "note audio song"],
            ["🎧", "Headphones", "audio podcast listen"],
            ["🎸", "Guitar", "music instrument band"],
            ["🎹", "Piano", "keyboard music instrument"],
            ["🎤", "Microphone", "sing podcast talk"],
            ["🎬", "Clapper", "movie film video"],
            ["🎮", "Game", "controller gaming play"],
            ["🎲", "Dice", "game random chance"],
            ["🧵", "Thread", "craft sewing knit"],
            ["🎭", "Theater", "drama masks performance"],
            ["📐", "Triangle ruler", "design measure geometry"],
            ["🖼️", "Picture", "image frame gallery"],
            ["🪄", "Magic wand", "magic sparkle trick"],
            ["📖", "Open book", "read story novel writing"]
        ])
    },
    {
        id: "tech",
        name: "Tech",
        glyph: "💻",
        icons: entries([
            ["💻", "Laptop", "computer code dev"],
            ["🖥️", "Desktop", "computer monitor screen"],
            ["📱", "Phone", "mobile app smartphone"],
            ["⌨️", "Keyboard", "typing input"],
            ["🖱️", "Mouse", "computer pointer"],
            ["💾", "Disk", "save floppy storage"],
            ["🌐", "Globe", "web internet network website"],
            ["🧪", "Test tube", "experiment lab test"],
            ["🔬", "Microscope", "science research lab"],
            ["🔭", "Telescope", "astronomy explore"],
            ["🧬", "DNA", "science biology genetics"],
            ["⚙️", "Gear", "settings config system"],
            ["🔧", "Wrench", "tool fix maintenance"],
            ["🔨", "Hammer", "build tool construct"],
            ["🧰", "Toolbox", "tools kit utilities"],
            ["🐛", "Bug", "defect issue error"],
            ["📡", "Antenna", "signal network satellite"],
            ["🔌", "Plug", "integration power connect"],
            ["🔋", "Battery", "power energy charge"],
            ["🤖", "Robot", "automation ai bot"]
        ])
    },
    {
        id: "symbols",
        name: "Symbols",
        glyph: "🔷",
        icons: entries([
            ["🔴", "Red circle", "status color dot"],
            ["🟠", "Orange circle", "status color dot"],
            ["🟡", "Yellow circle", "status color dot"],
            ["🟢", "Green circle", "status color dot"],
            ["🔵", "Blue circle", "status color dot"],
            ["🟣", "Purple circle", "status color dot"],
            ["🟥", "Red square", "status color block"],
            ["🟧", "Orange square", "status color block"],
            ["🟨", "Yellow square", "status color block"],
            ["🟩", "Green square", "status color block"],
            ["🟦", "Blue square", "status color block"],
            ["🟪", "Purple square", "status color block"],
            ["🔷", "Blue diamond", "shape"],
            ["🔶", "Orange diamond", "shape"],
            ["💠", "Diamond flower", "shape pattern"],
            ["♻️", "Recycle", "reuse environment"],
            ["➕", "Plus", "add new"],
            ["🆕", "New", "fresh label"],
            ["🆗", "OK", "approved good"],
            ["🚫", "Prohibited", "blocked no forbidden"],
            ["⛔", "No entry", "stop blocked"],
            ["💯", "Hundred", "perfect score complete"]
        ])
    }
]

function allIcons() {
    return categories.reduce(function(out, category) {
        return out.concat(category.icons)
    }, [])
}

function categoryById(id) {
    return categories.find(function(category) { return category.id === id }) || categories[0]
}

function normalizedQuery(query) {
    return String(query || "").trim().toLowerCase()
}

function matches(item, q) {
    return item.icon === q
        || item.name.toLowerCase().indexOf(q) >= 0
        || item.keywords.indexOf(q) >= 0
}

// Returns icons matching every whitespace-separated term; an empty query matches nothing.
function search(query) {
    const terms = normalizedQuery(query).split(/\s+/).filter(function(t) { return t.length > 0 })
    if (terms.length === 0) return []
    return allIcons().filter(function(item) {
        return terms.every(function(term) { return matches(item, term) })
    })
}

function iconName(icon) {
    const found = allIcons().find(function(item) { return item.icon === icon })
    return found ? found.name : ""
}

function withRecent(recents, icon, limit) {
    if (!icon) return recents.slice()
    return [icon].concat(recents.filter(function(r) { return r !== icon })).slice(0, limit)
}

function parseRecents(json) {
    try {
        const parsed = JSON.parse(json)
        return Array.isArray(parsed)
            ? parsed.filter(function(v) { return typeof v === "string" && v.length > 0 })
            : []
    } catch (e) {
        return []
    }
}
