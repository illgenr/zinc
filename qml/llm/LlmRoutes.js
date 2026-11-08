.pragma library

// Saved LLM API routes: [{ id, name, apiUrl, model, maxTokens }]. maxTokens is the text
// typed in settings; empty leaves the limit to the server. Every function here is pure
// and returns new arrays, so LlmPreferences can assign the result back.

const defaultApiUrl = "http://localhost:11434/v1"
const defaultModel = "llama3.2"

function makeRoute(id, name, apiUrl, model, maxTokens) {
    return {
        id: String(id || ""),
        name: String(name || ""),
        apiUrl: String(apiUrl || ""),
        model: String(model || ""),
        maxTokens: String(maxTokens || "").trim()
    }
}

function copyRoute(r) {
    return makeRoute(r.id, r.name, r.apiUrl, r.model, r.maxTokens)
}

// The limit sent as max_tokens; 0 (anything but a positive whole number) means none.
function routeMaxTokens(route) {
    if (!route) return 0
    const text = String(route.maxTokens || "").trim()
    if (!/^[0-9]+$/.test(text)) return 0
    return parseInt(text, 10)
}

// The stored form leaves out an empty limit.
function storedRoute(r) {
    const route = copyRoute(r)
    if (route.maxTokens === "") delete route.maxTokens
    return route
}

function isRoute(value) {
    return value !== null && typeof value === "object" && typeof value.id === "string" && value.id !== ""
}

function uniqueById(routes) {
    const seen = {}
    return routes.filter(function(route) {
        if (seen[route.id]) return false
        seen[route.id] = true
        return true
    })
}

// Reads the stored JSON. A missing or broken value falls back to one route built from
// the single API URL and model stored before routes existed.
function parseRoutes(json, legacyApiUrl, legacyModel) {
    let parsed = []
    try {
        parsed = JSON.parse(json || "[]")
    } catch (e) {
        parsed = []
    }
    const routes = Array.isArray(parsed)
        ? uniqueById(parsed.filter(isRoute).map(copyRoute))
        : []
    if (routes.length > 0) return routes
    return [makeRoute("default", "", legacyApiUrl || defaultApiUrl, legacyModel || defaultModel)]
}

function serializeRoutes(routes) {
    return JSON.stringify(routes.map(storedRoute))
}

function indexOfRoute(routes, id) {
    for (let i = 0; i < routes.length; ++i) {
        if (routes[i].id === id) return i
    }
    return -1
}

function addRoute(routes, id) {
    return routes.concat([makeRoute(id, "", defaultApiUrl, defaultModel)])
}

function updateRoute(routes, id, field, value) {
    return routes.map(function(r) {
        if (r.id !== id) return r
        const next = copyRoute(r)
        if (field === "name" || field === "apiUrl" || field === "model") next[field] = String(value || "")
        if (field === "maxTokens") next.maxTokens = String(value || "").trim()
        return next
    })
}

// The last route cannot be removed: the chat block always needs one.
function removeRoute(routes, id) {
    if (routes.length <= 1) return routes
    return routes.filter(function(r) { return r.id !== id })
}

function resolveDefaultId(routes, defaultId) {
    if (indexOfRoute(routes, defaultId) >= 0) return defaultId
    return routes.length > 0 ? routes[0].id : ""
}

// The route a chat block uses: its own pick if it still exists, else the default.
function resolveRoute(routes, defaultId, routeId) {
    const own = indexOfRoute(routes, routeId)
    if (own >= 0) return routes[own]
    const fallback = indexOfRoute(routes, resolveDefaultId(routes, defaultId))
    return fallback >= 0 ? routes[fallback] : null
}

function routeLabel(route) {
    if (!route) return ""
    return route.name.trim() || route.model.trim() || route.apiUrl.trim()
}
