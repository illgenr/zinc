#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QFile>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QString>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <memory>

#include "ui/qml_types.hpp"

namespace {

#ifdef Q_OS_APPLE
const QString kEditLinkHint = QStringLiteral("Cmd+click to edit");
#else
const QString kEditLinkHint = QStringLiteral("Ctrl+click to edit");
#endif

QString readAllText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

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
    for (const auto& error : errors) {
        lines.append(error.toString());
    }
    return lines.join('\n');
}

// Window-space center of the character at `index` inside a TextEdit.
QPoint charPointInWindow(QQuickItem* textItem, int index) {
    QRectF rect;
    REQUIRE(QMetaObject::invokeMethod(textItem, "positionToRectangle", Q_RETURN_ARG(QRectF, rect), Q_ARG(int, index)));
    QRectF nextRect;
    REQUIRE(QMetaObject::invokeMethod(textItem, "positionToRectangle", Q_RETURN_ARG(QRectF, nextRect), Q_ARG(int, index + 1)));
    const QPointF local((rect.x() + nextRect.x()) / 2.0, rect.y() + rect.height() / 2.0);
    return textItem->mapToScene(local).toPoint();
}

// Hovers onto `target` from outside, like a real pointer entering, so hover state is fresh.
void hoverTo(QQuickWindow* window, QPoint target) {
    QTest::mouseMove(window, QPoint(window->width() - 2, window->height() - 2));
    QTest::qWait(20);
    QTest::mouseMove(window, target);
    QTest::qWait(20);
}

QQuickItem* findVisualItem(QQuickItem* item, const QString& name) {
    if (!item) return nullptr;
    if (item->objectName() == name) return item;
    for (auto* child : item->childItems()) {
        if (auto* found = findVisualItem(child, name)) return found;
    }
    return nullptr;
}

constexpr auto kHostQml = R"(
    import QtQuick
    import QtQuick.Controls
    import zinc
    ApplicationWindow {
        width: 800; height: 600; visible: true
        property string followed: ""
        QtObject {
            id: mockEditor
            property bool renderBlocksWhenNotFocused: true
            property var contextMenuTextControl: null
            signal externalLinkRequested(string url)
            function navigateToPage(pageId) { followed = "page:" + pageId }
            onExternalLinkRequested: function(url) { followed = url }
        }
        Item {
            id: focusSink
            objectName: "focusSink"
            focus: true
        }
        %1 {
            y: 20
            width: 600
            editor: mockEditor
            blockIndex: 0
            content: "Go <a href='https://example.com'>Example</a> end"
            onContentEdited: function(markup) { content = markup }
        }
    }
)";

struct Host {
    QQmlEngine engine;
    std::unique_ptr<QObject> root;
    QQuickWindow* window = nullptr;
    QQuickItem* paragraph = nullptr;
    QQuickItem* rendered = nullptr;
    QQuickItem* editable = nullptr;
};

// wrapped = true hosts the paragraph inside the editor's Block delegate, with its overlays.
void createHost(Host& host, bool wrapped = false, const QString& blockType = QStringLiteral("ParagraphBlock")) {
    registerTypesOnce();
    QQmlComponent component(&host.engine);
    const auto qml = QString::fromUtf8(kHostQml).arg(wrapped ? QStringLiteral("Block") : blockType);
    component.setData(qml.toUtf8(), QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LinkPointerHost.qml")));
    INFO(formatErrors(component.errors()).toStdString());
    REQUIRE(component.isReady());
    host.root.reset(component.create());
    REQUIRE(host.root);
    host.window = qobject_cast<QQuickWindow*>(host.root.get());
    REQUIRE(host.window);
    REQUIRE(QTest::qWaitForWindowExposed(host.window));
    host.rendered = findVisualItem(host.window->contentItem(), QStringLiteral("renderedBlockText"));
    REQUIRE(host.rendered);
    // The block is the nearest ancestor that owns the link helpers (Todo nests its text in a layout).
    host.paragraph = host.rendered->parentItem();
    while (host.paragraph && host.paragraph->metaObject()->indexOfMethod("linkInfoAt(QVariant)") < 0) {
        host.paragraph = host.paragraph->parentItem();
    }
    REQUIRE(host.paragraph);
    // Unfocused text blocks only build their rendered view; the editable TextEdit comes on demand.
    REQUIRE(host.paragraph->findChild<QQuickItem*>(QStringLiteral("editableBlockText")) == nullptr);
    QVariant editable;
    REQUIRE(QMetaObject::invokeMethod(host.paragraph, "ensureTextControl", Q_RETURN_ARG(QVariant, editable)));
    host.editable = editable.value<QQuickItem*>();
    REQUIRE(host.editable);
    REQUIRE(host.editable->objectName() == QStringLiteral("editableBlockText"));
    QTest::qWait(50);
}

constexpr int kLinkCharIndex = 5; // inside "Example", which starts at 3 in "Go Example end"

QString linkHrefAt(QQuickItem* block, int pos) {
    QVariant link;
    REQUIRE(QMetaObject::invokeMethod(block, "linkInfoAt", Q_RETURN_ARG(QVariant, link), Q_ARG(QVariant, pos)));
    return link.toMap().value(QStringLiteral("href")).toString();
}

// Ctrl+clicks the rendered link so the block shows "Go [Example](https://example.com) end".
void expandLink(Host& host) {
    REQUIRE(host.rendered->isVisible());
    QTest::mouseClick(host.window, Qt::LeftButton, Qt::ControlModifier, charPointInWindow(host.rendered, kLinkCharIndex));
    QTest::qWait(30);
    REQUIRE(host.editable->hasActiveFocus());
    REQUIRE(host.editable->property("text").toString() == QStringLiteral("Go [Example](https://example.com) end"));
}

} // namespace

TEST_CASE("QML: link interaction helpers build hover help and locate link spans", "[qml][editor][links]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import "qrc:/qt/qml/zinc/qml/components/blocks/LinkInteraction.js" as LinkInteraction
        QtObject {
            property string help: LinkInteraction.hoverText("linux")
            property string macHelp: LinkInteraction.hoverText("osx")
            property var nearest: LinkInteraction.nearestLinkRun([
                { start: 0, end: 2, attrs: { href: "zinc://page/a" } },
                { start: 2, end: 5, attrs: {} },
                { start: 5, end: 7, attrs: { href: "zinc://page/a" } }
            ], "zinc://page/a", 6)
            property bool pageLink: LinkInteraction.isPageLink("zinc://page/a")
            property bool dateIsPageLink: LinkInteraction.isPageLink("zinc://date/2026-01-01")
            property var span: LinkInteraction.markdownLinkSpan("a [B](https://b.test) c", "https://b.test")
            property var noSpan: LinkInteraction.markdownLinkSpan("a b c", "https://b.test")
        }
    )QML", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LinkInteractionHelpers.qml")));
    INFO(formatErrors(component.errors()).toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> obj(component.create());
    REQUIRE(obj);

    REQUIRE(obj->property("help").toString() == QStringLiteral("Ctrl+click to edit"));
    REQUIRE(obj->property("macHelp").toString() == QStringLiteral("Cmd+click to edit"));
    REQUIRE(obj->property("nearest").toMap().value(QStringLiteral("start")).toInt() == 5);
    REQUIRE(obj->property("pageLink").toBool());
    REQUIRE_FALSE(obj->property("dateIsPageLink").toBool());
    REQUIRE(obj->property("span").toMap().value(QStringLiteral("start")).toInt() == 2);
    REQUIRE(obj->property("span").toMap().value(QStringLiteral("end")).toInt() == 21);
    REQUIRE(obj->property("noSpan").isNull());
}

TEST_CASE("QML: rendered link follows on plain click", "[qml][editor][links]") {
    Host host;
    const bool wrapped = GENERATE(false, true);
    INFO("wrapped in Block: " << wrapped);
    createHost(host, wrapped);
    REQUIRE(host.rendered->isVisible());

    QTest::mouseClick(host.window, Qt::LeftButton, Qt::NoModifier, charPointInWindow(host.rendered, kLinkCharIndex));
    REQUIRE(host.root->property("followed").toString() == QStringLiteral("https://example.com"));
}

TEST_CASE("QML: rendered link ctrl+click opens raw markdown for editing", "[qml][editor][links]") {
    Host host;
    const bool wrapped = GENERATE(false, true);
    INFO("wrapped in Block: " << wrapped);
    createHost(host, wrapped);
    REQUIRE(host.rendered->isVisible());

    QTest::mouseClick(host.window, Qt::LeftButton, Qt::ControlModifier, charPointInWindow(host.rendered, kLinkCharIndex));
    QTest::qWait(30);
    REQUIRE(host.root->property("followed").toString().isEmpty());
    REQUIRE(host.editable->property("text").toString() == QStringLiteral("Go [Example](https://example.com) end"));
    REQUIRE(host.editable->hasActiveFocus());
}

TEST_CASE("QML: rendered link hover shows pointing hand and delayed ctrl+click help", "[qml][editor][links]") {
    Host host;
    const bool wrapped = GENERATE(false, true);
    INFO("wrapped in Block: " << wrapped);
    createHost(host, wrapped);
    auto* tip = host.paragraph->findChild<QObject*>(QStringLiteral("linkHoverToolTip"));
    REQUIRE(tip);

    hoverTo(host.window, charPointInWindow(host.rendered, kLinkCharIndex));
    REQUIRE(host.window->cursor().shape() == Qt::PointingHandCursor);
    REQUIRE_FALSE(tip->property("visible").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(tip->property("visible").toBool(), 3000);
    REQUIRE(tip->property("text").toString() == kEditLinkHint);

    QTest::mouseMove(host.window, charPointInWindow(host.rendered, 0));
    QTest::qWait(20);
    REQUIRE(host.window->cursor().shape() == Qt::IBeamCursor);
    REQUIRE_FALSE(tip->property("visible").toBool());
}

TEST_CASE("QML: live-edit link follows on click and edits on ctrl+click", "[qml][editor][links]") {
    Host host;
    const bool wrapped = GENERATE(false, true);
    INFO("wrapped in Block: " << wrapped);
    createHost(host, wrapped);
    host.editable->forceActiveFocus();
    QTest::qWait(30);
    REQUIRE(host.editable->isVisible());

    hoverTo(host.window, charPointInWindow(host.editable, kLinkCharIndex));
    REQUIRE(host.window->cursor().shape() == Qt::PointingHandCursor);

    QTest::mouseClick(host.window, Qt::LeftButton, Qt::NoModifier, charPointInWindow(host.editable, kLinkCharIndex));
    REQUIRE(host.root->property("followed").toString() == QStringLiteral("https://example.com"));

    host.root->setProperty("followed", QString());
    QTest::mouseClick(host.window, Qt::LeftButton, Qt::ControlModifier, charPointInWindow(host.editable, kLinkCharIndex));
    QTest::qWait(30);
    REQUIRE(host.root->property("followed").toString().isEmpty());
    REQUIRE(host.editable->property("text").toString() == QStringLiteral("Go [Example](https://example.com) end"));

    // Plain text no longer carries a link, so it behaves like ordinary text.
    QTest::mouseMove(host.window, charPointInWindow(host.editable, 0));
    QTest::qWait(20);
    REQUIRE(host.window->cursor().shape() == Qt::IBeamCursor);
}

TEST_CASE("QML: links inside the full BlockEditor get hand cursor, delayed help and click-to-follow", "[qml][editor][links]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 900; height: 700; visible: true
            property string followed: ""
            BlockEditor {
                id: editor
                anchors.fill: parent
            }
            Connections {
                target: editor
                function onExternalLinkRequested(url) { followed = url }
            }
            Component.onCompleted: {
                editor.blocksModel.clear()
                editor.blocksModel.append({ blockId: "a", blockType: "paragraph",
                    content: "Go <a href='https://example.com'>Example</a> end",
                    depth: 0, checked: false, collapsed: false, language: "", headingLevel: 0 })
            }
        }
    )QML", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/BlockEditorLinkPointerHost.qml")));
    INFO(formatErrors(component.errors()).toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    QTest::qWait(100);
    auto* rendered = findVisualItem(window->contentItem(), QStringLiteral("renderedBlockText"));
    REQUIRE(rendered);
    REQUIRE(rendered->isVisible());
    auto* tip = rendered->parentItem()->findChild<QObject*>(QStringLiteral("linkHoverToolTip"));
    REQUIRE(tip);

    hoverTo(window, charPointInWindow(rendered, kLinkCharIndex));
    REQUIRE(window->cursor().shape() == Qt::PointingHandCursor);
    QTRY_VERIFY_WITH_TIMEOUT(tip->property("visible").toBool(), 3000);
    REQUIRE(tip->property("text").toString() == kEditLinkHint);

    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, charPointInWindow(rendered, kLinkCharIndex));
    REQUIRE(root->property("followed").toString() == QStringLiteral("https://example.com"));

    QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, charPointInWindow(rendered, kLinkCharIndex));
    QTest::qWait(50);
    // Ctrl+click builds the editable TextEdit on demand to show the link markdown.
    auto* editable = rendered->parentItem()->findChild<QQuickItem*>(QStringLiteral("editableBlockText"));
    REQUIRE(editable);
    REQUIRE(editable->property("text").toString() == QStringLiteral("Go [Example](https://example.com) end"));
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::qWait(20);
    REQUIRE(editable->property("text").toString() == QStringLiteral("Go Example end"));
    REQUIRE(editable->hasActiveFocus());
}

TEST_CASE("QML: kanban card links follow on click and select raw markdown on ctrl+click", "[qml][kanban][links]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 900; height: 500; visible: true
            property string followed: ""
            QtObject {
                id: mockEditor
                signal externalLinkRequested(string url)
                function navigateToPage(pageId) { followed = "page:" + pageId }
                onExternalLinkRequested: function(url) { followed = url }
            }
            KanbanBlock {
                width: 900; height: 420
                editor: mockEditor
                blockIndex: 0
                content: '{"columns":[{"title":"Todo","cards":["Go [Example](https://example.com) end"]}]}'
                onContentEdited: (newContent) => content = newContent
            }
        }
    )QML", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/KanbanLinkPointerHost.qml")));
    INFO(formatErrors(component.errors()).toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));
    QTest::qWait(50);
    auto* rendered = findVisualItem(window->contentItem(), QStringLiteral("kanbanCardRendered"));
    auto* editor = findVisualItem(window->contentItem(), QStringLiteral("kanbanCardEditor"));
    REQUIRE(rendered);
    REQUIRE(editor);
    REQUIRE(rendered->isVisible());

    hoverTo(window, charPointInWindow(rendered, kLinkCharIndex));
    REQUIRE(window->cursor().shape() == Qt::PointingHandCursor);

    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, charPointInWindow(rendered, kLinkCharIndex));
    REQUIRE(root->property("followed").toString() == QStringLiteral("https://example.com"));

    root->setProperty("followed", QString());
    QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, charPointInWindow(rendered, kLinkCharIndex));
    QTest::qWait(30);
    REQUIRE(root->property("followed").toString().isEmpty());
    REQUIRE(editor->hasActiveFocus());
    REQUIRE(editor->property("selectedText").toString() == QStringLiteral("[Example](https://example.com)"));
}

TEST_CASE("QML: Esc collapses an expanded link back into a link, keeping edits", "[qml][editor][links][linkedit]") {
    const QString blockType = GENERATE(QStringLiteral("ParagraphBlock"), QStringLiteral("HeadingBlock"),
                                       QStringLiteral("QuoteBlock"), QStringLiteral("TodoBlock"));
    INFO(blockType.toStdString());
    Host host;
    createHost(host, false, blockType);
    expandLink(host);

    host.editable->setProperty("cursorPosition", 4); // just after "["
    QTest::keyClick(host.window, 'x');
    REQUIRE(host.editable->property("text").toString() == QStringLiteral("Go [xExample](https://example.com) end"));

    QTest::keyClick(host.window, Qt::Key_Escape);
    REQUIRE(host.editable->property("text").toString() == QStringLiteral("Go xExample end"));
    REQUIRE(linkHrefAt(host.paragraph, 6) == QStringLiteral("https://example.com"));
    REQUIRE(host.editable->property("cursorPosition").toInt() == 11);
    REQUIRE(host.editable->hasActiveFocus());
    REQUIRE(host.paragraph->property("content").toString().contains(QStringLiteral("https://example.com")));
}

TEST_CASE("QML: moving the cursor out of an expanded link collapses it", "[qml][editor][links][linkedit]") {
    Host host;
    createHost(host);
    expandLink(host);

    QTest::keyClick(host.window, Qt::Key_End);
    REQUIRE(host.editable->property("text").toString() == QStringLiteral("Go Example end"));
    REQUIRE(linkHrefAt(host.paragraph, kLinkCharIndex) == QStringLiteral("https://example.com"));
    REQUIRE(host.editable->property("cursorPosition").toInt() == 14);

    // Moving around afterwards is ordinary navigation again.
    QTest::keyClick(host.window, Qt::Key_Home);
    REQUIRE(host.editable->property("text").toString() == QStringLiteral("Go Example end"));
}

TEST_CASE("QML: leaving the block collapses an expanded link", "[qml][editor][links][linkedit]") {
    Host host;
    createHost(host);
    expandLink(host);

    auto* sink = host.root->findChild<QQuickItem*>(QStringLiteral("focusSink"));
    REQUIRE(sink);
    sink->forceActiveFocus();
    QTest::qWait(30);
    REQUIRE(host.editable->property("text").toString() == QStringLiteral("Go Example end"));
    REQUIRE(linkHrefAt(host.paragraph, kLinkCharIndex) == QStringLiteral("https://example.com"));
}

TEST_CASE("QML: text typed before an expanded link stays outside the collapsed link", "[qml][editor][links][linkedit]") {
    Host host;
    createHost(host);
    expandLink(host);

    host.editable->setProperty("cursorPosition", 3); // just before "["
    QTest::keyClick(host.window, 'y');
    QTest::keyClick(host.window, Qt::Key_Escape);
    REQUIRE(host.editable->property("text").toString() == QStringLiteral("Go yExample end"));
    REQUIRE(linkHrefAt(host.paragraph, 6).isEmpty() == false);
    REQUIRE(linkHrefAt(host.paragraph, 3).isEmpty());
}

TEST_CASE("QML: an expanded link edited into invalid markdown stays plain text", "[qml][editor][links][linkedit]") {
    Host host;
    createHost(host);
    expandLink(host);

    host.editable->setProperty("cursorPosition", 4);
    QTest::keyClick(host.window, Qt::Key_Backspace); // removes "["
    QTest::keyClick(host.window, Qt::Key_Escape);
    REQUIRE(host.editable->property("text").toString() == QStringLiteral("Go Example](https://example.com) end"));
    REQUIRE(linkHrefAt(host.paragraph, kLinkCharIndex).isEmpty());
}

TEST_CASE("QML: typing two spaces after a link returns to plain text", "[qml][editor][links]") {
    Host host;
    createHost(host);
    // A link at the very end of the block is where typed text inherits the link.
    host.paragraph->setProperty("content", QStringLiteral("Go <a href='https://example.com'>Example</a>"));
    host.editable->forceActiveFocus();
    QTest::qWait(30);
    host.editable->setProperty("cursorPosition", 10); // end of "Example"
    for (const char ch : QByteArray(" x")) QTest::keyClick(host.window, ch);
    REQUIRE(linkHrefAt(host.paragraph, 11) == QStringLiteral("https://example.com")); // one space: still the title
    QTest::keyClick(host.window, Qt::Key_Backspace);
    for (const char ch : QByteArray(" more")) QTest::keyClick(host.window, ch);
    REQUIRE(host.editable->property("text").toString() == QStringLiteral("Go Example  more"));
    REQUIRE(linkHrefAt(host.paragraph, 9) == QStringLiteral("https://example.com"));
    REQUIRE(linkHrefAt(host.paragraph, 11).isEmpty());
    REQUIRE(linkHrefAt(host.paragraph, 14).isEmpty());
    REQUIRE(host.paragraph->property("content").toString().endsWith(QStringLiteral(">Example</a>  more")));
}

TEST_CASE("QML: link interaction finds markdown links in edited source", "[qml][editor][links][linkedit]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import "qrc:/qt/qml/zinc/qml/components/blocks/LinkInteraction.js" as LinkInteraction
        QtObject {
            property var plain: LinkInteraction.findMarkdownLink("[A b](https://x.test/a_(b))")
            property var prefixed: LinkInteraction.findMarkdownLink("Y[A](zinc://page/p)")
            property var broken: LinkInteraction.findMarkdownLink("A](https://x.test)")
            property var spaced: LinkInteraction.findMarkdownLink("[A](not a url)")
        }
    )QML", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/LinkInteractionFind.qml")));
    INFO(formatErrors(component.errors()).toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> obj(component.create());
    REQUIRE(obj);
    const auto plain = obj->property("plain").toMap();
    REQUIRE(plain.value(QStringLiteral("label")).toString() == QStringLiteral("A b"));
    REQUIRE(plain.value(QStringLiteral("href")).toString() == QStringLiteral("https://x.test/a_(b)"));
    REQUIRE(plain.value(QStringLiteral("start")).toInt() == 0);
    const auto prefixed = obj->property("prefixed").toMap();
    REQUIRE(prefixed.value(QStringLiteral("start")).toInt() == 1);
    REQUIRE(prefixed.value(QStringLiteral("end")).toInt() == 19);
    REQUIRE(obj->property("broken").isNull());
    REQUIRE(obj->property("spaced").isNull());
}

TEST_CASE("QML: mouse back/forward buttons request history navigation without blocking other clicks", "[qml][navigation]") {
    registerTypesOnce();
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(R"QML(
        import QtQuick
        import QtQuick.Controls
        import zinc
        ApplicationWindow {
            width: 400; height: 300; visible: true
            property int backs: 0
            property int forwards: 0
            property int clicks: 0
            header: Rectangle { height: 40 }
            MouseArea {
                objectName: "underneath"
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: clicks++
            }
            MouseHistoryButtons {
                parent: contentItem.parent
                anchors.fill: parent
                z: 10000
                onBackRequested: backs++
                onForwardRequested: forwards++
            }
        }
    )QML", QUrl(QStringLiteral("qrc:/qt/qml/zinc/tests/MouseHistoryButtonsHost.qml")));
    INFO(formatErrors(component.errors()).toStdString());
    REQUIRE(component.isReady());
    std::unique_ptr<QObject> root(component.create());
    REQUIRE(root);
    auto* window = qobject_cast<QQuickWindow*>(root.get());
    REQUIRE(window);
    REQUIRE(QTest::qWaitForWindowExposed(window));

    QTest::mouseClick(window, Qt::BackButton, Qt::NoModifier, QPoint(200, 150));
    REQUIRE(root->property("backs").toInt() == 1);
    QTest::mouseClick(window, Qt::ForwardButton, Qt::NoModifier, QPoint(200, 20)); // over the header
    REQUIRE(root->property("forwards").toInt() == 1);

    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, QPoint(200, 150));
    REQUIRE(root->property("clicks").toInt() == 1);
    hoverTo(window, QPoint(200, 150));
    REQUIRE(window->cursor().shape() == Qt::PointingHandCursor);
}

TEST_CASE("QML: main window maps mouse back/forward buttons to page history", "[qml][navigation]") {
    const auto main = readAllText(QStringLiteral(":/qt/qml/zinc/qml/Main.qml"));
    REQUIRE(!main.isEmpty());
    REQUIRE(main.contains(QStringLiteral("MouseHistoryButtons {")));
    REQUIRE(main.contains(QStringLiteral("onBackRequested: root.navigateBackInHistory()")));
    REQUIRE(main.contains(QStringLiteral("onForwardRequested: root.navigateForwardInHistory()")));
}

TEST_CASE("QML: text blocks share the link pointer affordances", "[qml][editor][links]") {
    for (const auto* name : {"ParagraphBlock", "HeadingBlock", "QuoteBlock", "TodoBlock"}) {
        const auto source = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/%1.qml").arg(QLatin1String(name)));
        INFO(name);
        REQUIRE(!source.isEmpty());
        REQUIRE(source.contains(QStringLiteral("LinkHoverToolTip")));
        REQUIRE(source.contains(QStringLiteral("root.liveLinkAtPoint(")));
        REQUIRE(source.contains(QStringLiteral("root.renderedLinkAtPoint(")));
        REQUIRE(source.contains(QStringLiteral("Qt.PointingHandCursor")));
    }
}

TEST_CASE("QML: Editable blocks define live-link follow and edit affordances", "[qml][editor][links]") {
    const auto paragraph = readAllText(QStringLiteral(":/qt/qml/zinc/qml/components/blocks/ParagraphBlock.qml"));
    REQUIRE(!paragraph.isEmpty());

    REQUIRE(paragraph.contains(QStringLiteral("text: qsTr(\"Follow link\")")));
    REQUIRE(paragraph.contains(QStringLiteral("text: qsTr(\"Edit link\")")));
    REQUIRE(paragraph.contains(QStringLiteral("Qt.Key_Enter")));
    REQUIRE(paragraph.contains(QStringLiteral("Qt.Key_E")));
    REQUIRE(paragraph.contains(QStringLiteral("replaceLinkWithMarkdown")));
}
