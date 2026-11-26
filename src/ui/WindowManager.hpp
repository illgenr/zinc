#pragma once

#include <QList>
#include <QObject>
#include <QPointer>

class QJSEngine;
class QQmlEngine;
class QQuickWindow;

namespace zinc::ui {

// Opens and tracks the process's main windows (Main.qml). All of them show the one open workspace
// and share one SyncController; the first open window hosts app-wide services (sync start, peer
// prompts, update checks, saved UI state), and the next one takes over when it closes.
class WindowManager : public QObject {
    Q_OBJECT
    Q_PROPERTY(int windowCount READ windowCount NOTIFY windowCountChanged)
    Q_PROPERTY(bool supported READ supported CONSTANT)

public:
    explicit WindowManager(QQmlEngine* engine, QObject* parent = nullptr);
    ~WindowManager() override;

    static WindowManager* create(QQmlEngine* engine, QJSEngine*);

    int windowCount() const;
    // Desktop only: mobile platforms show one full-screen window.
    static bool supported();
    // The shared sync session, created on first use.
    QObject* syncController();

    // Opens a main window beside `source` (default: the newest window), on the page that window shows.
    Q_INVOKABLE QObject* openWindow(QObject* source = nullptr);
    // Closes every window but `keep`; false if one refused to close (e.g. an edit could not be saved).
    Q_INVOKABLE bool closeOtherWindows(QObject* keep);
    // Deletes every window now (shutdown and tests).
    void destroyWindows();

signals:
    void windowCountChanged();

private slots:
    void onWindowSyncStateChanged();

private:
    void track(QQuickWindow* window, bool owned);
    void untrack(QQuickWindow* window);
    void updateHost();
    QList<QQuickWindow*> liveWindows() const;

    QQmlEngine* engine_;
    QPointer<QObject> sync_controller_;
    bool owns_sync_controller_ = false;
    QList<QPointer<QQuickWindow>> windows_;
    QList<QPointer<QQuickWindow>> owned_windows_;
    QList<QPointer<QQuickWindow>> closed_windows_;
};

} // namespace zinc::ui
