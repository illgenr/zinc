#include "ui/qml_types.hpp"
#include "ui/Clipboard.hpp"
#include "ui/AutoUpdater.hpp"
#include "ui/DataStore.hpp"
#include "ui/Cmark.hpp"
#include "ui/MarkdownBlocks.hpp"
#include "ui/SnapshotBuilder.hpp"
#include "ui/InlineFormatting.hpp"
#include "ui/InlineRichText.hpp"
#include "ui/InlineRichTextHighlighter.hpp"
#include "ui/SpellChecker.hpp"
#include "ui/SpellingUnderline.hpp"
#include "ui/FontUtils.hpp"
#include "ui/PlatformInfo.hpp"
#include "ui/ExtensionRegistry.hpp"
#include "ui/CodeHighlighter.hpp"
#include "ui/SchemeReplController.hpp"
#include "ui/ExtensionCommandController.hpp"
#include "ui/application/EditorDocumentBridge.hpp"
#include "ui/application/LiveDocumentRegistry.hpp"
#include "ui/LocaleManager.hpp"
#include "ui/TextAnalysis.hpp"
#include "ui/WindowManager.hpp"
#include "ui/models/BlockModel.hpp"
#include "ui/models/PageTreeModel.hpp"
#include "ui/models/VisibleRowsProxyModel.hpp"
#include "ui/models/SearchResultModel.hpp"
#include "ui/controllers/EditorController.hpp"
#include "ui/controllers/ShareContactService.hpp"
#include "ui/controllers/SyncController.hpp"
#include "ui/controllers/LlmController.hpp"
#include "ui/TextDiff.hpp"
#include "ui/controllers/DeveloperConsoleController.hpp"
#include "ui/graph/PageGraphController.hpp"
#include "platform/android/android_utils.hpp"

namespace zinc::ui {

void registerQmlTypes() {
    static bool registered = false;
    if (registered) {
        return;
    }
    registered = true;

    // Data Store singleton (registered under "zinc" module to match QML imports)
    qmlRegisterSingletonType<DataStore>("zinc", 1, 0, "DataStore",
        [](QQmlEngine* engine, QJSEngine*) -> QObject* {
            auto* store = DataStore::sharedInstance(engine);
            QQmlEngine::setObjectOwnership(store, QQmlEngine::CppOwnership);
            return store;
        });
    qmlRegisterSingletonType<SnapshotBuilder>("zinc", 1, 0, "SyncSnapshotBuilder",
        [](QQmlEngine*, QJSEngine*) -> QObject* {
            auto* builder = &SnapshotBuilder::instance();
            QQmlEngine::setObjectOwnership(builder, QQmlEngine::CppOwnership);
            return builder;
        });
    qmlRegisterSingletonType<TextDiff>("zinc", 1, 0, "TextDiff",
        [](QQmlEngine* engine, QJSEngine*) -> QObject* {
            return new TextDiff(engine);
        });
    qmlRegisterSingletonType<Clipboard>("zinc", 1, 0, "Clipboard", Clipboard::create);
    qmlRegisterSingletonType<AutoUpdater>("zinc", 1, 0, "AutoUpdater", AutoUpdater::create);
    qmlRegisterSingletonType<WindowManager>("zinc", 1, 0, "WindowManager", WindowManager::create);
	qmlRegisterSingletonType<MarkdownBlocks>("zinc", 1, 0, "MarkdownBlocks",
        [](QQmlEngine*, QJSEngine*) -> QObject* {
            auto* blocks = &MarkdownBlocks::instance();
            QQmlEngine::setObjectOwnership(blocks, QQmlEngine::CppOwnership);
            return blocks;
        });
	qmlRegisterSingletonType<Cmark>("zinc", 1, 0, "Cmark",
        [](QQmlEngine*, QJSEngine*) -> QObject* {
            auto* cmark = &Cmark::instance();
            QQmlEngine::setObjectOwnership(cmark, QQmlEngine::CppOwnership);
            return cmark;
        });
	qmlRegisterSingletonType<InlineFormatting>("zinc", 1, 0, "InlineFormatting", InlineFormatting::create);
	qmlRegisterSingletonType<InlineRichText>("zinc", 1, 0, "InlineRichText", InlineRichText::create);
	qmlRegisterSingletonType<FontUtils>("zinc", 1, 0, "FontUtils", FontUtils::create);
	qmlRegisterSingletonType<PlatformInfo>("zinc", 1, 0, "PlatformInfo", PlatformInfo::create);
    qmlRegisterSingletonType<ExtensionRegistry>("zinc", 1, 0, "ExtensionRegistry", ExtensionRegistry::create);
	qmlRegisterSingletonType<TextAnalysis>("zinc", 1, 0, "TextAnalysis", TextAnalysis::create);
    qmlRegisterSingletonType<graph::PageGraphController>("zinc", 1, 0, "PageGraphController", graph::PageGraphController::create);
	qmlRegisterSingletonType<SpellChecker>("zinc", 1, 0, "SpellChecker",
        [](QQmlEngine*, QJSEngine*) -> QObject* {
            auto* checker = &SpellChecker::instance();
            QQmlEngine::setObjectOwnership(checker, QQmlEngine::CppOwnership);
            return checker;
        });
	qmlRegisterSingletonType<LocaleManager>("zinc", 1, 0, "LocaleManager",
        [](QQmlEngine*, QJSEngine*) -> QObject* {
            auto* manager = &LocaleManager::instance();
            QQmlEngine::setObjectOwnership(manager, QQmlEngine::CppOwnership);
            return manager;
        });
	qmlRegisterType<SchemeReplController>("zinc", 1, 0, "SchemeReplController");
	qmlRegisterType<ExtensionCommandController>("zinc", 1, 0, "ExtensionCommandController");
	qmlRegisterType<EditorDocumentBridge>("zinc", 1, 0, "EditorDocumentBridge");
	qmlRegisterSingletonType<LiveDocumentRegistry>("zinc", 1, 0, "LiveDocuments",
        [](QQmlEngine*, QJSEngine*) -> QObject* {
            auto* registry = &LiveDocumentRegistry::instance();
            QQmlEngine::setObjectOwnership(registry, QQmlEngine::CppOwnership);
            return registry;
        });
	qmlRegisterType<SpellingUnderline>("zinc", 1, 0, "SpellingUnderline");
	qmlRegisterType<InlineRichTextHighlighter>("zinc", 1, 0, "InlineRichTextHighlighter");
	qmlRegisterType<CodeHighlighter>("zinc", 1, 0, "CodeHighlighter");
	    
	// Platform utilities
	qmlRegisterSingletonType<platform::AndroidUtils>("zinc", 1, 0, "AndroidUtils", platform::AndroidUtils::create);

    // Models
    qmlRegisterType<BlockModel>("Zinc", 1, 0, "BlockModel");
    qmlRegisterType<PageTreeModel>("Zinc", 1, 0, "PageTreeModel");
    qmlRegisterType<VisibleRowsProxyModel>("Zinc", 1, 0, "VisibleRowsProxyModel");
    qmlRegisterType<SearchResultModel>("Zinc", 1, 0, "SearchResultModel");
    qmlRegisterType<BlockModel>("zinc", 1, 0, "BlockModel");
    qmlRegisterType<PageTreeModel>("zinc", 1, 0, "PageTreeModel");
    qmlRegisterType<VisibleRowsProxyModel>("zinc", 1, 0, "VisibleRowsProxyModel");
    qmlRegisterType<SearchResultModel>("zinc", 1, 0, "SearchResultModel");
    
    // Controllers
    qmlRegisterType<EditorController>("Zinc", 1, 0, "EditorController");
    qmlRegisterType<SyncController>("Zinc", 1, 0, "SyncController");
    qmlRegisterType<ShareContactService>("Zinc", 1, 0, "ShareContactService");
    qmlRegisterType<LlmController>("zinc", 1, 0, "LlmController");
    qmlRegisterType<DeveloperConsoleController>("Zinc", 1, 0, "DeveloperConsoleController");
}

} // namespace zinc::ui
