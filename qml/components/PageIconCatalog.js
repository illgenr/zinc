// Curated page icon set and pure helpers used by PageIconSelectorPopup.
.pragma library

const defaultIcon = "📄"

// Each entry is [emoji, display name, search keywords]. Names and keywords stay English in the
// data and are translated where shown or searched, so English searches work in every language.
// Translators: "PageIconKeywords" entries are space-separated search terms.
function entries(rows) {
    return rows.map(function(row) {
        return { icon: row[0], name: row[1], keywords: row[2] }
    })
}

const categories = [
    {
        id: "essentials",
        name: QT_TRANSLATE_NOOP("PageIconCatalog", "Essentials"),
        glyph: "✨",
        icons: entries([
            ["📄", QT_TRANSLATE_NOOP("PageIconCatalog", "Page"), QT_TRANSLATE_NOOP("PageIconKeywords", "document paper file default")],
            ["📝", QT_TRANSLATE_NOOP("PageIconCatalog", "Memo"), QT_TRANSLATE_NOOP("PageIconKeywords", "note write edit draft")],
            ["📌", QT_TRANSLATE_NOOP("PageIconCatalog", "Pin"), QT_TRANSLATE_NOOP("PageIconKeywords", "pinned important")],
            ["⭐", QT_TRANSLATE_NOOP("PageIconCatalog", "Star"), QT_TRANSLATE_NOOP("PageIconKeywords", "favorite important")],
            ["✨", QT_TRANSLATE_NOOP("PageIconCatalog", "Sparkles"), QT_TRANSLATE_NOOP("PageIconKeywords", "new magic shiny highlight")],
            ["🔥", QT_TRANSLATE_NOOP("PageIconCatalog", "Fire"), QT_TRANSLATE_NOOP("PageIconKeywords", "hot urgent trending")],
            ["💡", QT_TRANSLATE_NOOP("PageIconCatalog", "Idea"), QT_TRANSLATE_NOOP("PageIconKeywords", "lightbulb insight thought")],
            ["🎯", QT_TRANSLATE_NOOP("PageIconCatalog", "Target"), QT_TRANSLATE_NOOP("PageIconKeywords", "goal focus objective")],
            ["✅", QT_TRANSLATE_NOOP("PageIconCatalog", "Done"), QT_TRANSLATE_NOOP("PageIconKeywords", "check task complete")],
            ["🔖", QT_TRANSLATE_NOOP("PageIconCatalog", "Bookmark"), QT_TRANSLATE_NOOP("PageIconKeywords", "saved reference")],
            ["💬", QT_TRANSLATE_NOOP("PageIconCatalog", "Speech"), QT_TRANSLATE_NOOP("PageIconKeywords", "comment chat conversation")],
            ["❓", QT_TRANSLATE_NOOP("PageIconCatalog", "Question"), QT_TRANSLATE_NOOP("PageIconKeywords", "help faq unknown")],
            ["❗", QT_TRANSLATE_NOOP("PageIconCatalog", "Exclamation"), QT_TRANSLATE_NOOP("PageIconKeywords", "important alert warning")],
            ["🚩", QT_TRANSLATE_NOOP("PageIconCatalog", "Flag"), QT_TRANSLATE_NOOP("PageIconKeywords", "milestone marker issue")],
            ["🔒", QT_TRANSLATE_NOOP("PageIconCatalog", "Lock"), QT_TRANSLATE_NOOP("PageIconKeywords", "private secure secret")],
            ["🔑", QT_TRANSLATE_NOOP("PageIconCatalog", "Key"), QT_TRANSLATE_NOOP("PageIconKeywords", "password access credentials")],
            ["📎", QT_TRANSLATE_NOOP("PageIconCatalog", "Paperclip"), QT_TRANSLATE_NOOP("PageIconKeywords", "attachment")],
            ["🧭", QT_TRANSLATE_NOOP("PageIconCatalog", "Compass"), QT_TRANSLATE_NOOP("PageIconKeywords", "direction guide navigation")],
            ["🧩", QT_TRANSLATE_NOOP("PageIconCatalog", "Puzzle"), QT_TRANSLATE_NOOP("PageIconKeywords", "component piece module")],
            ["💎", QT_TRANSLATE_NOOP("PageIconCatalog", "Gem"), QT_TRANSLATE_NOOP("PageIconKeywords", "diamond valuable premium")],
            ["🏆", QT_TRANSLATE_NOOP("PageIconCatalog", "Trophy"), QT_TRANSLATE_NOOP("PageIconKeywords", "win award achievement")],
            ["🎉", QT_TRANSLATE_NOOP("PageIconCatalog", "Party"), QT_TRANSLATE_NOOP("PageIconKeywords", "celebrate celebration tada")],
            ["🔮", QT_TRANSLATE_NOOP("PageIconCatalog", "Crystal ball"), QT_TRANSLATE_NOOP("PageIconKeywords", "future predict vision")],
            ["🗝️", QT_TRANSLATE_NOOP("PageIconCatalog", "Old key"), QT_TRANSLATE_NOOP("PageIconKeywords", "archive legacy secret")]
        ])
    },
    {
        id: "work",
        name: QT_TRANSLATE_NOOP("PageIconCatalog", "Work"),
        glyph: "💼",
        icons: entries([
            ["💼", QT_TRANSLATE_NOOP("PageIconCatalog", "Briefcase"), QT_TRANSLATE_NOOP("PageIconKeywords", "work business job")],
            ["📈", QT_TRANSLATE_NOOP("PageIconCatalog", "Trending up"), QT_TRANSLATE_NOOP("PageIconKeywords", "growth chart graph metrics")],
            ["📊", QT_TRANSLATE_NOOP("PageIconCatalog", "Bar chart"), QT_TRANSLATE_NOOP("PageIconKeywords", "analytics report stats")],
            ["📋", QT_TRANSLATE_NOOP("PageIconCatalog", "Clipboard"), QT_TRANSLATE_NOOP("PageIconKeywords", "checklist list tasks")],
            ["📁", QT_TRANSLATE_NOOP("PageIconCatalog", "Folder"), QT_TRANSLATE_NOOP("PageIconKeywords", "directory files project")],
            ["📂", QT_TRANSLATE_NOOP("PageIconCatalog", "Open folder"), QT_TRANSLATE_NOOP("PageIconKeywords", "directory files project")],
            ["📦", QT_TRANSLATE_NOOP("PageIconCatalog", "Package"), QT_TRANSLATE_NOOP("PageIconKeywords", "box shipping delivery release")],
            ["📣", QT_TRANSLATE_NOOP("PageIconCatalog", "Megaphone"), QT_TRANSLATE_NOOP("PageIconKeywords", "announcement marketing news")],
            ["🤝", QT_TRANSLATE_NOOP("PageIconCatalog", "Handshake"), QT_TRANSLATE_NOOP("PageIconKeywords", "meeting agreement deal partner")],
            ["🏢", QT_TRANSLATE_NOOP("PageIconCatalog", "Office"), QT_TRANSLATE_NOOP("PageIconKeywords", "building company corporate")],
            ["💰", QT_TRANSLATE_NOOP("PageIconCatalog", "Money bag"), QT_TRANSLATE_NOOP("PageIconKeywords", "finance budget revenue")],
            ["💳", QT_TRANSLATE_NOOP("PageIconCatalog", "Card"), QT_TRANSLATE_NOOP("PageIconKeywords", "credit payment billing")],
            ["🧮", QT_TRANSLATE_NOOP("PageIconCatalog", "Abacus"), QT_TRANSLATE_NOOP("PageIconKeywords", "calculator accounting math")],
            ["🚀", QT_TRANSLATE_NOOP("PageIconCatalog", "Rocket"), QT_TRANSLATE_NOOP("PageIconKeywords", "launch startup ship")],
            ["📚", QT_TRANSLATE_NOOP("PageIconCatalog", "Books"), QT_TRANSLATE_NOOP("PageIconKeywords", "library reading study docs")],
            ["🎓", QT_TRANSLATE_NOOP("PageIconCatalog", "Graduation"), QT_TRANSLATE_NOOP("PageIconKeywords", "school education learning course")],
            ["✉️", QT_TRANSLATE_NOOP("PageIconCatalog", "Envelope"), QT_TRANSLATE_NOOP("PageIconKeywords", "email mail letter")],
            ["📮", QT_TRANSLATE_NOOP("PageIconCatalog", "Postbox"), QT_TRANSLATE_NOOP("PageIconKeywords", "mail inbox send")],
            ["🗳️", QT_TRANSLATE_NOOP("PageIconCatalog", "Ballot"), QT_TRANSLATE_NOOP("PageIconKeywords", "vote decision poll")],
            ["🔍", QT_TRANSLATE_NOOP("PageIconCatalog", "Search"), QT_TRANSLATE_NOOP("PageIconKeywords", "magnifier find research")],
            ["🧑‍💻", QT_TRANSLATE_NOOP("PageIconCatalog", "Developer"), QT_TRANSLATE_NOOP("PageIconKeywords", "programmer coder engineer")],
            ["👥", QT_TRANSLATE_NOOP("PageIconCatalog", "Team"), QT_TRANSLATE_NOOP("PageIconKeywords", "people group users")],
            ["🏦", QT_TRANSLATE_NOOP("PageIconCatalog", "Bank"), QT_TRANSLATE_NOOP("PageIconKeywords", "finance money")],
            ["⚖️", QT_TRANSLATE_NOOP("PageIconCatalog", "Scales"), QT_TRANSLATE_NOOP("PageIconKeywords", "legal law balance justice")]
        ])
    },
    {
        id: "time",
        name: QT_TRANSLATE_NOOP("PageIconCatalog", "Time"),
        glyph: "📅",
        icons: entries([
            ["📅", QT_TRANSLATE_NOOP("PageIconCatalog", "Calendar"), QT_TRANSLATE_NOOP("PageIconKeywords", "date schedule event")],
            ["📆", QT_TRANSLATE_NOOP("PageIconCatalog", "Tear-off calendar"), QT_TRANSLATE_NOOP("PageIconKeywords", "day date schedule")],
            ["⏰", QT_TRANSLATE_NOOP("PageIconCatalog", "Alarm"), QT_TRANSLATE_NOOP("PageIconKeywords", "reminder wake")],
            ["⏳", QT_TRANSLATE_NOOP("PageIconCatalog", "Hourglass"), QT_TRANSLATE_NOOP("PageIconKeywords", "waiting pending timer")],
            ["⌛", QT_TRANSLATE_NOOP("PageIconCatalog", "Hourglass done"), QT_TRANSLATE_NOOP("PageIconKeywords", "expired time up")],
            ["⌚", QT_TRANSLATE_NOOP("PageIconCatalog", "Watch"), QT_TRANSLATE_NOOP("PageIconKeywords", "time wrist")],
            ["🕒", QT_TRANSLATE_NOOP("PageIconCatalog", "Clock"), QT_TRANSLATE_NOOP("PageIconKeywords", "time hour")],
            ["🔔", QT_TRANSLATE_NOOP("PageIconCatalog", "Bell"), QT_TRANSLATE_NOOP("PageIconKeywords", "notification alert reminder")],
            ["🔁", QT_TRANSLATE_NOOP("PageIconCatalog", "Repeat"), QT_TRANSLATE_NOOP("PageIconKeywords", "recurring loop routine")],
            ["🌅", QT_TRANSLATE_NOOP("PageIconCatalog", "Sunrise"), QT_TRANSLATE_NOOP("PageIconKeywords", "morning daily start")],
            ["☀️", QT_TRANSLATE_NOOP("PageIconCatalog", "Sun"), QT_TRANSLATE_NOOP("PageIconKeywords", "day weather sunny")],
            ["🌙", QT_TRANSLATE_NOOP("PageIconCatalog", "Moon"), QT_TRANSLATE_NOOP("PageIconKeywords", "night evening")],
            ["🗓️", QT_TRANSLATE_NOOP("PageIconCatalog", "Spiral calendar"), QT_TRANSLATE_NOOP("PageIconKeywords", "month planner")],
            ["🎂", QT_TRANSLATE_NOOP("PageIconCatalog", "Birthday"), QT_TRANSLATE_NOOP("PageIconKeywords", "cake anniversary celebrate")],
            ["🧠", QT_TRANSLATE_NOOP("PageIconCatalog", "Brain"), QT_TRANSLATE_NOOP("PageIconKeywords", "mind memory think")],
            ["📰", QT_TRANSLATE_NOOP("PageIconCatalog", "Newspaper"), QT_TRANSLATE_NOOP("PageIconKeywords", "journal daily log news")]
        ])
    },
    {
        id: "life",
        name: QT_TRANSLATE_NOOP("PageIconCatalog", "Life"),
        glyph: "🏠",
        icons: entries([
            ["🏠", QT_TRANSLATE_NOOP("PageIconCatalog", "Home"), QT_TRANSLATE_NOOP("PageIconKeywords", "house family")],
            ["❤️", QT_TRANSLATE_NOOP("PageIconCatalog", "Heart"), QT_TRANSLATE_NOOP("PageIconKeywords", "love favorite")],
            ["🧡", QT_TRANSLATE_NOOP("PageIconCatalog", "Orange heart"), QT_TRANSLATE_NOOP("PageIconKeywords", "love care")],
            ["💚", QT_TRANSLATE_NOOP("PageIconCatalog", "Green heart"), QT_TRANSLATE_NOOP("PageIconKeywords", "love health")],
            ["💙", QT_TRANSLATE_NOOP("PageIconCatalog", "Blue heart"), QT_TRANSLATE_NOOP("PageIconKeywords", "love calm")],
            ["💜", QT_TRANSLATE_NOOP("PageIconCatalog", "Purple heart"), QT_TRANSLATE_NOOP("PageIconKeywords", "love")],
            ["💪", QT_TRANSLATE_NOOP("PageIconCatalog", "Strength"), QT_TRANSLATE_NOOP("PageIconKeywords", "fitness gym workout muscle")],
            ["🧘", QT_TRANSLATE_NOOP("PageIconCatalog", "Meditation"), QT_TRANSLATE_NOOP("PageIconKeywords", "calm yoga mindfulness")],
            ["🏃", QT_TRANSLATE_NOOP("PageIconCatalog", "Running"), QT_TRANSLATE_NOOP("PageIconKeywords", "run workout exercise")],
            ["🚴", QT_TRANSLATE_NOOP("PageIconCatalog", "Cycling"), QT_TRANSLATE_NOOP("PageIconKeywords", "bike bicycle exercise")],
            ["🍳", QT_TRANSLATE_NOOP("PageIconCatalog", "Cooking"), QT_TRANSLATE_NOOP("PageIconKeywords", "food recipe kitchen")],
            ["🥗", QT_TRANSLATE_NOOP("PageIconCatalog", "Salad"), QT_TRANSLATE_NOOP("PageIconKeywords", "food healthy diet meal")],
            ["🍕", QT_TRANSLATE_NOOP("PageIconCatalog", "Pizza"), QT_TRANSLATE_NOOP("PageIconKeywords", "food dinner")],
            ["☕", QT_TRANSLATE_NOOP("PageIconCatalog", "Coffee"), QT_TRANSLATE_NOOP("PageIconKeywords", "drink cafe morning")],
            ["🍷", QT_TRANSLATE_NOOP("PageIconCatalog", "Wine"), QT_TRANSLATE_NOOP("PageIconKeywords", "drink evening")],
            ["🛒", QT_TRANSLATE_NOOP("PageIconCatalog", "Groceries"), QT_TRANSLATE_NOOP("PageIconKeywords", "shopping cart buy")],
            ["🎁", QT_TRANSLATE_NOOP("PageIconCatalog", "Gift"), QT_TRANSLATE_NOOP("PageIconKeywords", "present birthday wishlist")],
            ["💊", QT_TRANSLATE_NOOP("PageIconCatalog", "Medicine"), QT_TRANSLATE_NOOP("PageIconKeywords", "health pill doctor")],
            ["🩺", QT_TRANSLATE_NOOP("PageIconCatalog", "Stethoscope"), QT_TRANSLATE_NOOP("PageIconKeywords", "health doctor medical")],
            ["🧹", QT_TRANSLATE_NOOP("PageIconCatalog", "Chores"), QT_TRANSLATE_NOOP("PageIconKeywords", "clean broom housework")],
            ["💤", QT_TRANSLATE_NOOP("PageIconCatalog", "Sleep"), QT_TRANSLATE_NOOP("PageIconKeywords", "rest zzz")],
            ["👶", QT_TRANSLATE_NOOP("PageIconCatalog", "Baby"), QT_TRANSLATE_NOOP("PageIconKeywords", "kids family child")],
            ["🐶", QT_TRANSLATE_NOOP("PageIconCatalog", "Dog"), QT_TRANSLATE_NOOP("PageIconKeywords", "pet puppy animal")],
            ["🐱", QT_TRANSLATE_NOOP("PageIconCatalog", "Cat"), QT_TRANSLATE_NOOP("PageIconKeywords", "pet kitten animal")]
        ])
    },
    {
        id: "nature",
        name: QT_TRANSLATE_NOOP("PageIconCatalog", "Nature"),
        glyph: "🌿",
        icons: entries([
            ["🌱", QT_TRANSLATE_NOOP("PageIconCatalog", "Seedling"), QT_TRANSLATE_NOOP("PageIconKeywords", "plant grow start sprout")],
            ["🌿", QT_TRANSLATE_NOOP("PageIconCatalog", "Herb"), QT_TRANSLATE_NOOP("PageIconKeywords", "plant leaf green")],
            ["🪴", QT_TRANSLATE_NOOP("PageIconCatalog", "Potted plant"), QT_TRANSLATE_NOOP("PageIconKeywords", "plant houseplant garden")],
            ["🌳", QT_TRANSLATE_NOOP("PageIconCatalog", "Tree"), QT_TRANSLATE_NOOP("PageIconKeywords", "forest nature park")],
            ["🌲", QT_TRANSLATE_NOOP("PageIconCatalog", "Evergreen"), QT_TRANSLATE_NOOP("PageIconKeywords", "pine forest tree")],
            ["🍀", QT_TRANSLATE_NOOP("PageIconCatalog", "Clover"), QT_TRANSLATE_NOOP("PageIconKeywords", "luck lucky four leaf")],
            ["🍂", QT_TRANSLATE_NOOP("PageIconCatalog", "Autumn"), QT_TRANSLATE_NOOP("PageIconKeywords", "fall leaves season")],
            ["🌸", QT_TRANSLATE_NOOP("PageIconCatalog", "Blossom"), QT_TRANSLATE_NOOP("PageIconKeywords", "flower spring cherry")],
            ["🌻", QT_TRANSLATE_NOOP("PageIconCatalog", "Sunflower"), QT_TRANSLATE_NOOP("PageIconKeywords", "flower summer")],
            ["🌷", QT_TRANSLATE_NOOP("PageIconCatalog", "Tulip"), QT_TRANSLATE_NOOP("PageIconKeywords", "flower spring")],
            ["🌊", QT_TRANSLATE_NOOP("PageIconCatalog", "Wave"), QT_TRANSLATE_NOOP("PageIconKeywords", "ocean sea water surf")],
            ["🌈", QT_TRANSLATE_NOOP("PageIconCatalog", "Rainbow"), QT_TRANSLATE_NOOP("PageIconKeywords", "color pride weather")],
            ["⚡", QT_TRANSLATE_NOOP("PageIconCatalog", "Lightning"), QT_TRANSLATE_NOOP("PageIconKeywords", "fast power energy electric")],
            ["🌍", QT_TRANSLATE_NOOP("PageIconCatalog", "Earth"), QT_TRANSLATE_NOOP("PageIconKeywords", "world globe planet travel")],
            ["🌋", QT_TRANSLATE_NOOP("PageIconCatalog", "Volcano"), QT_TRANSLATE_NOOP("PageIconKeywords", "mountain eruption")],
            ["🏝️", QT_TRANSLATE_NOOP("PageIconCatalog", "Island"), QT_TRANSLATE_NOOP("PageIconKeywords", "beach vacation holiday")],
            ["🏕️", QT_TRANSLATE_NOOP("PageIconCatalog", "Camping"), QT_TRANSLATE_NOOP("PageIconKeywords", "tent outdoors trip")],
            ["🦋", QT_TRANSLATE_NOOP("PageIconCatalog", "Butterfly"), QT_TRANSLATE_NOOP("PageIconKeywords", "insect change transform")],
            ["🐝", QT_TRANSLATE_NOOP("PageIconCatalog", "Bee"), QT_TRANSLATE_NOOP("PageIconKeywords", "insect busy honey")],
            ["🍎", QT_TRANSLATE_NOOP("PageIconCatalog", "Apple"), QT_TRANSLATE_NOOP("PageIconKeywords", "fruit food teacher")]
        ])
    },
    {
        id: "travel",
        name: QT_TRANSLATE_NOOP("PageIconCatalog", "Travel"),
        glyph: "🧳",
        icons: entries([
            ["🧳", QT_TRANSLATE_NOOP("PageIconCatalog", "Luggage"), QT_TRANSLATE_NOOP("PageIconKeywords", "trip suitcase packing")],
            ["🛫", QT_TRANSLATE_NOOP("PageIconCatalog", "Departure"), QT_TRANSLATE_NOOP("PageIconKeywords", "flight plane airport travel")],
            ["🗺️", QT_TRANSLATE_NOOP("PageIconCatalog", "Map"), QT_TRANSLATE_NOOP("PageIconKeywords", "travel plan route")],
            ["📍", QT_TRANSLATE_NOOP("PageIconCatalog", "Location"), QT_TRANSLATE_NOOP("PageIconKeywords", "place pin map")],
            ["🚗", QT_TRANSLATE_NOOP("PageIconCatalog", "Car"), QT_TRANSLATE_NOOP("PageIconKeywords", "drive road trip vehicle")],
            ["🚆", QT_TRANSLATE_NOOP("PageIconCatalog", "Train"), QT_TRANSLATE_NOOP("PageIconKeywords", "rail commute travel")],
            ["🚲", QT_TRANSLATE_NOOP("PageIconCatalog", "Bicycle"), QT_TRANSLATE_NOOP("PageIconKeywords", "bike ride")],
            ["⛵", QT_TRANSLATE_NOOP("PageIconCatalog", "Sailboat"), QT_TRANSLATE_NOOP("PageIconKeywords", "boat sea sailing")],
            ["🏨", QT_TRANSLATE_NOOP("PageIconCatalog", "Hotel"), QT_TRANSLATE_NOOP("PageIconKeywords", "stay booking lodging")],
            ["🏛️", QT_TRANSLATE_NOOP("PageIconCatalog", "Museum"), QT_TRANSLATE_NOOP("PageIconKeywords", "classical building history")],
            ["🗼", QT_TRANSLATE_NOOP("PageIconCatalog", "Tower"), QT_TRANSLATE_NOOP("PageIconKeywords", "tokyo paris landmark")],
            ["🗽", QT_TRANSLATE_NOOP("PageIconCatalog", "Statue"), QT_TRANSLATE_NOOP("PageIconKeywords", "new york landmark liberty")],
            ["🏔️", QT_TRANSLATE_NOOP("PageIconCatalog", "Mountain"), QT_TRANSLATE_NOOP("PageIconKeywords", "snow peak hike")],
            ["🎫", QT_TRANSLATE_NOOP("PageIconCatalog", "Ticket"), QT_TRANSLATE_NOOP("PageIconKeywords", "event pass admission")],
            ["🛂", QT_TRANSLATE_NOOP("PageIconCatalog", "Passport"), QT_TRANSLATE_NOOP("PageIconKeywords", "control border visa")],
            ["⛺", QT_TRANSLATE_NOOP("PageIconCatalog", "Tent"), QT_TRANSLATE_NOOP("PageIconKeywords", "camp outdoors")]
        ])
    },
    {
        id: "creative",
        name: QT_TRANSLATE_NOOP("PageIconCatalog", "Creative"),
        glyph: "🎨",
        icons: entries([
            ["🎨", QT_TRANSLATE_NOOP("PageIconCatalog", "Palette"), QT_TRANSLATE_NOOP("PageIconKeywords", "art design color paint")],
            ["✏️", QT_TRANSLATE_NOOP("PageIconCatalog", "Pencil"), QT_TRANSLATE_NOOP("PageIconKeywords", "sketch draft write")],
            ["🖌️", QT_TRANSLATE_NOOP("PageIconCatalog", "Brush"), QT_TRANSLATE_NOOP("PageIconKeywords", "paint art")],
            ["🖍️", QT_TRANSLATE_NOOP("PageIconCatalog", "Crayon"), QT_TRANSLATE_NOOP("PageIconKeywords", "draw kids color")],
            ["📷", QT_TRANSLATE_NOOP("PageIconCatalog", "Camera"), QT_TRANSLATE_NOOP("PageIconKeywords", "photo photography")],
            ["📸", QT_TRANSLATE_NOOP("PageIconCatalog", "Flash camera"), QT_TRANSLATE_NOOP("PageIconKeywords", "photo snapshot")],
            ["🎵", QT_TRANSLATE_NOOP("PageIconCatalog", "Music"), QT_TRANSLATE_NOOP("PageIconKeywords", "note audio song")],
            ["🎧", QT_TRANSLATE_NOOP("PageIconCatalog", "Headphones"), QT_TRANSLATE_NOOP("PageIconKeywords", "audio podcast listen")],
            ["🎸", QT_TRANSLATE_NOOP("PageIconCatalog", "Guitar"), QT_TRANSLATE_NOOP("PageIconKeywords", "music instrument band")],
            ["🎹", QT_TRANSLATE_NOOP("PageIconCatalog", "Piano"), QT_TRANSLATE_NOOP("PageIconKeywords", "keyboard music instrument")],
            ["🎤", QT_TRANSLATE_NOOP("PageIconCatalog", "Microphone"), QT_TRANSLATE_NOOP("PageIconKeywords", "sing podcast talk")],
            ["🎬", QT_TRANSLATE_NOOP("PageIconCatalog", "Clapper"), QT_TRANSLATE_NOOP("PageIconKeywords", "movie film video")],
            ["🎮", QT_TRANSLATE_NOOP("PageIconCatalog", "Game"), QT_TRANSLATE_NOOP("PageIconKeywords", "controller gaming play")],
            ["🎲", QT_TRANSLATE_NOOP("PageIconCatalog", "Dice"), QT_TRANSLATE_NOOP("PageIconKeywords", "game random chance")],
            ["🧵", QT_TRANSLATE_NOOP("PageIconCatalog", "Thread"), QT_TRANSLATE_NOOP("PageIconKeywords", "craft sewing knit")],
            ["🎭", QT_TRANSLATE_NOOP("PageIconCatalog", "Theater"), QT_TRANSLATE_NOOP("PageIconKeywords", "drama masks performance")],
            ["📐", QT_TRANSLATE_NOOP("PageIconCatalog", "Triangle ruler"), QT_TRANSLATE_NOOP("PageIconKeywords", "design measure geometry")],
            ["🖼️", QT_TRANSLATE_NOOP("PageIconCatalog", "Picture"), QT_TRANSLATE_NOOP("PageIconKeywords", "image frame gallery")],
            ["🪄", QT_TRANSLATE_NOOP("PageIconCatalog", "Magic wand"), QT_TRANSLATE_NOOP("PageIconKeywords", "magic sparkle trick")],
            ["📖", QT_TRANSLATE_NOOP("PageIconCatalog", "Open book"), QT_TRANSLATE_NOOP("PageIconKeywords", "read story novel writing")]
        ])
    },
    {
        id: "tech",
        name: QT_TRANSLATE_NOOP("PageIconCatalog", "Tech"),
        glyph: "💻",
        icons: entries([
            ["💻", QT_TRANSLATE_NOOP("PageIconCatalog", "Laptop"), QT_TRANSLATE_NOOP("PageIconKeywords", "computer code dev")],
            ["🖥️", QT_TRANSLATE_NOOP("PageIconCatalog", "Desktop"), QT_TRANSLATE_NOOP("PageIconKeywords", "computer monitor screen")],
            ["📱", QT_TRANSLATE_NOOP("PageIconCatalog", "Phone"), QT_TRANSLATE_NOOP("PageIconKeywords", "mobile app smartphone")],
            ["⌨️", QT_TRANSLATE_NOOP("PageIconCatalog", "Keyboard"), QT_TRANSLATE_NOOP("PageIconKeywords", "typing input")],
            ["🖱️", QT_TRANSLATE_NOOP("PageIconCatalog", "Mouse"), QT_TRANSLATE_NOOP("PageIconKeywords", "computer pointer")],
            ["💾", QT_TRANSLATE_NOOP("PageIconCatalog", "Disk"), QT_TRANSLATE_NOOP("PageIconKeywords", "save floppy storage")],
            ["🌐", QT_TRANSLATE_NOOP("PageIconCatalog", "Globe"), QT_TRANSLATE_NOOP("PageIconKeywords", "web internet network website")],
            ["🧪", QT_TRANSLATE_NOOP("PageIconCatalog", "Test tube"), QT_TRANSLATE_NOOP("PageIconKeywords", "experiment lab test")],
            ["🔬", QT_TRANSLATE_NOOP("PageIconCatalog", "Microscope"), QT_TRANSLATE_NOOP("PageIconKeywords", "science research lab")],
            ["🔭", QT_TRANSLATE_NOOP("PageIconCatalog", "Telescope"), QT_TRANSLATE_NOOP("PageIconKeywords", "astronomy explore")],
            ["🧬", QT_TRANSLATE_NOOP("PageIconCatalog", "DNA"), QT_TRANSLATE_NOOP("PageIconKeywords", "science biology genetics")],
            ["⚙️", QT_TRANSLATE_NOOP("PageIconCatalog", "Gear"), QT_TRANSLATE_NOOP("PageIconKeywords", "settings config system")],
            ["🔧", QT_TRANSLATE_NOOP("PageIconCatalog", "Wrench"), QT_TRANSLATE_NOOP("PageIconKeywords", "tool fix maintenance")],
            ["🔨", QT_TRANSLATE_NOOP("PageIconCatalog", "Hammer"), QT_TRANSLATE_NOOP("PageIconKeywords", "build tool construct")],
            ["🧰", QT_TRANSLATE_NOOP("PageIconCatalog", "Toolbox"), QT_TRANSLATE_NOOP("PageIconKeywords", "tools kit utilities")],
            ["🐛", QT_TRANSLATE_NOOP("PageIconCatalog", "Bug"), QT_TRANSLATE_NOOP("PageIconKeywords", "defect issue error")],
            ["📡", QT_TRANSLATE_NOOP("PageIconCatalog", "Antenna"), QT_TRANSLATE_NOOP("PageIconKeywords", "signal network satellite")],
            ["🔌", QT_TRANSLATE_NOOP("PageIconCatalog", "Plug"), QT_TRANSLATE_NOOP("PageIconKeywords", "integration power connect")],
            ["🔋", QT_TRANSLATE_NOOP("PageIconCatalog", "Battery"), QT_TRANSLATE_NOOP("PageIconKeywords", "power energy charge")],
            ["🤖", QT_TRANSLATE_NOOP("PageIconCatalog", "Robot"), QT_TRANSLATE_NOOP("PageIconKeywords", "automation ai bot")]
        ])
    },
    {
        id: "symbols",
        name: QT_TRANSLATE_NOOP("PageIconCatalog", "Symbols"),
        glyph: "🔷",
        icons: entries([
            ["🔴", QT_TRANSLATE_NOOP("PageIconCatalog", "Red circle"), QT_TRANSLATE_NOOP("PageIconKeywords", "status color dot")],
            ["🟠", QT_TRANSLATE_NOOP("PageIconCatalog", "Orange circle"), QT_TRANSLATE_NOOP("PageIconKeywords", "status color dot")],
            ["🟡", QT_TRANSLATE_NOOP("PageIconCatalog", "Yellow circle"), QT_TRANSLATE_NOOP("PageIconKeywords", "status color dot")],
            ["🟢", QT_TRANSLATE_NOOP("PageIconCatalog", "Green circle"), QT_TRANSLATE_NOOP("PageIconKeywords", "status color dot")],
            ["🔵", QT_TRANSLATE_NOOP("PageIconCatalog", "Blue circle"), QT_TRANSLATE_NOOP("PageIconKeywords", "status color dot")],
            ["🟣", QT_TRANSLATE_NOOP("PageIconCatalog", "Purple circle"), QT_TRANSLATE_NOOP("PageIconKeywords", "status color dot")],
            ["🟥", QT_TRANSLATE_NOOP("PageIconCatalog", "Red square"), QT_TRANSLATE_NOOP("PageIconKeywords", "status color block")],
            ["🟧", QT_TRANSLATE_NOOP("PageIconCatalog", "Orange square"), QT_TRANSLATE_NOOP("PageIconKeywords", "status color block")],
            ["🟨", QT_TRANSLATE_NOOP("PageIconCatalog", "Yellow square"), QT_TRANSLATE_NOOP("PageIconKeywords", "status color block")],
            ["🟩", QT_TRANSLATE_NOOP("PageIconCatalog", "Green square"), QT_TRANSLATE_NOOP("PageIconKeywords", "status color block")],
            ["🟦", QT_TRANSLATE_NOOP("PageIconCatalog", "Blue square"), QT_TRANSLATE_NOOP("PageIconKeywords", "status color block")],
            ["🟪", QT_TRANSLATE_NOOP("PageIconCatalog", "Purple square"), QT_TRANSLATE_NOOP("PageIconKeywords", "status color block")],
            ["🔷", QT_TRANSLATE_NOOP("PageIconCatalog", "Blue diamond"), QT_TRANSLATE_NOOP("PageIconKeywords", "shape")],
            ["🔶", QT_TRANSLATE_NOOP("PageIconCatalog", "Orange diamond"), QT_TRANSLATE_NOOP("PageIconKeywords", "shape")],
            ["💠", QT_TRANSLATE_NOOP("PageIconCatalog", "Diamond flower"), QT_TRANSLATE_NOOP("PageIconKeywords", "shape pattern")],
            ["♻️", QT_TRANSLATE_NOOP("PageIconCatalog", "Recycle"), QT_TRANSLATE_NOOP("PageIconKeywords", "reuse environment")],
            ["➕", QT_TRANSLATE_NOOP("PageIconCatalog", "Plus"), QT_TRANSLATE_NOOP("PageIconKeywords", "add new")],
            ["🆕", QT_TRANSLATE_NOOP("PageIconCatalog", "New"), QT_TRANSLATE_NOOP("PageIconKeywords", "fresh label")],
            ["🆗", QT_TRANSLATE_NOOP("PageIconCatalog", "OK"), QT_TRANSLATE_NOOP("PageIconKeywords", "approved good")],
            ["🚫", QT_TRANSLATE_NOOP("PageIconCatalog", "Prohibited"), QT_TRANSLATE_NOOP("PageIconKeywords", "blocked no forbidden")],
            ["⛔", QT_TRANSLATE_NOOP("PageIconCatalog", "No entry"), QT_TRANSLATE_NOOP("PageIconKeywords", "stop blocked")],
            ["💯", QT_TRANSLATE_NOOP("PageIconCatalog", "Hundred"), QT_TRANSLATE_NOOP("PageIconKeywords", "perfect score complete")]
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

function displayName(name) {
    return name ? qsTranslate("PageIconCatalog", name) : ""
}

function translatedKeywords(keywords) {
    return keywords ? qsTranslate("PageIconKeywords", keywords) : ""
}

function matches(item, q) {
    return item.icon === q
        || item.name.toLowerCase().indexOf(q) >= 0
        || item.keywords.indexOf(q) >= 0
        || displayName(item.name).toLowerCase().indexOf(q) >= 0
        || translatedKeywords(item.keywords).toLowerCase().indexOf(q) >= 0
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
    return found ? displayName(found.name) : ""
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
