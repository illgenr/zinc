#include <catch2/catch_test_macros.hpp>

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QFile>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

void registerTypesOnce() {
    static bool registered = false;
    if (registered) {
        return;
    }
    zinc::ui::registerQmlTypes();
    registered = true;
}

QString formatErrors(const QList<QQmlError>& errors) {
    QStringList lines;
    lines.reserve(errors.size());
    for (const auto& error : errors) {
        lines.append(error.toString());
    }
    return lines.join('\n');
}

bool commandsContainLabel(const QVariant& commandsVariant, const QString& label) {
    const auto list = commandsVariant.toList();
    for (const auto& entry : list) {
        const auto map = entry.toMap();
        if (map.value(QStringLiteral("label")).toString() == label) {
            return true;
        }
    }
    return false;
}

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

bool containsRegex(const QString& text, const QRegularExpression& re) {
    return re.match(text).hasMatch();
}

} // namespace

TEST_CASE("QML: SlashMenu includes Date and Now commands", "[qml]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: false\n"
        "    SlashMenu { id: menu; objectName: \"slashMenu\" }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SlashMenuHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* menu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(menu);

    const auto commands = menu->property("commands");
    REQUIRE(commands.isValid());

    REQUIRE(commandsContainLabel(commands, QStringLiteral("Date")));
    REQUIRE(commandsContainLabel(commands, QStringLiteral("Date/Time")));
    REQUIRE(commandsContainLabel(commands, QStringLiteral("Now")));
    REQUIRE(commandsContainLabel(commands, QStringLiteral("Numbered list")));
    REQUIRE(commandsContainLabel(commands, QStringLiteral("Chat")));
    REQUIRE(commandsContainLabel(commands, QStringLiteral("Table")));
}

TEST_CASE("QML: SlashMenu mobile layout avoids keyboard and respects theme", "[qml]") {
    const auto qml = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/SlashMenu.qml"));
    REQUIRE(!qml.isEmpty());

    // Dark mode: ensure TextField uses theme text colors (avoid default black-on-dark).
    REQUIRE(qml.contains(QStringLiteral("placeholderTextColor: ThemeManager.textMuted")));
    REQUIRE(qml.contains(QStringLiteral("color: ThemeManager.text")));

    // Mobile UX: list is above the filter input so the input stays visible above IME.
    const auto listPos = qml.indexOf(QStringLiteral("ListView {"));
    const auto inputPos = qml.indexOf(QStringLiteral("TextField {"));
    REQUIRE(listPos >= 0);
    REQUIRE(inputPos >= 0);
    REQUIRE(listPos < inputPos);

    // Mobile positioning: prefer anchoring above the caret/block.
    REQUIRE(containsRegex(qml, QRegularExpression(QStringLiteral(R"(desiredTopY\s*=\s*root\._isMobile\s*\?\s*\(root\.desiredY\s*-\s*root\.height\)\s*:\s*root\.desiredY)"))));

    // Keep both the highlight and its contents centered as font scaling changes row height.
    REQUIRE(qml.contains(QStringLiteral("id: commandDelegate")));
    REQUIRE(qml.contains(QStringLiteral("height: Math.max(44, commandRow.implicitHeight + ThemeManager.spacingSmall * 2)")));
    REQUIRE(qml.contains(QStringLiteral("id: commandRow")));
    REQUIRE(qml.contains(QStringLiteral("anchors.verticalCenter: parent.verticalCenter")));
    REQUIRE(qml.contains(QStringLiteral("leftMargin: ThemeManager.spacingSmall")));
    REQUIRE(qml.contains(QStringLiteral("rightMargin: ThemeManager.spacingSmall")));
}

TEST_CASE("QML: SlashMenu h1/h2/h3 filters select the matching heading first", "[qml][slashmenu]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: false\n"
        "    SlashMenu { id: menu; objectName: \"slashMenu\" }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SlashMenuHeadingAliasHost.qml")));

    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    REQUIRE(component.status() == QQmlComponent::Ready);

    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);

    auto* menu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(menu);

    for (int level = 1; level <= 3; ++level) {
        for (const auto& filter : {QStringLiteral("h%1").arg(level), QStringLiteral("H%1").arg(level)}) {
            REQUIRE(menu->setProperty("filterText", filter));
            const auto filtered = menu->property("filteredCommands").toList();
            REQUIRE(!filtered.isEmpty());
            const auto first = filtered.first().toMap();
            REQUIRE(first.value(QStringLiteral("type")).toString() == QStringLiteral("heading"));
            REQUIRE(first.value(QStringLiteral("level")).toInt() == level);
        }
    }
}

TEST_CASE("QML: SlashMenu finds Recurring List by name and by its Reusable List alias", "[qml][slashmenu][recurring]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: false\n"
        "    SlashMenu { id: menu; objectName: \"slashMenu\" }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SlashMenuRecurringAliasHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* menu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(menu);

    for (const auto& filter : {QStringLiteral("recurring"), QStringLiteral("Reusable"),
                               QStringLiteral("reusable list"), QStringLiteral("shopping")}) {
        REQUIRE(menu->setProperty("filterText", filter));
        QMetaObject::invokeMethod(menu, "updateFilteredCommands");
        const auto filtered = menu->property("filteredCommands").toList();
        REQUIRE(!filtered.isEmpty());
        REQUIRE(filtered.first().toMap().value(QStringLiteral("type")).toString() == QStringLiteral("recurring"));
    }
}

TEST_CASE("QML: SlashMenu offers month, week and year calendars", "[qml][slashmenu][calendar]") {
    registerTypesOnce();

    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(
        "import QtQuick\n"
        "import QtQuick.Controls\n"
        "import zinc\n"
        "ApplicationWindow {\n"
        "    width: 800\n"
        "    height: 600\n"
        "    visible: false\n"
        "    SlashMenu { id: menu; objectName: \"slashMenu\" }\n"
        "}\n",
        QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/SlashMenuCalendarHost.qml")));
    if (component.status() == QQmlComponent::Error) {
        FAIL(formatErrors(component.errors()).toStdString());
    }
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* menu = root->findChild<QObject*>(QStringLiteral("slashMenu"));
    REQUIRE(menu);

    const auto first = [&](const QString& filter) {
        REQUIRE(menu->setProperty("filterText", filter));
        QMetaObject::invokeMethod(menu, "updateFilteredCommands");
        const auto filtered = menu->property("filteredCommands").toList();
        REQUIRE(!filtered.isEmpty());
        const auto command = filtered.first().toMap();
        return command.value(QStringLiteral("type")).toString() + QLatin1Char(':') + command.value(QStringLiteral("view")).toString();
    };
    CHECK(first(QStringLiteral("calendar")) == QStringLiteral("calendar:month"));
    CHECK(first(QStringLiteral("cal")) == QStringLiteral("calendar:month"));
    CHECK(first(QStringLiteral("calendar week")) == QStringLiteral("calendar:week"));
    CHECK(first(QStringLiteral("weekly")) == QStringLiteral("calendar:week"));
    CHECK(first(QStringLiteral("calendar year")) == QStringLiteral("calendar:year"));
    CHECK(first(QStringLiteral("annual")) == QStringLiteral("calendar:year"));
}
