// Pure helpers for the pairing and sync-approval dialogs.
.pragma library

// "::ffff:192.168.1.9" is how a dual-stack socket reports an IPv4 peer; show the IPv4 form.
function displayHost(host) {
    const text = host === undefined || host === null ? "" : String(host).trim()
    const mapped = /^::ffff:(\d{1,3}(\.\d{1,3}){3})$/i.exec(text)
    return mapped ? mapped[1] : text
}

function endpointText(host, port) {
    const shown = displayHost(host)
    return shown !== "" && port > 0 ? shown + ":" + port : ""
}

// Sync errors end with the endpoint they are about, as "(host:port)" or "to host:port".
function errorEndpoint(message) {
    const text = message === undefined || message === null ? "" : String(message)
    const match = /\(([^()\s]*):(\d+)\)\s*$/.exec(text) || /\bto (\S*):(\d+)\s*$/.exec(text)
    return match ? { host: displayHost(match[1]), port: Number(match[2]) } : null
}

// A pending probe only fails on errors about its own device; with discovery running, other
// devices' connection errors arrive at any time.
function errorConcernsProbe(message, probe) {
    if (!probe) return false
    const endpoint = errorEndpoint(message)
    return !endpoint || (endpoint.host !== "" && endpoint.host === displayHost(probe.host))
}

// Pairing waits on a person accepting on the other device.
function probeTimeoutMs(mode) {
    return mode === "pair" ? 90000 : 8000
}

function discoveredUserName(peers, deviceId) {
    const peer = (peers || []).find(entry => !!entry && entry.deviceId === deviceId)
    return peer && peer.userName ? String(peer.userName).trim() : ""
}

// A stable hue (0-1) per device so the same device looks the same in every list and prompt.
function badgeHue(key) {
    const text = key === undefined || key === null ? "" : String(key)
    let hash = 2166136261
    for (let i = 0; i < text.length; ++i) hash = Math.imul(hash ^ text.charCodeAt(i), 16777619)
    return (hash >>> 0) % 360 / 360
}
