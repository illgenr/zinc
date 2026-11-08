pragma Singleton
import QtQuick
import QtCore
import "LlmRoutes.js" as Routes
import "ChatReasoning.js" as Reasoning

Item {
    id: root

    readonly property bool settingsEnabled: Qt.application.name !== "zinc_qml_tests"
    property var settings: settingsLoader.item

    // Saved API routes ({ id, name, apiUrl, model }); there is always at least one.
    property var routes: Routes.parseRoutes("", "", "")
    property string defaultRouteId: Routes.resolveDefaultId(routes, "")
    readonly property var defaultRoute: Routes.resolveRoute(routes, defaultRouteId, "")
    property bool autoCreateInputAfterCompletion: true
    // A reply's reasoning: "collapsed" or "expanded" toggle above the answer, or "discard".
    property string thinkingTrace: "collapsed"

    function newRouteId() {
        return Date.now().toString(36) + Math.random().toString(36).slice(2, 8)
    }

    function addRoute() {
        const id = newRouteId()
        routes = Routes.addRoute(routes, id)
        return id
    }

    function updateRoute(id, field, value) {
        routes = Routes.updateRoute(routes, id, field, value)
    }

    function removeRoute(id) {
        routes = Routes.removeRoute(routes, id)
        defaultRouteId = Routes.resolveDefaultId(routes, defaultRouteId)
    }

    function setDefaultRoute(id) {
        defaultRouteId = Routes.resolveDefaultId(routes, id)
    }

    // The route a chat block should use for its stored routeId.
    function routeFor(routeId) {
        return Routes.resolveRoute(routes, defaultRouteId, routeId)
    }

    function routeIndex(id) {
        return Routes.indexOfRoute(routes, id)
    }

    function routeMaxTokens(route) {
        return Routes.routeMaxTokens(route)
    }

    function routeLabel(route) {
        return Routes.routeLabel(route)
    }

    Loader {
        id: settingsLoader
        active: settingsEnabled
        sourceComponent: Settings {
            category: "LLM"
            // apiUrl and model are the single API stored before routes; read once to migrate.
            property string apiUrl: ""
            property string model: ""
            property string routesJson: ""
            property string defaultRouteId: ""
            property bool autoCreateInputAfterCompletion: true
            property string thinkingTrace: "collapsed"
        }

        onLoaded: {
            if (!item) return
            root.routes = Routes.parseRoutes(item.routesJson, item.apiUrl, item.model)
            root.defaultRouteId = Routes.resolveDefaultId(root.routes, item.defaultRouteId)
            root.autoCreateInputAfterCompletion = item.autoCreateInputAfterCompletion
            root.thinkingTrace = Reasoning.traceMode(item.thinkingTrace)
        }
    }

    Connections {
        target: settingsLoader.item
        enabled: settingsLoader.item

        function onRoutesJsonChanged() {
            if (Routes.serializeRoutes(root.routes) !== settingsLoader.item.routesJson) {
                root.routes = Routes.parseRoutes(settingsLoader.item.routesJson, "", "")
            }
        }

        function onDefaultRouteIdChanged() {
            if (root.defaultRouteId !== settingsLoader.item.defaultRouteId) {
                root.defaultRouteId = Routes.resolveDefaultId(root.routes, settingsLoader.item.defaultRouteId)
            }
        }

        function onAutoCreateInputAfterCompletionChanged() {
            if (root.autoCreateInputAfterCompletion !== settingsLoader.item.autoCreateInputAfterCompletion) {
                root.autoCreateInputAfterCompletion = settingsLoader.item.autoCreateInputAfterCompletion
            }
        }

        function onThinkingTraceChanged() {
            const mode = Reasoning.traceMode(settingsLoader.item.thinkingTrace)
            if (root.thinkingTrace !== mode) root.thinkingTrace = mode
        }
    }

    Connections {
        target: root
        enabled: settingsLoader.item

        function onRoutesChanged() {
            const json = Routes.serializeRoutes(root.routes)
            if (settingsLoader.item && settingsLoader.item.routesJson !== json) {
                settingsLoader.item.routesJson = json
            }
        }

        function onDefaultRouteIdChanged() {
            if (settingsLoader.item && settingsLoader.item.defaultRouteId !== root.defaultRouteId) {
                settingsLoader.item.defaultRouteId = root.defaultRouteId
            }
        }

        function onAutoCreateInputAfterCompletionChanged() {
            if (settingsLoader.item
                    && settingsLoader.item.autoCreateInputAfterCompletion !== root.autoCreateInputAfterCompletion) {
                settingsLoader.item.autoCreateInputAfterCompletion = root.autoCreateInputAfterCompletion
            }
        }

        function onThinkingTraceChanged() {
            if (settingsLoader.item && settingsLoader.item.thinkingTrace !== root.thinkingTrace) {
                settingsLoader.item.thinkingTrace = root.thinkingTrace
            }
        }
    }
}
