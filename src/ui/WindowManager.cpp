#include "ui/WindowManager.hpp"

#include "ui/DataStore.hpp"
#include "ui/controllers/SyncController.hpp"

#include <QDebug>
#include <QJSValue>
#include <QMetaMethod>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>

namespace zinc::ui {
namespace {
// A new window opens down and to the right of the one it came from.
constexpr int kCascadeOffset = 32;

QString currentPageId(const QObject* window) {
    auto page = window->property("currentPage");
    if (page.metaType() == QMetaType::fromType<QJSValue>()) page = page.value<QJSValue>().toVariant();
    return page.toMap().value(QStringLiteral("id")).toString();
}
} // namespace

WindowManager::WindowManager(QQmlEngine* engine, QObject* parent) : QObject(parent), engine_(engine) {}

WindowManager::~WindowManager() { destroyWindows(); }

WindowManager* WindowManager::create(QQmlEngine* engine, QJSEngine*) { return new WindowManager(engine); }

int WindowManager::windowCount() const { return static_cast<int>(liveWindows().size()); }

bool WindowManager::supported() {
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return false;
#else
    return true;
#endif
}

QObject* WindowManager::syncController() {
    if (!sync_controller_) {
        auto* controller = new SyncController(this);
        controller->setObjectName(QStringLiteral("sharedSyncController"));
        controller->setDataStore(engine_->singletonInstance<DataStore*>("zinc", "DataStore"));
        sync_controller_ = controller;
        owns_sync_controller_ = true;
    }
    return sync_controller_;
}

QObject* WindowManager::openWindow(QObject* source) {
    auto* sourceWindow = qobject_cast<QQuickWindow*>(source);
    // A window asked for by a later launch opens beside the newest one.
    if (!source && !liveWindows().isEmpty()) sourceWindow = liveWindows().last();
    if (sourceWindow && !windows_.contains(sourceWindow)) {
        // A window made outside the manager (a test's Main {}) keeps its own sync session, so the
        // windows opened from it share that one.
        if (!sync_controller_) {
            sync_controller_ = sourceWindow->property("appSyncController").value<QObject*>();
            owns_sync_controller_ = false;
        }
        track(sourceWindow, false);
    }

    QVariantMap initial{
        {QStringLiteral("sharedSyncController"), QVariant::fromValue(syncController())},
        {QStringLiteral("hostsAppServices"), liveWindows().isEmpty()},
    };
    if (sourceWindow) {
        initial.insert(QStringLiteral("x"), sourceWindow->x() + kCascadeOffset);
        initial.insert(QStringLiteral("y"), sourceWindow->y() + kCascadeOffset);
        initial.insert(QStringLiteral("width"), sourceWindow->width());
        initial.insert(QStringLiteral("height"), sourceWindow->height());
        initial.insert(QStringLiteral("initialPageId"), currentPageId(sourceWindow));
    }

    QQmlComponent component(engine_, QStringLiteral("zinc"), QStringLiteral("Main"));
    if (!component.isReady()) {
        qCritical().noquote() << "WindowManager: cannot load Main:" << component.errorString();
        return nullptr;
    }
    auto* object = component.createWithInitialProperties(initial);
    auto* window = qobject_cast<QQuickWindow*>(object);
    if (!window) {
        qCritical().noquote() << "WindowManager: Main did not create a window:" << component.errorString();
        delete object;
        return nullptr;
    }
    QQmlEngine::setObjectOwnership(window, QQmlEngine::CppOwnership);
    track(window, true);
    return window;
}

bool WindowManager::closeOtherWindows(QObject* keep) {
    for (auto* window : liveWindows()) {
        if (window != keep) window->close();
    }
    const auto remaining = liveWindows();
    return remaining.isEmpty() || (remaining.size() == 1 && remaining.first() == keep);
}

void WindowManager::destroyWindows() {
    // Closed windows may still wait for deleteLater; they too must go before the engine.
    const auto owned = owned_windows_ + closed_windows_;
    windows_.clear();
    owned_windows_.clear();
    closed_windows_.clear();
    for (const auto& window : owned) delete window.data();
}

void WindowManager::track(QQuickWindow* window, bool owned) {
    windows_.append(window);
    if (owned) owned_windows_.append(window);
    connect(window, &QWindow::visibleChanged, this, [this, window](bool visible) {
        if (!visible) untrack(window);
    });
    connect(window, &QObject::destroyed, this, [this] {
        updateHost();
        onWindowSyncStateChanged();
        emit windowCountChanged();
    });
    const auto* meta = window->metaObject();
    const auto pairing = meta->property(meta->indexOfProperty("pairingFlowActive"));
    const auto slot = metaObject()->method(metaObject()->indexOfSlot("onWindowSyncStateChanged()"));
    if (pairing.hasNotifySignal()) connect(window, pairing.notifySignal(), this, slot);
    updateHost();
    onWindowSyncStateChanged();
    emit windowCountChanged();
}

void WindowManager::untrack(QQuickWindow* window) {
    if (!windows_.removeAll(window)) return;
    disconnect(window, nullptr, this, nullptr);
    if (owned_windows_.removeAll(window)) {
        closed_windows_.append(window);
        window->deleteLater();
    }
    updateHost();
    onWindowSyncStateChanged();
    emit windowCountChanged();
}

void WindowManager::updateHost() {
    const auto windows = liveWindows();
    for (qsizetype i = 0; i < windows.size(); ++i) {
        windows[i]->setProperty("hostsAppServices", i == 0);
    }
}

void WindowManager::onWindowSyncStateChanged() {
    // A window made outside the manager drives its own controller through its bindings.
    auto* controller = qobject_cast<SyncController*>(sync_controller_.data());
    if (!controller || !owns_sync_controller_) return;
    bool pairing = false;
    for (auto* window : liveWindows()) pairing = pairing || window->property("pairingFlowActive").toBool();
    // Pairing in any window pauses incoming changes for the shared session.
    controller->setPairingFlowActive(pairing);
    controller->setApplyIncomingEnabled(!pairing);
}

QList<QQuickWindow*> WindowManager::liveWindows() const {
    QList<QQuickWindow*> out;
    for (const auto& window : windows_) {
        if (window) out.append(window.data());
    }
    return out;
}

} // namespace zinc::ui
