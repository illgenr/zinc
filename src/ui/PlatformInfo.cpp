#include "ui/PlatformInfo.hpp"

#include <QQuickStyle>
#include <QSysInfo>

namespace zinc::ui {

QString nativeQmlPlatformOs() {
    // Same names as QQmlPlatform::os().
#if defined(Q_OS_ANDROID)
    return QStringLiteral("android"); // i18n-ignore: platform id
#elif defined(Q_OS_IOS)
    return QStringLiteral("ios"); // i18n-ignore: platform id
#elif defined(Q_OS_MACOS)
    return QStringLiteral("osx"); // i18n-ignore: platform id
#elif defined(Q_OS_WIN)
    return QStringLiteral("windows"); // i18n-ignore: platform id
#elif defined(Q_OS_LINUX)
    return QStringLiteral("linux"); // i18n-ignore: platform id
#else
    return QSysInfo::productType();
#endif
}

QString uiPlatformOs(const QString& override, const QString& native) {
    const auto trimmed = override.trimmed();
    return trimmed.isEmpty() ? native : trimmed;
}

PlatformInfo::PlatformInfo(QObject* parent)
    : QObject(parent),
      os_(uiPlatformOs(qEnvironmentVariable("ZINC_UI_PLATFORM"), nativeQmlPlatformOs())) {}

bool PlatformInfo::usesMaterialStyle() const {
    return QQuickStyle::name().compare(QStringLiteral("Material"), Qt::CaseInsensitive) == 0; // i18n-ignore: Qt Quick Controls style name
}

} // namespace zinc::ui
