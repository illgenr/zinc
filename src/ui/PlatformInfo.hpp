#pragma once

#include <QObject>
#include <QQmlEngine>
#include <QJSEngine>
#include <QtQml/qqml.h>

namespace zinc::ui {

// The value Qt.platform.os has in this build: "android", "ios", "osx", "windows", "linux", ...
QString nativeQmlPlatformOs();

// `override` when it is set, else `native`. ZINC_UI_PLATFORM=ios makes a desktop build show the
// iOS layout, e.g. for App Store iPad screenshots taken from a desktop window.
QString uiPlatformOs(const QString& override, const QString& native);

/**
 * PlatformInfo.os is what QML checks instead of Qt.platform.os, which is fixed at compile time.
 * It is uiPlatformOs(ZINC_UI_PLATFORM, nativeQmlPlatformOs()). The override only changes the UI:
 * C++ platform code (sharing, file pickers, keyboard) stays native.
 */
class PlatformInfo : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString os READ os CONSTANT)
    Q_PROPERTY(bool usesMaterialStyle READ usesMaterialStyle CONSTANT)

public:
    explicit PlatformInfo(QObject* parent = nullptr);

    static PlatformInfo* create(QQmlEngine* engine, QJSEngine*) {
        static PlatformInfo instance;
        engine->setObjectOwnership(&instance, QQmlEngine::CppOwnership);
        return &instance;
    }

    QString os() const { return os_; }
    bool usesMaterialStyle() const;

private:
    QString os_;
};

} // namespace zinc::ui
