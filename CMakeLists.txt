cmake_minimum_required(VERSION 3.16)

# Set before project() so Apple platform selection picks the right SDK on first configure.
set(ZINC_IOS_SIMULATOR OFF CACHE BOOL "Build for iOS Simulator instead of iOS device")
if(APPLE AND ZINC_IOS_SIMULATOR)
    set(CMAKE_OSX_SYSROOT iphonesimulator CACHE STRING "Apple SDK sysroot" FORCE)
    if(NOT DEFINED CMAKE_OSX_ARCHITECTURES OR CMAKE_OSX_ARCHITECTURES STREQUAL "")
        set(CMAKE_OSX_ARCHITECTURES arm64 CACHE STRING "Apple architectures" FORCE)
    endif()
endif()

project(zinc VERSION 2.6.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_AUTOMOC ON)

# Options
option(ZINC_BUILD_DESKTOP "Build the Zinc desktop GUI application" ON)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
    option(ZINC_BUILD_DAEMON "Build the Linux headless daemon (zincd) and CLI (zincctl)" ON)
else()
    set(ZINC_BUILD_DAEMON OFF CACHE BOOL "Build the Linux headless daemon (zincd) and CLI (zincctl)" FORCE)
endif()
option(ZINC_BUILD_TESTS "Build unit tests" OFF)
option(ZINC_USE_SYSTEM_SODIUM "Use system libsodium" OFF)
option(ZINC_LTO "Enable link-time optimization (IPO) for Release builds" OFF)

if(NOT ZINC_BUILD_DESKTOP OR ANDROID OR IOS)
    set(ZINC_EXTENSIONS OFF CACHE BOOL "Desktop extensions: settings page and helper" FORCE)
else()
    option(ZINC_EXTENSIONS "Desktop extensions: settings page and helper" ON)
endif()

if(NOT ZINC_BUILD_DESKTOP OR ANDROID OR IOS)
    set(ZINC_MCP OFF CACHE BOOL "Build the Zinc MCP stdio server (zinc-mcp)" FORCE)
else()
    option(ZINC_MCP "Build the Zinc MCP stdio server (zinc-mcp)" OFF)
endif()

if(ZINC_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _zinc_ipo_supported OUTPUT _zinc_ipo_error)
    if(_zinc_ipo_supported)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL ON)
    else()
        message(WARNING "ZINC_LTO requested, but IPO is not supported: ${_zinc_ipo_error}")
    endif()
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    add_compile_options(
        $<$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>:-ffunction-sections>
        $<$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>:-fdata-sections>
    )
    if(APPLE)
        add_link_options(
            $<$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>:-Wl,-dead_strip>
        )
    else()
        add_link_options(
            $<$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>:-Wl,--gc-sections>
        )
    endif()
    if(MINGW)
        add_link_options(
            $<$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>:-Wl,-s>
        )
    endif()
endif()

# Large qmlcache translation units (e.g. Main_qml.cpp) exceed the default COFF
# section limit in MinGW debug builds ("file too big").
# With LTO (Release/MinSizeRel), MinGW's linker plugin cannot read IR objects in the big-obj
# format ("plugin needed to handle lto object"); those objects hold only LTO sections, so they
# never hit the limit. The code is assembled at link time instead, so big-obj goes there.
if(MINGW)
    if(ZINC_LTO AND _zinc_ipo_supported)
        add_compile_options($<$<NOT:$<CONFIG:Release,MinSizeRel>>:-Wa,-mbig-obj>)
        add_link_options($<$<CONFIG:Release,MinSizeRel>:-Wa,-mbig-obj>)
    else()
        add_compile_options(-Wa,-mbig-obj)
    endif()
endif()

# Find Qt packages
find_package(Qt6 REQUIRED COMPONENTS Core Sql Network)
if(ZINC_BUILD_DESKTOP)
    find_package(Qt6 REQUIRED COMPONENTS Quick QuickControls2 Svg LinguistTools)
    qt_standard_project_setup(REQUIRES 6.8
        I18N_SOURCE_LANGUAGE en
        I18N_TRANSLATED_LANGUAGES ja
    )
else()
    qt_standard_project_setup(REQUIRES 6.8)
endif()

# Remove -fno-limit-debug-info flag for Android builds (not supported by Android NDK Clang)
# This flag is added by Qt but causes issues with Android NDK's Clang compiler
if(ANDROID)
    # Remove from all CXX flag variables
    foreach(flag_var CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELEASE CMAKE_CXX_FLAGS_RELWITHDEBINFO CMAKE_CXX_FLAGS_MINSIZEREL)
        string(REPLACE "-fno-limit-debug-info" "" ${flag_var} "${${flag_var}}")
        string(REPLACE "  " " " ${flag_var} "${${flag_var}}")  # Clean up double spaces
        string(STRIP "${${flag_var}}" ${flag_var})
        set(${flag_var} "${${flag_var}}" CACHE STRING "" FORCE)
    endforeach()
endif()

# Find system dependencies (optional)
find_package(PkgConfig QUIET)

if(PkgConfig_FOUND AND NOT ANDROID)
    # libsodium for cryptography - optional for now
    if(ZINC_USE_SYSTEM_SODIUM)
        pkg_check_modules(SODIUM libsodium)
        if(SODIUM_FOUND)
            add_compile_definitions(ZINC_HAS_SODIUM)
        endif()
    endif()

    # Avahi for mDNS discovery (Linux desktop only)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        pkg_check_modules(AVAHI avahi-client)
        if(AVAHI_FOUND)
            add_compile_definitions(ZINC_HAS_AVAHI)
        endif()
    endif()
endif()

# Core library (pure business logic, no Qt dependencies where possible)
add_library(zinc_core STATIC
    src/core/result.hpp
    src/core/types.hpp
    src/core/types.cpp
    src/core/block_types.hpp
    src/core/block_types.cpp
    src/core/fractional_index.hpp
    src/core/fractional_index.cpp
    src/core/commands.hpp
    src/core/commands.cpp
    src/core/three_way_merge.hpp
    src/core/three_way_merge.cpp
    src/core/text_diff.hpp
    src/core/text_diff.cpp
    src/core/search.hpp
    src/core/search.cpp
)

target_include_directories(zinc_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_features(zinc_core PUBLIC cxx_std_20)

# Application service (docs/application-api.md): typed operations, dispatcher and JSON envelope.
# Pure over storage seams; depends on Qt Core only (never on QML, Scheme or DataStore).
add_library(zinc_application STATIC
    src/application/ApiError.hpp
    src/application/ApiError.cpp
    src/application/Limits.hpp
    src/application/Revision.hpp
    src/application/Revision.cpp
    src/application/Schema.hpp
    src/application/Schema.cpp
    src/application/WorkspaceStore.hpp
    src/application/DocumentAdapter.hpp
    src/application/ExecutionContext.hpp
    src/application/Operation.hpp
    src/application/Operation.cpp
    src/application/Operations.hpp
    src/application/Operations.cpp
    src/application/Envelope.hpp
    src/application/Envelope.cpp
    src/application/Dispatcher.hpp
    src/application/Dispatcher.cpp
    src/application/Authority.hpp
    src/application/Authority.cpp
    src/application/BlockHandle.hpp
    src/application/BlockHandle.cpp
    src/application/DocumentTransform.hpp
    src/application/DocumentTransform.cpp
    src/application/Frame.hpp
    src/application/Frame.cpp
    src/application/Endpoint.hpp
    src/application/Endpoint.cpp
)
target_include_directories(zinc_application PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(zinc_application PUBLIC cxx_std_20)
target_link_libraries(zinc_application PUBLIC zinc_core Qt6::Core)

# Crypto library (libsodium wrapper)
add_library(zinc_crypto STATIC
    src/crypto/keys.hpp
    src/crypto/keys.cpp
    src/crypto/encryption.hpp
    src/crypto/encryption.cpp
    src/crypto/noise_session.hpp
    src/crypto/noise_session.cpp
)

target_include_directories(zinc_crypto PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if(SODIUM_FOUND)
    target_include_directories(zinc_crypto PUBLIC ${SODIUM_INCLUDE_DIRS})
    target_link_libraries(zinc_crypto PUBLIC ${SODIUM_LIBRARIES})
endif()

target_link_libraries(zinc_crypto PUBLIC
    zinc_core
)

# Network library (discovery + sync)
add_library(zinc_network STATIC
    src/network/discovery.hpp
    src/network/discovery.cpp
    src/network/discovery_datagram.hpp
    src/network/discovery_datagram.cpp
    src/network/discovery_interfaces.hpp
    src/network/discovery_interfaces.cpp
    src/network/network_ports.hpp
    src/network/network_ports.cpp
    src/network/udp_discovery_backend.hpp
    src/network/udp_discovery_backend.cpp
    src/network/transport.hpp
    src/network/transport.cpp
    src/network/sync_trace.hpp
    src/network/sync_trace.cpp
    src/network/loopback_sync_transport.hpp
    src/network/loopback_sync_transport.cpp
    src/network/sync_manager.hpp
    src/network/sync_manager.cpp
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID AND AVAHI_FOUND)
    target_sources(zinc_network PRIVATE
        src/platform/linux/avahi_discovery.cpp
    )
    target_include_directories(zinc_network PRIVATE ${AVAHI_INCLUDE_DIRS})
    target_link_libraries(zinc_network PRIVATE ${AVAHI_LIBRARIES})
endif()

# Android: use UDP discovery backend by default (no Qt private headers / JNI glue).
# If NSD support is reintroduced, add it behind an explicit option.

target_include_directories(zinc_network PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(zinc_network PUBLIC
    zinc_core
    zinc_crypto
    Qt6::Network
)

target_compile_definitions(zinc_network PRIVATE
    ZINC_APP_VERSION="${PROJECT_VERSION}"
    ZINC_DB_SCHEMA_VERSION=16
)

# GitHub Flavored Markdown renderer (vendored cmark-gfm)
set(CMARK_LIB_FUZZER OFF CACHE BOOL "" FORCE)
set(CMARK_TESTS OFF CACHE BOOL "" FORCE)
set(CMARK_SHARED OFF CACHE BOOL "" FORCE)
set(CMARK_STATIC ON CACHE BOOL "" FORCE)
set(_ZINC_SAVED_CMAKE_POLICY_VERSION_MINIMUM ${CMAKE_POLICY_VERSION_MINIMUM})
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
set(_ZINC_SAVED_CMAKE_POLICY_DEFAULT_CMP0063 ${CMAKE_POLICY_DEFAULT_CMP0063})
set(CMAKE_POLICY_DEFAULT_CMP0063 NEW)
set(_ZINC_SAVED_CMAKE_MACOSX_BUNDLE ${CMAKE_MACOSX_BUNDLE})
set(CMAKE_MACOSX_BUNDLE OFF)
add_subdirectory(third_party/cmark-gfm EXCLUDE_FROM_ALL)
set(CMAKE_MACOSX_BUNDLE ${_ZINC_SAVED_CMAKE_MACOSX_BUNDLE})
unset(_ZINC_SAVED_CMAKE_MACOSX_BUNDLE)
set(CMAKE_POLICY_DEFAULT_CMP0063 ${_ZINC_SAVED_CMAKE_POLICY_DEFAULT_CMP0063})
unset(_ZINC_SAVED_CMAKE_POLICY_DEFAULT_CMP0063)
set(CMAKE_POLICY_VERSION_MINIMUM ${_ZINC_SAVED_CMAKE_POLICY_VERSION_MINIMUM})
unset(_ZINC_SAVED_CMAKE_POLICY_VERSION_MINIMUM)

if(ZINC_BUILD_DESKTOP OR ZINC_BUILD_DAEMON)
    # Headless storage, sync, Markdown, and application-API service library (Core/Sql/Network only).
    add_library(zinc_service STATIC
        src/ui/logging.hpp
        src/ui/logging.cpp
        src/ui/process_signals.hpp
        src/ui/process_signals.cpp
        src/ui/LocaleManager.hpp
        src/ui/LocaleManager.cpp
        src/ui/TextCollation.hpp
        src/ui/TextCollation.cpp
        src/ui/LocaleFormat.hpp
        src/ui/LocaleFormat.cpp
        src/ui/UserProfile.hpp
        src/ui/UserProfile.cpp
        src/ui/WorkspaceDirectory.hpp
        src/ui/WorkspaceDirectory.cpp
        src/ui/DataStore.hpp
        src/ui/DataStore.cpp
        src/ui/DataStoreHistory.cpp
        src/ui/DataStoreTrash.cpp
        src/ui/DataStoreJournal.cpp
        src/ui/DataStoreDocuments.cpp
        src/ui/Cmark.hpp
        src/ui/Cmark.cpp
        src/ui/MarkdownBlocks.hpp
        src/ui/MarkdownBlocks.cpp
        src/ui/SnapshotBuilder.hpp
        src/ui/SnapshotBuilder.cpp
        src/ui/PageSyncDelta.hpp
        src/ui/PageSyncDelta.cpp
        src/ui/TextDiff.hpp
        src/ui/TextDiff.cpp
        src/ui/TemplateMacros.hpp
        src/ui/TemplateMacros.cpp
        src/ui/Journal.hpp
        src/ui/Journal.cpp
        src/ui/DeviceIdentity.hpp
        src/ui/DeviceIdentity.cpp
        src/ui/controllers/sync_presence.hpp
        src/ui/controllers/sync_presence.cpp
        src/ui/controllers/SyncController.hpp
        src/ui/controllers/SyncController.cpp
        src/ui/controllers/SyncInboundCoordinator.hpp
        src/ui/controllers/SyncInboundCoordinator.cpp
        src/ui/controllers/SyncOutboundCoordinator.hpp
        src/ui/controllers/SyncOutboundCoordinator.cpp
        src/ui/controllers/SyncServicePolicy.hpp
        src/ui/controllers/SyncServicePolicy.cpp
        src/ui/controllers/DirectSharePayload.hpp
        src/ui/controllers/DirectSharePayload.cpp
        src/ui/controllers/ShareContactService.hpp
        src/ui/controllers/ShareContactService.cpp
        src/ui/application/MarkdownSplice.hpp
        src/ui/application/MarkdownSplice.cpp
        src/ui/application/DataStoreServices.hpp
        src/ui/application/DataStoreServices.cpp
        src/ui/application/LiveDocumentRegistry.hpp
        src/ui/application/LiveDocumentRegistry.cpp
        src/ui/application/LiveDocumentAdapter.hpp
        src/ui/application/LiveDocumentAdapter.cpp
        src/ui/application/OwnershipClaim.hpp
        src/ui/application/OwnershipClaim.cpp
        src/ui/application/ApiServer.hpp
        src/ui/application/ApiServer.cpp
        src/ui/application/ApiClient.hpp
        src/ui/application/ApiClient.cpp
        src/ui/application/ApiRouting.hpp
        src/ui/application/ApiRouting.cpp
        src/ui/application/ApiCommand.hpp
        src/ui/application/ApiCommand.cpp
        src/ui/application/ApplicationApiServiceHost.hpp
        src/ui/application/ApplicationApiServiceHost.cpp
        src/ui/application/ScriptApi.hpp
        src/ui/application/ScriptApi.cpp
        src/ui/application/LegacyRemote.hpp
        src/ui/application/LegacyRemote.cpp
        src/ui/cli/list_tree.hpp
        src/ui/cli/list_tree.cpp
        src/ui/cli/note.hpp
        src/ui/cli/note.cpp
        src/ui/cli/mutations.hpp
        src/ui/cli/mutations.cpp
    )

    set(ZINC_DEFAULT_PAGE_FILES
        src/assets/default_pages/My_Notebook/Getting_Started.md
        src/assets/default_pages/My_Notebook/Projects.md
        src/assets/default_pages/My_Notebook/Work_Project.md
        src/assets/default_pages/My_Notebook/Personal.md
        src/assets/default_pages/Templates/Template_Variables.md
        # One folder per language with the same file names (L5.1).
        src/assets/default_pages/ja/My_Notebook/Getting_Started.md
        src/assets/default_pages/ja/My_Notebook/Projects.md
        src/assets/default_pages/ja/My_Notebook/Work_Project.md
        src/assets/default_pages/ja/My_Notebook/Personal.md
        src/assets/default_pages/ja/Templates/Template_Variables.md
    )

    qt_add_resources(zinc_service zinc_default_pages
        PREFIX "/zinc"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/src/assets"
        FILES
            ${ZINC_DEFAULT_PAGE_FILES}
    )

    target_include_directories(zinc_service PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    target_include_directories(zinc_service PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cmark-gfm/src
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cmark-gfm/extensions
        ${CMAKE_CURRENT_BINARY_DIR}/third_party/cmark-gfm/src
    )

    target_link_libraries(zinc_service PUBLIC
        zinc_core
        zinc_application
        zinc_crypto
        zinc_network
        Qt6::Core
        Qt6::Sql
        Qt6::Network
    )
    target_link_libraries(zinc_service PRIVATE
        libcmark-gfm-extensions_static
        libcmark-gfm_static
    )

    target_compile_definitions(zinc_service PRIVATE
        ZINC_APP_VERSION="${PROJECT_VERSION}"
        ZINC_DB_SCHEMA_VERSION=16
    )
endif()

if(ZINC_BUILD_DESKTOP)
# UI library (Qt/QML bridge)
add_library(zinc_ui STATIC
    src/ui/qml_types.hpp
    src/ui/qml_types.cpp
    src/ui/UserProfileGui.hpp
    src/ui/UserProfileGui.cpp
    src/ui/TextAnalysis.hpp
    src/ui/TextAnalysis.cpp
    src/ui/AutoUpdater.hpp
    src/ui/AutoUpdater.cpp
    src/ui/UpdateInstall.hpp
    src/ui/UpdateInstall.cpp
    src/ui/application/ApplicationApiHost.hpp
    src/ui/application/ApplicationApiHost.cpp
    src/ui/application/EditorDocumentBridge.hpp
    src/ui/application/EditorDocumentBridge.cpp
    src/ui/FontUtils.hpp
    src/ui/FontUtils.cpp
    src/ui/PlatformInfo.hpp
    src/ui/PlatformInfo.cpp
    src/ui/ExtensionRegistry.hpp
    src/ui/ExtensionRegistry.cpp
    src/ui/ExtensionCommandController.hpp
    src/ui/ExtensionCommandController.cpp
    src/ui/SchemeReplController.hpp
    src/ui/SchemeReplController.cpp
    src/ui/ReplScriptFile.hpp
    src/ui/ReplScriptFile.cpp
    src/ui/ReplScriptMarkdown.hpp
    src/ui/ReplScriptMarkdown.cpp
    src/ui/ReplScriptStore.hpp
    src/ui/ReplScriptStore.cpp
    src/ui/Clipboard.hpp
    src/ui/Clipboard.cpp
    src/ui/ClipboardTable.hpp
    src/ui/ClipboardTable.cpp
    src/ui/AttachmentAsyncImageProvider.hpp
    src/ui/AttachmentAsyncImageProvider.cpp
    src/ui/WindowManager.hpp
    src/ui/WindowManager.cpp
    src/ui/SingleInstance.hpp
    src/ui/SingleInstance.cpp
    src/ui/InlineFormatting.hpp
    src/ui/InlineFormatting.cpp
    src/ui/InlineRichText.hpp
    src/ui/InlineRichText.cpp
    src/ui/SpellingUnderline.hpp
    src/ui/SpellingUnderline.cpp
    src/ui/SpellChecker.hpp
    src/ui/SpellChecker.cpp
    src/ui/InlineRichTextHighlighter.hpp
    src/ui/InlineRichTextHighlighter.cpp
    src/ui/CodeHighlighter.hpp
    src/ui/CodeHighlighter.cpp
    src/ui/CodeTokenizer.hpp
    src/ui/CodeTokenizer.cpp
    src/ui/models/BlockModel.hpp
    src/ui/models/BlockModel.cpp
    src/ui/models/PageTreeModel.hpp
    src/ui/models/PageTreeModel.cpp
    src/ui/models/VisibleRowsProxyModel.hpp
    src/ui/models/VisibleRowsProxyModel.cpp
    src/ui/models/SearchResultModel.hpp
    src/ui/models/SearchResultModel.cpp
    src/ui/graph/PageGraph.hpp
    src/ui/graph/PageGraph.cpp
    src/ui/graph/PageGraphController.hpp
    src/ui/graph/PageGraphController.cpp
    src/ui/controllers/EditorController.hpp
    src/ui/controllers/EditorController.cpp
    src/ui/controllers/DeveloperConsoleController.hpp
    src/ui/controllers/DeveloperConsoleController.cpp
    src/ui/controllers/LlmController.hpp
    src/ui/controllers/LlmController.cpp
    src/platform/android/android_utils.hpp
    src/platform/android/android_utils.cpp
)

# Desktop self-update helpers, extracted and run after Zinc exits (src/ui/AutoUpdater.cpp).
qt_add_resources(zinc_ui zinc_updater
    PREFIX "/zinc/updater"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/src/ui/updater"
    FILES src/ui/updater/apply_update.sh src/ui/updater/apply_update.ps1
)

qt_add_resources(zinc_ui zinc_licenses
    PREFIX "/zinc/licenses"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}"
    FILES license.txt LICENSES/GPL-3.0.txt
)

# Desktop spelling uses bundled Nuspell (backed by Qt6::Core by default; set ZINC_NUSPELL_USE_QT=OFF for ICU).
if(NOT ANDROID AND NOT IOS)
    add_subdirectory(third_party/nuspell)
    target_link_libraries(zinc_ui PRIVATE zinc_nuspell)
    target_compile_definitions(zinc_ui PRIVATE ZINC_DESKTOP_SPELLCHECK)
    qt_add_resources(zinc_ui zinc_dictionaries
        PREFIX "/zinc/dictionaries"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/src/assets/dictionaries"
        FILES src/assets/dictionaries/en_US.aff src/assets/dictionaries/en_US.dic
              src/assets/dictionaries/README_en_US.txt src/assets/dictionaries/license.txt
    )
endif()

target_include_directories(zinc_ui PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cmark-gfm/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cmark-gfm/extensions
    ${CMAKE_CURRENT_BINARY_DIR}/third_party/cmark-gfm/src
)
target_link_libraries(zinc_ui PRIVATE
    libcmark-gfm-extensions_static
    libcmark-gfm_static
)

target_include_directories(zinc_ui PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(zinc_ui PUBLIC
    zinc_service
    Qt6::Quick
    Qt6::QuickControls2
)

target_compile_definitions(zinc_ui PRIVATE
    ZINC_APP_VERSION="${PROJECT_VERSION}"
)


# Main executable
qt_add_executable(appzinc
    src/main.cpp
)

set_property(TARGET appzinc PROPERTY QT_ENABLE_QML_DEBUG FALSE)
target_compile_definitions(appzinc PRIVATE
    ZINC_APP_VERSION="${PROJECT_VERSION}"
    $<$<CONFIG:Debug>:QT_QML_DEBUG>
)
# qmlcachegen generates ~78% of appzinc object volume; optimize appzinc for size in Release
# while static C++ libraries retain default Release optimization (-O3).
target_compile_options(appzinc PRIVATE
    $<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:GNU,Clang,AppleClang>>:-Os>
)

if(WIN32)
    set(ZINC_WINDOWS_ICON_PNG "${CMAKE_CURRENT_SOURCE_DIR}/src/assets/icon.png")
    set(ZINC_WINDOWS_ICON_ICO "${CMAKE_CURRENT_BINARY_DIR}/zinc.ico")
    set(ZINC_WINDOWS_ICON_RC "${CMAKE_CURRENT_BINARY_DIR}/zinc_app_icon.rc")

    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/windows_app_icon.rc.in"
        "${ZINC_WINDOWS_ICON_RC}"
        @ONLY
    )

    add_custom_command(
        OUTPUT "${ZINC_WINDOWS_ICON_ICO}"
        COMMAND powershell -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/generate_windows_icon.ps1" -InputPng "${ZINC_WINDOWS_ICON_PNG}" -OutputIco "${ZINC_WINDOWS_ICON_ICO}"
        DEPENDS
            "${ZINC_WINDOWS_ICON_PNG}"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/generate_windows_icon.ps1"
        COMMENT "Generating Windows application icon"
        VERBATIM
    )

    target_sources(appzinc PRIVATE
        "${ZINC_WINDOWS_ICON_ICO}"
        "${ZINC_WINDOWS_ICON_RC}"
    )
endif()

set(ZINC_QML_FILES
    qml/Main.qml
    qml/WorkspacePreview.qml
    qml/sync/SyncPreferences.qml
    qml/sync/SnapshotBuilder.js
    qml/sync/ConflictQueue.js
    qml/sync/PairingLogic.js
    qml/editor/EditorPreferences.qml
    qml/llm/LlmPreferences.qml
    qml/llm/LlmRoutes.js
    qml/llm/ChatReasoning.js
    qml/preferences/GeneralPreferences.qml
    qml/preferences/ShortcutPreferences.qml
    qml/components/SpellCheckHighlighter.qml
    qml/components/SpellCheckMenu.qml
    qml/components/ExtensionsMenu.qml
    qml/components/ExtensionCommandNotice.qml
    qml/components/ExtensionToolbar.qml
    qml/components/ExtensionStatusBar.qml
    qml/components/ExtensionPanel.qml
    qml/components/ExtensionDialog.qml
    qml/components/ExtensionContextItems.qml
    qml/components/MarkdownEditor.qml
    qml/components/BlockEditor.qml
    qml/components/TableDesignatorsMenu.qml
    qml/components/DocumentIcon.qml
    qml/components/ChevronIcon.qml
    qml/components/UserAvatar.qml
    qml/components/LazyPopup.qml
    qml/components/PageHistoryView.qml
    qml/components/PageHistoryRetention.qml
    qml/components/PageHistoryMenu.qml
    qml/components/ScrollableTabStrip.qml
    qml/components/EditorTabCache.qml
    qml/components/PageLoadingIndicator.qml
    qml/components/BreadcrumbTrail.qml
    qml/components/InlineFormatBar.qml
    qml/components/InlinePagePickerPopup.qml
    qml/components/MouseHistoryButtons.qml
    qml/components/BlockEditorEnterLogic.js
    qml/components/ScrollMath.js
    qml/components/PagePaths.js
    qml/components/Placeholders.js
    qml/components/MobileBack.js
    qml/components/PageIconCatalog.js
	    qml/components/Block.qml
	    qml/components/SyncButtons.qml
	    qml/components/DeveloperConsolePane.qml
	    qml/components/DesktopSidebarActions.qml
	    qml/components/MobileSidebarActions.qml
	    qml/components/blocks/ParagraphBlock.qml
	    qml/components/blocks/BlockRenderStyle.js
	    qml/components/blocks/LinkInteraction.js
	    qml/components/blocks/ImeGuard.js
	    qml/components/blocks/ToggleContent.js
	    qml/components/blocks/InputTriggers.js
	    qml/components/blocks/ReplTranscript.js
	    qml/components/TextPosition.js
	    qml/components/blocks/LinkHoverToolTip.qml
	    qml/components/blocks/HeadingBlock.qml
	    qml/components/blocks/TodoBlock.qml
	    qml/components/blocks/ImageBlock.qml
	    qml/components/blocks/ColumnsBlock.qml
	    qml/components/blocks/TableFormula.js
	    qml/components/blocks/TableBlock.qml
	    qml/components/blocks/KanbanBlock.qml
	    qml/components/blocks/RecurringList.js
	    qml/components/blocks/RecurringListBlock.qml
	    qml/components/blocks/Calendar.js
	    qml/components/blocks/CalendarBlock.qml
	    qml/components/blocks/ChatBlock.qml
	    qml/components/blocks/CodeBlock.qml
	    qml/components/blocks/ReplBlock.qml
	    qml/components/blocks/ReplToolbarButton.qml
	    qml/components/blocks/ReplScriptPicker.qml
	    qml/components/blocks/CodeAssist.qml
	    qml/components/blocks/ReplOutputPane.qml
	    qml/components/blocks/QuoteBlock.qml
	    qml/components/blocks/DividerBlock.qml
	    qml/components/blocks/ToggleBlock.qml
	    qml/components/SlashMenu.qml
	    qml/components/DatePickerPopup.qml
	    qml/components/TimeSpinBox.qml
	    qml/components/PageIconSelectorPopup.qml
	    qml/components/PageGraphView.qml
	    qml/components/PageTree.qml
    qml/components/WorkspaceFilesPane.qml
	    qml/components/SearchDialog.qml
    qml/dialogs/PairingDialog.qml
    qml/dialogs/PeerRequestDialog.qml
    qml/dialogs/SharedUserPairingDialog.qml
    qml/dialogs/SettingsDialog.qml
    qml/dialogs/SettingsGeometry.js
    qml/dialogs/SettingsSearch.js
    qml/dialogs/settings/SettingsPage.qml
    qml/dialogs/settings/SettingsSection.qml
    qml/dialogs/settings/SettingsRow.qml
    qml/dialogs/settings/SettingsButton.qml
    qml/dialogs/settings/DeviceActionButton.qml
    qml/dialogs/settings/DeviceCard.qml
    qml/dialogs/settings/DeviceEmptyState.qml
    qml/dialogs/settings/SettingsComboBox.qml
    qml/dialogs/settings/SettingsCheckBox.qml
    qml/dialogs/settings/SettingsSwitch.qml
    qml/dialogs/settings/ThemedDialog.qml
    qml/dialogs/settings/GeneralSettingsPage.qml
    qml/dialogs/settings/PageTreeSettingsPage.qml
    qml/dialogs/settings/UserSettingsPage.qml
    qml/dialogs/settings/EditorSettingsPage.qml
    qml/dialogs/settings/KeyboardShortcutsSettingsPage.qml
    qml/dialogs/settings/LlmSettingsPage.qml
    qml/dialogs/settings/DevicesSettingsPage.qml
    qml/dialogs/settings/DataSettingsPage.qml
    qml/dialogs/settings/DeveloperSettingsPage.qml
    qml/dialogs/settings/AboutSettingsPage.qml
    qml/dialogs/settings/ExtensionsSettingsPage.qml
    qml/dialogs/PagePickerDialog.qml
    qml/dialogs/AboutDialog.qml
    qml/dialogs/ShortcutsDialog.qml
    qml/dialogs/SyncConflictDialog.qml
    qml/dialogs/CloseAppConfirmDialog.qml
    qml/dialogs/AutoUpdatePromptDialog.qml
    qml/dialogs/UpdateRestartDialog.qml
    qml/theme/Theme.qml
    qml/theme/ThemeManager.qml
    qml/theme/MaterialThemeSync.qml
)

# Mark ThemeManager as a singleton BEFORE qt_add_qml_module
set_source_files_properties(qml/theme/ThemeManager.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
set_source_files_properties(qml/sync/SyncPreferences.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
set_source_files_properties(qml/editor/EditorPreferences.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
set_source_files_properties(qml/llm/LlmPreferences.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
set_source_files_properties(qml/preferences/GeneralPreferences.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
set_source_files_properties(qml/preferences/ShortcutPreferences.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(appzinc
    URI zinc
    VERSION 1.0
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/appzinc_qml
    QML_FILES
        ${ZINC_QML_FILES}
    RESOURCES
        src/assets/icon.png
        src/assets/icon.svg
        src/assets/document.svg
        src/assets/chevron-up.svg
    SOURCES
        src/ui/qml_types.hpp
        src/ui/qml_types.cpp
)

# Translations: lupdate scans the app's QML and the C++ in zinc_ui, zinc_service and zinc_network (sync errors);
# the .qm files are embedded in zinc_ui under :/i18n so the app and the test runner share them.
# Refresh i18n/*.ts with `update_translations`; `release_translations` builds the .qm files.
qt_add_translations(
    TARGETS zinc_ui
    SOURCE_TARGETS appzinc zinc_ui zinc_service zinc_network
    TS_FILE_DIR i18n
    TS_FILE_BASE zinc
    RESOURCE_PREFIX /i18n
    LUPDATE_OPTIONS -no-obsolete -locations none
)

# L6.1: an accented, ~30% longer pseudo-locale (en_XA) for finding untranslated strings and
# truncated layouts. Development only: it shows up in the Language combo when embedded.
option(ZINC_PSEUDO_LOCALE "Embed the en_XA pseudo-locale (development builds only)" OFF)
if(ZINC_PSEUDO_LOCALE)
    find_program(ZINC_PERL_EXECUTABLE perl REQUIRED)
    set(ZINC_PSEUDO_DIR "${CMAKE_CURRENT_BINARY_DIR}/i18n_pseudo")
    set(ZINC_PSEUDO_QM "${ZINC_PSEUDO_DIR}/zinc_en_XA.qm")
    list(GET QT_I18N_TRANSLATED_LANGUAGES 0 _zinc_pseudo_source_lang)
    add_custom_command(
        OUTPUT "${ZINC_PSEUDO_QM}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${ZINC_PSEUDO_DIR}"
        COMMAND "${ZINC_PERL_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/pseudo_translate.pl"
            --sources "${CMAKE_CURRENT_SOURCE_DIR}/i18n/zinc_${_zinc_pseudo_source_lang}.ts"
            --plurals "${CMAKE_CURRENT_SOURCE_DIR}/i18n/zinc_en.ts"
            --language en_XA
            --output "${ZINC_PSEUDO_DIR}/zinc_en_XA.ts"
        COMMAND $<TARGET_FILE:Qt6::lrelease> -silent "${ZINC_PSEUDO_DIR}/zinc_en_XA.ts" -qm "${ZINC_PSEUDO_QM}"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/pseudo_translate.pl"
            "${CMAKE_CURRENT_SOURCE_DIR}/i18n/zinc_${_zinc_pseudo_source_lang}.ts"
            "${CMAKE_CURRENT_SOURCE_DIR}/i18n/zinc_en.ts"
        COMMENT "Generating the en_XA pseudo-locale"
        VERBATIM
    )
    qt_add_resources(zinc_ui zinc_pseudo_locale
        PREFIX "/i18n"
        BASE "${ZINC_PSEUDO_DIR}"
        FILES "${ZINC_PSEUDO_QM}"
    )
endif()

# Qt's own catalogs (standard buttons, Qt Quick dialogs) are embedded beside the app's, so
# no platform package needs a Qt translations folder (L5.3, L5.5). LocaleManager loads them
# from :/i18n/qt and falls back to QLibraryInfo::TranslationsPath.
set(ZINC_QT_TRANSLATIONS_DIR "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_TRANSLATIONS}")
file(GLOB _zinc_qt_qm_files "${ZINC_QT_TRANSLATIONS_DIR}/qtbase_*.qm")
if(QT_HOST_PATH AND NOT _zinc_qt_qm_files)
    # Android and iOS kits may ship without translations; the host kit's are the same files.
    set(ZINC_QT_TRANSLATIONS_DIR "${QT_HOST_PATH}/translations")
endif()
set(ZINC_QT_TRANSLATION_FILES)
foreach(_zinc_lang IN LISTS QT_I18N_TRANSLATED_LANGUAGES)
    foreach(_zinc_catalog IN ITEMS qtbase qtdeclarative)
        set(_zinc_qm "${ZINC_QT_TRANSLATIONS_DIR}/${_zinc_catalog}_${_zinc_lang}.qm")
        if(EXISTS "${_zinc_qm}")
            list(APPEND ZINC_QT_TRANSLATION_FILES "${_zinc_qm}")
        else()
            message(WARNING "Qt translation not found, standard Qt texts stay English: ${_zinc_qm}")
        endif()
    endforeach()
endforeach()
if(ZINC_QT_TRANSLATION_FILES)
    qt_add_resources(zinc_ui zinc_qt_translations
        PREFIX "/i18n/qt"
        BASE "${ZINC_QT_TRANSLATIONS_DIR}"
        FILES ${ZINC_QT_TRANSLATION_FILES}
    )
endif()

set_target_properties(appzinc PROPERTIES
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

if(NOT ANDROID)
    # Keep CMake target name `appzinc`, but name the desktop binary `zinc`.
    set_target_properties(appzinc PROPERTIES OUTPUT_NAME zinc)
    # Avoid clashing with generated QML directories like `${CMAKE_CURRENT_BINARY_DIR}/zinc/`.
    set_target_properties(appzinc PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/bin)
endif()

# Desktop extensions (plan/desktop-extensions.md, src/extensions/RUNTIME_FINDINGS.md).
# ZINC_EXTENSIONS adds Settings > Extensions and ships the zinc-extension-host helper with the
# app. Tests build the helper either way. Never built for Android or iOS.
if(NOT ANDROID AND NOT IOS AND (ZINC_EXTENSIONS OR ZINC_BUILD_TESTS))
    find_package(Qt6 REQUIRED COMPONENTS Qml)

    # Protocol, manifest validation and the app-side process runner (no script engine).
    add_library(zinc_extensions STATIC
        src/extensions/ExtensionProtocol.hpp
        src/extensions/ExtensionProtocol.cpp
        src/extensions/ExtensionRuntime.hpp
        src/extensions/ExtensionRuntime.cpp
        src/extensions/EditorAssist.hpp
        src/extensions/EditorAssist.cpp
        src/extensions/SchemeCatalogue.hpp
        src/extensions/SchemeCatalogue.cpp
        src/extensions/ReplProviders.hpp
        src/extensions/ReplProviders.cpp
        src/extensions/PackageTrust.hpp
        src/extensions/PackageTrust.cpp
        src/extensions/PackageInstall.hpp
        src/extensions/PackageInstall.cpp
        src/extensions/ExtensionManifest.hpp
        src/extensions/ExtensionManifest.cpp
        src/extensions/ExtensionScan.hpp
        src/extensions/ExtensionScan.cpp
        src/extensions/ExtensionHostClient.hpp
        src/extensions/ExtensionHostClient.cpp
        src/extensions/CommandRun.hpp
        src/extensions/CommandRun.cpp
        src/extensions/UiSchema.hpp
        src/extensions/UiSchema.cpp
        src/extensions/ReplProtocol.hpp
        src/extensions/ReplProtocol.cpp
        src/extensions/ProviderProtocol.hpp
        src/extensions/ProviderProtocol.cpp
        src/extensions/LanguageServiceProtocol.hpp
        src/extensions/LanguageServiceProtocol.cpp
        src/extensions/LanguageServices.hpp
        src/extensions/LanguageServices.cpp
        src/extensions/LanguageServiceHost.hpp
        src/extensions/LanguageServiceHost.cpp
        src/extensions/LanguageServiceManager.hpp
        src/extensions/LanguageServiceManager.cpp
        src/extensions/SchemeReplSession.hpp
        src/extensions/SchemeReplSession.cpp
        src/extensions/HostSandbox.hpp
        src/extensions/HostSandbox.cpp
        src/extensions/ProcessGroup.hpp
        src/extensions/ProcessGroup.cpp
        src/extensions/GambitInit.hpp
        src/extensions/GambitInit.cpp
    )
    target_link_libraries(zinc_extensions PUBLIC zinc_core Qt6::Core)
    # Static Scheme names for completion and hover (src/extensions/SchemeCatalogue.hpp). The Biwa
    # list is parsed from the runtime's own bootstrap so it cannot drift from the REPL's allowlist.
    set_source_files_properties(src/extensions/assist/scheme_signatures.txt
        PROPERTIES QT_RESOURCE_ALIAS scheme_signatures.txt)
    set_source_files_properties(src/extensions/assist/gambit_catalogue.txt
        PROPERTIES QT_RESOURCE_ALIAS gambit_catalogue.txt)
    set_source_files_properties(src/extensions/runtime/zinc_scheme_bootstrap.js
        PROPERTIES QT_RESOURCE_ALIAS zinc_scheme_bootstrap.js)
    qt_add_resources(zinc_extensions zinc_extensions_assist
        PREFIX "/zinc/assist"
        FILES
            src/extensions/assist/scheme_signatures.txt
            src/extensions/assist/gambit_catalogue.txt
            src/extensions/runtime/zinc_scheme_bootstrap.js
    )

    # Scheme runtime; linked only into the helper, never into the app.
    add_library(zinc_extensions_runtime STATIC
        src/extensions/SchemeRuntime.hpp
        src/extensions/SchemeRuntime.cpp
    )
    target_link_libraries(zinc_extensions_runtime PUBLIC zinc_extensions Qt6::Qml)
    set_source_files_properties(third_party/biwascheme/biwascheme-core.js
        PROPERTIES QT_RESOURCE_ALIAS biwascheme-core.js)
    set_source_files_properties(src/extensions/runtime/zinc_scheme_bootstrap.js
        PROPERTIES QT_RESOURCE_ALIAS zinc_scheme_bootstrap.js)
    set_source_files_properties(src/extensions/runtime/zinc_es_polyfills.js
        PROPERTIES QT_RESOURCE_ALIAS zinc_es_polyfills.js)
    qt_add_resources(zinc_extensions_runtime zinc_extensions_runtime_js
        PREFIX "/zinc/extensions"
        FILES
            src/extensions/runtime/zinc_es_polyfills.js
            third_party/biwascheme/biwascheme-core.js
            src/extensions/runtime/zinc_scheme_bootstrap.js
    )

    add_executable(zinc_extension_host src/extensions/host_main.cpp)
    target_link_libraries(zinc_extension_host PRIVATE zinc_extensions_runtime)
    set_target_properties(zinc_extension_host PROPERTIES OUTPUT_NAME zinc-extension-host)
    # Beside the app executable, where ExtensionHostClient::defaultHelperProgram() looks.
    if(APPLE)
        set_target_properties(zinc_extension_host PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "$<TARGET_BUNDLE_CONTENT_DIR:appzinc>/MacOS")
    else()
        set_target_properties(zinc_extension_host PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/bin)
    endif()

    if(ZINC_EXTENSIONS)
        target_link_libraries(zinc_ui PRIVATE zinc_extensions)
        target_compile_definitions(zinc_ui PRIVATE ZINC_HAS_EXTENSIONS)
        include(GNUInstallDirs)
        add_dependencies(appzinc zinc_extension_host)
        if(NOT APPLE)
            install(TARGETS zinc_extension_host RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
        endif()
    endif()
endif()

# Gambit Scheme runtime (ZINC_GAMBIT_HELPER, default ON on desktop): cmake/ZincGambit.cmake.
include(cmake/ZincGambit.cmake)

# Gambit-backed helper: the same host_main.cpp as zinc-extension-host linked against
# SchemeRuntimeGambit.cpp instead of the Biwa runtime. With ZINC_EXTENSIONS it is installed beside
# zinc together with the gambit/ library sources that `import` needs (staged next to it at build
# time: <bin>/gambit, macOS zinc.app/Contents/Resources/gambit). Never built for Android or iOS.
if(ZINC_GAMBIT_HELPER AND TARGET zinc_extensions)
    zinc_gambit_add_scheme(_zinc_gambit_runtime_c
        LINK_NAME zinc_gambit_runtime
        SOURCES "${CMAKE_SOURCE_DIR}/src/extensions/gambit/zinc_gambit_runtime.scm")
    add_library(zinc_extensions_runtime_gambit STATIC
        src/extensions/SchemeRuntime.hpp
        src/extensions/SchemeRuntimeGambit.cpp
        ${_zinc_gambit_runtime_c}
    )
    # The generated C is Gambit's, not ours: no project warning flags on it.
    set_source_files_properties(${_zinc_gambit_runtime_c} PROPERTIES
        LANGUAGE C COMPILE_FLAGS "-w -D___LIBRARY")
    target_compile_definitions(zinc_extensions_runtime_gambit PRIVATE
        ZINC_GAMBIT_RUNTIME_LINKER=___LNK_zinc__gambit__runtime__)
    target_compile_definitions(zinc_extensions_runtime_gambit PRIVATE
        ZINC_GAMBIT_DEFAULT_DIR="${ZINC_GAMBIT_INSTALL}")
    target_link_libraries(zinc_extensions_runtime_gambit PUBLIC zinc_extensions zinc_gambit)

    if(APPLE)
        set(ZINC_GAMBIT_STAGED_DIR "$<TARGET_BUNDLE_CONTENT_DIR:appzinc>/Resources/gambit")
        set(ZINC_GAMBIT_SHARED_DEST "$<TARGET_BUNDLE_CONTENT_DIR:appzinc>/Frameworks")
    else()
        set(ZINC_GAMBIT_STAGED_DIR "${CMAKE_CURRENT_BINARY_DIR}/bin/gambit")
        set(ZINC_GAMBIT_SHARED_DEST "${CMAKE_CURRENT_BINARY_DIR}/bin")
    endif()
    if(ZINC_GAMBIT_SHARED)
        zinc_gambit_stage_resources("${ZINC_GAMBIT_STAGED_DIR}" SHARED_LIB_DEST "${ZINC_GAMBIT_SHARED_DEST}")
    else()
        zinc_gambit_stage_resources("${ZINC_GAMBIT_STAGED_DIR}")
    endif()
    if(ZINC_EXTENSIONS AND TARGET zinc_ui)
        # The build tree's Gambit install: the fallback of ZINC_GAMBIT_DIR / ZINC_GAMBIT_GSI for
        # language services when no gambit/ folder sits beside the app (GambitDir.hpp).
        target_compile_definitions(zinc_ui PRIVATE ZINC_GAMBIT_BUILD_DIR="${ZINC_GAMBIT_INSTALL}")
    endif()

    add_executable(zinc_extension_host_gambit src/extensions/host_main.cpp)
    add_dependencies(zinc_extension_host_gambit zinc_gambit_resources)
    if(ZINC_EXTENSIONS)
        # Gambit REPL cells run it from beside zinc.
        add_dependencies(appzinc zinc_extension_host_gambit zinc_gambit_resources)
    endif()
    target_link_libraries(zinc_extension_host_gambit PRIVATE zinc_extensions_runtime_gambit)
    target_compile_definitions(zinc_extension_host_gambit PRIVATE ZINC_EXTENSION_HOST_GAMBIT=1)
    set_target_properties(zinc_extension_host_gambit PROPERTIES OUTPUT_NAME zinc-extension-host-gambit)
    if(ZINC_GAMBIT_SHARED)
        if(APPLE)
            set_target_properties(zinc_extension_host_gambit PROPERTIES
                BUILD_RPATH "@executable_path/../Frameworks"
                INSTALL_RPATH "@executable_path/../Frameworks")
        elseif(UNIX)
            set_target_properties(zinc_extension_host_gambit PROPERTIES
                BUILD_RPATH "\$ORIGIN:\$ORIGIN/../lib"
                INSTALL_RPATH "\$ORIGIN:\$ORIGIN/../lib")
        endif()
    endif()
    if(ZINC_EXTENSIONS AND NOT APPLE)
        include(GNUInstallDirs)
        install(TARGETS zinc_extension_host_gambit RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
        install(DIRECTORY "${ZINC_GAMBIT_STAGED_DIR}" DESTINATION ${CMAKE_INSTALL_BINDIR}
            USE_SOURCE_PERMISSIONS)  # keeps gambit/bin/gsi executable
        if(ZINC_GAMBIT_SHARED)
            install(FILES "${ZINC_GAMBIT_LIBRARY}" DESTINATION ${CMAKE_INSTALL_LIBDIR})
        endif()
    endif()
    if(APPLE)
        set_target_properties(zinc_extension_host_gambit PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "$<TARGET_BUNDLE_CONTENT_DIR:appzinc>/MacOS")
    else()
        set_target_properties(zinc_extension_host_gambit PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/bin)
    endif()
endif()

# FindICU only exposes MinGW import libraries, so copy the matching ICU runtime
# DLLs beside zinc.exe when building Nuspell against external ICU.
if(WIN32 AND NOT ANDROID AND NOT ZINC_NUSPELL_USE_QT)
    get_filename_component(ZINC_ICU_PREFIX "${ICU_INCLUDE_DIR}" DIRECTORY)
    file(STRINGS "${ICU_INCLUDE_DIR}/unicode/uvernum.h" _zinc_icu_major_line
        REGEX "^#define U_ICU_VERSION_MAJOR_NUM [0-9]+")
    string(REGEX MATCH "[0-9]+$" ZINC_ICU_VERSION_MAJOR "${_zinc_icu_major_line}")
    set(ZINC_ICU_RUNTIME_DLLS
        "${ZINC_ICU_PREFIX}/bin/icuuc${ZINC_ICU_VERSION_MAJOR}.dll"
        "${ZINC_ICU_PREFIX}/bin/icudt${ZINC_ICU_VERSION_MAJOR}.dll")
    foreach(_zinc_icu_dll IN LISTS ZINC_ICU_RUNTIME_DLLS)
        if(NOT EXISTS "${_zinc_icu_dll}")
            message(FATAL_ERROR "ICU runtime DLL not found: ${_zinc_icu_dll} (set ICU_ROOT to the ICU install prefix)")
        endif()
    endforeach()
    add_custom_command(TARGET appzinc POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ZINC_ICU_RUNTIME_DLLS} "$<TARGET_FILE_DIR:appzinc>"
        COMMENT "Copying ICU runtime DLLs beside zinc.exe"
        VERBATIM
    )
endif()

if(ANDROID)
    # MaterialThemeSync loads QtQuick.Controls.Material dynamically at runtime; ensure
    # androiddeployqt packages it even without a static QML import.
    find_package(Qt6 COMPONENTS QuickControls2Material QUIET)
    if(TARGET Qt6::QuickControls2Material)
        target_link_libraries(appzinc PRIVATE Qt6::QuickControls2Material)
    endif()
    set_property(TARGET appzinc PROPERTY QT_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_SOURCE_DIR}/android")
    set(ZINC_ANDROID_ABI "${CMAKE_ANDROID_ARCH_ABI}")
    if(NOT ZINC_ANDROID_ABI)
        set(ZINC_ANDROID_ABI "${ANDROID_ABI}")
    endif()
    set(ZINC_ANDROID_OPENSSL_ROOT
        "$ENV{ANDROID_SDK_ROOT}/android_openssl/ssl_3"
        CACHE PATH "Android OpenSSL root containing ABI subdirectories with libcrypto_3.so and libssl_3.so")
    if(NOT EXISTS "${ZINC_ANDROID_OPENSSL_ROOT}/${ZINC_ANDROID_ABI}/libcrypto_3.so")
        set(ZINC_ANDROID_OPENSSL_ROOT
            "/home/raleigh/Android/Sdk/android_openssl/ssl_3"
            CACHE PATH "Android OpenSSL root containing ABI subdirectories with libcrypto_3.so and libssl_3.so" FORCE)
    endif()
    if(EXISTS "${ZINC_ANDROID_OPENSSL_ROOT}/${ZINC_ANDROID_ABI}/libcrypto_3.so"
            AND EXISTS "${ZINC_ANDROID_OPENSSL_ROOT}/${ZINC_ANDROID_ABI}/libssl_3.so")
        set_property(TARGET appzinc APPEND PROPERTY QT_ANDROID_EXTRA_LIBS
            "${ZINC_ANDROID_OPENSSL_ROOT}/${ZINC_ANDROID_ABI}/libcrypto_3.so"
            "${ZINC_ANDROID_OPENSSL_ROOT}/${ZINC_ANDROID_ABI}/libssl_3.so")
    else()
        message(WARNING
            "Android OpenSSL libraries were not found under "
            "${ZINC_ANDROID_OPENSSL_ROOT}/${ZINC_ANDROID_ABI}; HTTPS requests may fail on device.")
    endif()
endif()

if(IOS)
    set(ZINC_IOS_APPICON_ASSETCATALOG
        "${CMAKE_CURRENT_SOURCE_DIR}/ios/AppIcon.xcassets"
    )
    set(ZINC_IOS_LAUNCHSCREEN_STORYBOARD
        "${CMAKE_CURRENT_SOURCE_DIR}/ios/LaunchScreen.storyboard"
    )
    set(ZINC_IOS_LAUNCHSCREEN_ICON
        "${CMAKE_CURRENT_SOURCE_DIR}/ios/launch-icon.png"
    )
    target_sources(appzinc PRIVATE
        ${ZINC_IOS_APPICON_ASSETCATALOG}
        ${ZINC_IOS_LAUNCHSCREEN_STORYBOARD}
        ${ZINC_IOS_LAUNCHSCREEN_ICON}
    )
    set(_zinc_ios_scope_args)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.18")
        set(_zinc_ios_scope_args TARGET_DIRECTORY appzinc)
    endif()
    set_source_files_properties(
        ${ZINC_IOS_APPICON_ASSETCATALOG}
        ${ZINC_IOS_LAUNCHSCREEN_ICON}
        ${_zinc_ios_scope_args}
        PROPERTIES MACOSX_PACKAGE_LOCATION Resources
    )
    unset(_zinc_ios_scope_args)
    set_target_properties(appzinc PROPERTIES
        XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME AppIcon
        XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_INCLUDE_ALL_APPICON_ASSETS YES
        XCODE_ATTRIBUTE_INFOPLIST_KEY_UILaunchStoryboardName LaunchScreen
        # Qt's default template plus NSLocalNetworkUsageDescription for the local network prompt.
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/ios/Info.plist.in"
    )
    # UDP device discovery needs Apple's multicast entitlement, which Apple has approved for the
    # com.zincnotes.zinc App ID. Turn it off to sign with a team or App ID that lacks it.
    option(ZINC_IOS_MULTICAST_ENTITLEMENT
        "Sign the iOS app with com.apple.developer.networking.multicast (needs Apple approval)" ON)
    if(ZINC_IOS_MULTICAST_ENTITLEMENT)
        set_target_properties(appzinc PROPERTIES
            XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS
                "${CMAKE_CURRENT_SOURCE_DIR}/ios/zinc-multicast.entitlements"
        )
    else()
        message(STATUS "iOS multicast entitlement off: device discovery will not work on iOS devices. "
            "Re-configure with -DZINC_IOS_MULTICAST_ENTITLEMENT=ON to enable it.")
    endif()
endif()

if(APPLE)
    # Shared by iOS and macOS, and matches the Android package. Entitlements are enabled per
    # App ID, and the App Store treats a new bundle ID as a different app, so keep this fixed.
    set(ZINC_APPLE_BUNDLE_ID com.zincnotes.zinc CACHE STRING "iOS and macOS bundle identifier (App ID)")
    set_target_properties(appzinc PROPERTIES
        MACOSX_BUNDLE_GUI_IDENTIFIER "${ZINC_APPLE_BUNDLE_ID}"
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${ZINC_APPLE_BUNDLE_ID}"
    )
    # One <lang>.lproj per UI language, so iOS and macOS list the app's languages in per-app
    # language settings; Resources/ is the bundle root on iOS (L5.4).
    set(ZINC_APPLE_LANGUAGES ${QT_I18N_SOURCE_LANGUAGE} ${QT_I18N_TRANSLATED_LANGUAGES})
    foreach(_zinc_lang IN LISTS ZINC_APPLE_LANGUAGES)
        set(_zinc_strings "${CMAKE_CURRENT_SOURCE_DIR}/install/apple/${_zinc_lang}.lproj/InfoPlist.strings")
        target_sources(appzinc PRIVATE "${_zinc_strings}")
        # Xcode keeps a resource's <lang>.lproj folder itself; adding it here nests it twice.
        if(CMAKE_GENERATOR STREQUAL "Xcode")
            set(_zinc_strings_location "Resources")
        else()
            set(_zinc_strings_location "Resources/${_zinc_lang}.lproj")
        endif()
        set_source_files_properties("${_zinc_strings}"
            PROPERTIES MACOSX_PACKAGE_LOCATION "${_zinc_strings_location}")
    endforeach()
    add_custom_command(TARGET appzinc POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            "-DZINC_INFO_PLIST=$<TARGET_BUNDLE_CONTENT_DIR:appzinc>/Info.plist"
            "-DZINC_LANGUAGES=${ZINC_APPLE_LANGUAGES}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/set_bundle_localizations.cmake"
        COMMENT "Writing CFBundleLocalizations"
        VERBATIM
    )
endif()

  if(IOS AND ZINC_IOS_SIMULATOR)
      qt_import_plugins(appzinc
          EXCLUDE
              Qt6::QDebugMessageServiceFactoryPlugin_init
              Qt6::QLocalClientConnectionFactoryPlugin_init
              Qt6::QQmlDebugServerFactoryPlugin_init
              Qt6::QQmlDebuggerServiceFactoryPlugin_init
              Qt6::QQmlInspectorServiceFactoryPlugin_init
              Qt6::QQmlNativeDebugConnectorFactoryPlugin_init
              Qt6::QQmlNativeDebugServiceFactoryPlugin_init
              Qt6::QQmlPreviewServiceFactoryPlugin_init
              Qt6::QQmlProfilerServiceFactoryPlugin_init
              Qt6::QQuick3DProfilerAdapterFactoryPlugin_init
              Qt6::QQuickProfilerAdapterFactoryPlugin_init
              Qt6::QTcpServerConnectionFactoryPlugin_init
      )
  endif()

target_link_libraries(appzinc PRIVATE
    zinc_ui
    zinc_network
    zinc_crypto
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::Sql
    Qt6::Svg
)
# QR support is deprecated and no longer built. On iOS with static Qt, keep multimedia
# plugins out of the import set to avoid unnecessary FFmpeg link failures.
if(IOS)
    qt_import_plugins(appzinc
        EXCLUDE Qt6::quickmultimedia Qt6::QFFmpegMediaPlugin Qt6::QDarwinMediaPlugin
    )
endif()

include(GNUInstallDirs)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
    set(ZINC_LINUX_APP_ID "io.github.illgenr.zinc")
    set(ZINC_LINUX_DESKTOP_FILE "${CMAKE_CURRENT_BINARY_DIR}/dist/${ZINC_LINUX_APP_ID}.desktop")
    set(ZINC_LINUX_METAINFO_FILE "${CMAKE_CURRENT_BINARY_DIR}/dist/${ZINC_LINUX_APP_ID}.metainfo.xml")

    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/install/linux/zinc.desktop.in"
        "${ZINC_LINUX_DESKTOP_FILE}"
        @ONLY
    )
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/install/linux/zinc.metainfo.xml.in"
        "${ZINC_LINUX_METAINFO_FILE}"
        @ONLY
    )
endif()

install(TARGETS appzinc
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
    install(FILES "${ZINC_LINUX_DESKTOP_FILE}"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/applications"
    )
    install(FILES "${ZINC_LINUX_METAINFO_FILE}"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/metainfo"
    )
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/src/assets/icon.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/512x512/apps"
        RENAME "zinc.png"
    )
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/src/assets/icon.svg"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
        RENAME "zinc.svg"
    )

    find_program(DESKTOP_FILE_VALIDATE_EXECUTABLE desktop-file-validate)
    find_program(APPSTREAMCLI_EXECUTABLE appstreamcli)

    if(DESKTOP_FILE_VALIDATE_EXECUTABLE AND APPSTREAMCLI_EXECUTABLE)
        add_custom_target(zinc_linux_metadata_check
            COMMAND "${DESKTOP_FILE_VALIDATE_EXECUTABLE}" "${ZINC_LINUX_DESKTOP_FILE}"
            COMMAND "${APPSTREAMCLI_EXECUTABLE}" validate --no-net "${ZINC_LINUX_METAINFO_FILE}"
            COMMAND ${CMAKE_COMMAND}
                "-DZINC_DESKTOP_FILE=${ZINC_LINUX_DESKTOP_FILE}"
                "-DZINC_METAINFO_FILE=${ZINC_LINUX_METAINFO_FILE}"
                "-DZINC_LANGUAGES=${QT_I18N_TRANSLATED_LANGUAGES}"
                -P "${CMAKE_SOURCE_DIR}/cmake/check_linux_metadata_i18n.cmake"
            DEPENDS appzinc
            COMMENT "Validating Linux desktop metadata"
            VERBATIM
        )
    endif()
endif()
endif() # ZINC_BUILD_DESKTOP

if(ZINC_BUILD_DAEMON)
    add_library(zinc_daemon_lib STATIC
        src/daemon/AutoExportRule.hpp
        src/daemon/AutoExportRule.cpp
        src/daemon/AutoExportManager.hpp
        src/daemon/AutoExportManager.cpp
        src/daemon/DaemonConfig.hpp
        src/daemon/DaemonConfig.cpp
        src/daemon/SignalWatcher.hpp
        src/daemon/SignalWatcher.cpp
        src/daemon/DaemonControlProtocol.hpp
        src/daemon/DaemonControlProtocol.cpp
        src/daemon/DaemonControlServer.hpp
        src/daemon/DaemonControlServer.cpp
        src/daemon/DaemonControlClient.hpp
        src/daemon/DaemonControlClient.cpp
        src/daemon/DaemonApplication.hpp
        src/daemon/DaemonApplication.cpp
    )
    target_link_libraries(zinc_daemon_lib PUBLIC zinc_service)
    target_compile_definitions(zinc_daemon_lib PRIVATE
        ZINC_APP_VERSION="${PROJECT_VERSION}"
    )

    add_executable(zincd
        src/daemon/zincd_main.cpp
    )
    target_link_libraries(zincd PRIVATE zinc_daemon_lib)
    set_target_properties(zincd PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/bin
    )

    add_executable(zincctl
        src/daemon/zincctl_main.cpp
    )
    target_link_libraries(zincctl PRIVATE zinc_daemon_lib)
    set_target_properties(zincctl PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/bin
    )

    include(GNUInstallDirs)
    set(ZINC_SYSTEMD_UNIT_DIR "lib/systemd/system"
        CACHE PATH "Install directory for systemd system unit files")
    set(ZINC_SYSTEMD_USER_UNIT_DIR "lib/systemd/user"
        CACHE PATH "Install directory for systemd user unit files")

    install(TARGETS zincd zincctl
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
    install(FILES install/linux/systemd/zincd@.service
        DESTINATION "${ZINC_SYSTEMD_UNIT_DIR}"
    )
    install(FILES install/linux/systemd/zincd.service
        DESTINATION "${ZINC_SYSTEMD_USER_UNIT_DIR}"
    )
    install(FILES install/linux/systemd/zincd-user@.service
        DESTINATION "${ZINC_SYSTEMD_USER_UNIT_DIR}"
    )
    install(FILES install/linux/systemd/zinc.sysusers.conf
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/sysusers.d"
        RENAME "zinc.conf"
    )
    install(FILES install/linux/systemd/zinc.tmpfiles.conf
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/tmpfiles.d"
        RENAME "zinc.conf"
    )
    install(FILES install/linux/systemd/zincd.ini.example
        DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/zincd"
    )
endif()

# Zinc MCP stdio server (plan/zinc-mcp.md).
# Pure C++20 + Qt Core over `zinc api`, independent of ZINC_EXTENSIONS and ZINC_GAMBIT_HELPER.
if(NOT ANDROID AND NOT IOS AND ZINC_BUILD_DESKTOP AND (ZINC_MCP OR ZINC_BUILD_TESTS))
    add_library(zinc_mcp_lib STATIC
        src/mcp/LaunchConfig.hpp
        src/mcp/LaunchConfig.cpp
        src/mcp/McpProtocol.hpp
        src/mcp/McpProtocol.cpp
        src/mcp/ToolCatalog.hpp
        src/mcp/ToolCatalog.cpp
        src/mcp/BackendInterface.hpp
        src/mcp/ZincBackend.hpp
        src/mcp/ZincBackend.cpp
        src/mcp/McpServer.hpp
        src/mcp/McpServer.cpp
        src/mcp/StdioTransport.hpp
        src/mcp/StdioTransport.cpp
        src/mcp/SignalWatcher.hpp
        src/mcp/SignalWatcher.cpp
    )
    target_include_directories(zinc_mcp_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_features(zinc_mcp_lib PUBLIC cxx_std_20)
    target_link_libraries(zinc_mcp_lib PUBLIC Qt6::Core)
    target_compile_definitions(zinc_mcp_lib PRIVATE
        ZINC_APP_VERSION="${PROJECT_VERSION}"
    )

    add_executable(zinc-mcp
        src/mcp/main.cpp
    )
    target_link_libraries(zinc-mcp PRIVATE zinc_mcp_lib)
    target_compile_definitions(zinc-mcp PRIVATE
        ZINC_APP_VERSION="${PROJECT_VERSION}"
    )
    set_target_properties(zinc-mcp PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/bin
        WIN32_EXECUTABLE FALSE
        MACOSX_BUNDLE FALSE
    )

    if(ZINC_MCP)
        include(GNUInstallDirs)
        install(TARGETS zinc-mcp
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
            COMPONENT mcp
        )
    endif()
endif()

# Hide internal symbols in static archives so Release builds can dead-strip unused code/typeinfo.
foreach(_zinc_static_target IN ITEMS
        zinc_core
        zinc_application
        zinc_crypto
        zinc_network
        zinc_service
        zinc_ui
        zinc_daemon_lib
        zinc_mcp_lib
        zinc_extensions
        zinc_extensions_runtime
        zinc_extensions_runtime_gambit
        zinc_nuspell
        libcmark-gfm_static
        libcmark-gfm-extensions_static)
    if(TARGET ${_zinc_static_target})
        set_target_properties(${_zinc_static_target} PROPERTIES
            C_VISIBILITY_PRESET hidden
            CXX_VISIBILITY_PRESET hidden
            VISIBILITY_INLINES_HIDDEN ON)
    endif()
endforeach()

if(DEFINED QT_I18N_SOURCE_LANGUAGE AND DEFINED QT_I18N_TRANSLATED_LANGUAGES)
    set(_zinc_check_i18n_languages "${QT_I18N_SOURCE_LANGUAGE};${QT_I18N_TRANSLATED_LANGUAGES}")
else()
    set(_zinc_check_i18n_languages "en;ja")
endif()

add_custom_target(zinc_apple_localizations_check
    COMMAND ${CMAKE_COMMAND} -DZINC_SOURCE_DIR=${CMAKE_SOURCE_DIR}
        "-DZINC_LANGUAGES=${_zinc_check_i18n_languages}"
        -P ${CMAKE_SOURCE_DIR}/cmake/check_apple_localizations.cmake
    COMMENT "Checking iOS/macOS bundle localizations"
    VERBATIM
)

add_custom_target(zinc_android_icon_check
    COMMAND ${CMAKE_COMMAND} -DZINC_SOURCE_DIR=${CMAKE_SOURCE_DIR} -P ${CMAKE_SOURCE_DIR}/cmake/check_android_icons.cmake
    COMMENT "Checking Android launcher icons"
    VERBATIM
)

add_custom_target(zinc_android_locales_check
    COMMAND ${CMAKE_COMMAND} -DZINC_SOURCE_DIR=${CMAKE_SOURCE_DIR}
        "-DZINC_LANGUAGES=${_zinc_check_i18n_languages}"
        -P ${CMAKE_SOURCE_DIR}/cmake/check_android_locales.cmake
    COMMENT "Checking Android per-app languages"
    VERBATIM
)

add_custom_target(zinc_ios_launchscreen_check
    COMMAND ${CMAKE_COMMAND} -DZINC_SOURCE_DIR=${CMAKE_SOURCE_DIR} -P ${CMAKE_SOURCE_DIR}/cmake/check_ios_launchscreen.cmake
    COMMENT "Checking iOS launch screen icon wiring"
    VERBATIM
)

add_custom_target(zinc_ios_local_network_check
    COMMAND ${CMAKE_COMMAND} -DZINC_SOURCE_DIR=${CMAKE_SOURCE_DIR}
        "-DZINC_LANGUAGES=${_zinc_check_i18n_languages}"
        -P ${CMAKE_SOURCE_DIR}/cmake/check_ios_local_network.cmake
    COMMENT "Checking iOS local network permission wiring"
    VERBATIM
)

add_custom_target(zinc_windows_icon_check
    COMMAND ${CMAKE_COMMAND} -DZINC_SOURCE_DIR=${CMAKE_SOURCE_DIR} -P ${CMAKE_SOURCE_DIR}/cmake/check_windows_icon.cmake
    COMMENT "Checking Windows executable icon wiring"
    VERBATIM
)

add_custom_target(zinc_macos_codesign_check
    COMMAND ${CMAKE_COMMAND} -DZINC_SOURCE_DIR=${CMAKE_SOURCE_DIR} -P ${CMAKE_SOURCE_DIR}/cmake/check_macos_codesign.cmake
    COMMENT "Checking macOS release signing wiring"
    VERBATIM
)

if(NOT IOS AND NOT ANDROID)
    add_executable(zinc_sync_connect_endpoint_check
        tools/sync_connect_endpoint_check.cpp
    )
    target_link_libraries(zinc_sync_connect_endpoint_check PRIVATE
        zinc_network
        Qt6::Core
    )

    add_custom_target(zinc_sync_connect_endpoint_check_run
        COMMAND $<TARGET_FILE:zinc_sync_connect_endpoint_check>
        COMMENT "Checking SyncManager connectToEndpoint does not cancel in-progress connects"
        VERBATIM
    )

    add_executable(zinc_sync_hello_check
        tools/sync_hello_check.cpp
    )
    target_link_libraries(zinc_sync_hello_check PRIVATE
        zinc_network
        Qt6::Core
    )

    add_custom_target(zinc_sync_hello_check_run
        COMMAND $<TARGET_FILE:zinc_sync_hello_check>
        COMMENT "Checking SyncManager Hello/rekey handshake"
        VERBATIM
    )
endif()

# Testing
if(ZINC_BUILD_TESTS)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    enable_testing()
    
    # Fetch Catch2
    include(FetchContent)
    FetchContent_Declare(
        Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.5.2
    )
    FetchContent_MakeAvailable(Catch2)
    
    # Fetch rapidcheck for property-based testing
	    FetchContent_Declare(
	        rapidcheck
	        GIT_REPOSITORY https://github.com/emil-e/rapidcheck.git
	        GIT_TAG master
	    )
	    FetchContent_MakeAvailable(rapidcheck)

        # rapidcheck's headers are missing an explicit <cstdint> include on some toolchains,
        # which breaks builds when uint8_t is not otherwise pulled in.
        # Patch the fetched source in-place to keep the build reproducible.
        set(_rapidcheck_maybe_h "${rapidcheck_SOURCE_DIR}/include/rapidcheck/Maybe.h")
        if(EXISTS "${_rapidcheck_maybe_h}")
            file(READ "${_rapidcheck_maybe_h}" _rapidcheck_maybe_contents)
            if(NOT _rapidcheck_maybe_contents MATCHES "#include <cstdint>")
                string(REPLACE
                    "#include \"rapidcheck/Nothing.h\"\n"
                    "#include \"rapidcheck/Nothing.h\"\n#include <cstdint>\n"
                    _rapidcheck_maybe_contents
                    "${_rapidcheck_maybe_contents}")
                file(WRITE "${_rapidcheck_maybe_h}" "${_rapidcheck_maybe_contents}")
            endif()
        endif()
	    
	    # Unit tests
	    add_executable(zinc_tests
	        tests/unit/test_main.cpp
        tests/unit/test_result.cpp
        tests/unit/test_block_types.cpp
        tests/unit/test_fractional_index.cpp
        tests/unit/test_commands.cpp
        tests/unit/test_three_way_merge.cpp
        tests/unit/test_text_diff.cpp
    )
    
    target_link_libraries(zinc_tests PRIVATE
        zinc_core
            Catch2::Catch2WithMain
    )
    
    target_include_directories(zinc_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    
    # Property-based tests
    add_executable(zinc_property_tests
        tests/property/prop_main.cpp
        tests/property/prop_fractional_index.cpp
        tests/property/prop_block_types.cpp
    )
    
    target_link_libraries(zinc_property_tests PRIVATE
        zinc_core
            rapidcheck
        Catch2::Catch2WithMain
    )
    
    target_include_directories(zinc_property_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    
    # Integration tests
    add_executable(zinc_integration_tests
        tests/integration/test_main.cpp
        tests/integration/test_discovery_datagram.cpp
    )
    
    target_link_libraries(zinc_integration_tests PRIVATE
        zinc_core
            zinc_network
        Catch2::Catch2WithMain
    )
    
    target_include_directories(zinc_integration_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )

    if(ZINC_BUILD_DAEMON)
        add_executable(zinc_daemon_tests
            tests/daemon/test_main.cpp
            tests/daemon/test_daemon_auto_export.cpp
            tests/daemon/test_daemon_config.cpp
            tests/daemon/test_daemon_endpoint_ownership.cpp
            tests/daemon/test_daemon_process.cpp
            tests/daemon/test_daemon_sync.cpp
            tests/daemon/test_daemon_share.cpp
        )
        target_link_libraries(zinc_daemon_tests PRIVATE
            zinc_daemon_lib
            Qt6::Test
            Catch2::Catch2
        )
        target_include_directories(zinc_daemon_tests PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
        )
        add_dependencies(zinc_daemon_tests zincd zincctl)
        target_compile_definitions(zinc_daemon_tests PRIVATE
            ZINCD_BINARY_PATH="$<TARGET_FILE:zincd>"
            ZINCCTL_BINARY_PATH="$<TARGET_FILE:zincctl>"
            ZINC_APP_VERSION="${PROJECT_VERSION}"
            ZINC_DAEMON_EXAMPLE_INI="${CMAKE_CURRENT_SOURCE_DIR}/install/linux/systemd/zincd.ini.example"
        )
    endif()

    if(ZINC_BUILD_DESKTOP)
    add_executable(zinc_sync_scenario_runner
        tools/sync_scenario_runner.cpp
    )

    target_link_libraries(zinc_sync_scenario_runner PRIVATE
        zinc_ui
        Qt6::Core
        Qt6::Sql
        Qt6::Network
    )

    target_include_directories(zinc_sync_scenario_runner PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )

			    add_executable(zinc_qml_tests
			        tests/qml/test_main.cpp
			        tests/qml/test_cli_list_tree.cpp
			        tests/qml/test_cli_note.cpp
			        tests/qml/test_cli_mutations.cpp
			        tests/qml/test_cli_process.cpp
			        tests/qml/test_application_api.cpp
			        tests/qml/test_application_live.cpp
			        tests/qml/test_api_ipc.cpp
			        tests/qml/test_datastore_sync.cpp
                    tests/qml/test_datastore_workspace.cpp
                    tests/qml/test_attachment_workspace.cpp
                    tests/qml/test_workspace_directory.cpp
                    tests/qml/test_datastore_lifetime.cpp
                    tests/qml/test_page_history.cpp
                    tests/qml/test_page_trash.cpp
                    tests/qml/test_page_tree_trash_qml.cpp
			        tests/qml/test_datastore_notebooks.cpp
			        tests/qml/test_datastore_default_pages_content.cpp
			        tests/qml/test_datastore_export.cpp
			        tests/qml/test_datastore_import.cpp
                    tests/qml/test_datastore_file_drop_import.cpp
			        tests/qml/test_export_folder_settings.cpp
                    tests/qml/test_settings_dialog_path_pickings_qml.cpp
                    tests/qml/test_settings_dialog_endpoint_edit_qml.cpp
                    tests/qml/test_settings_dialog_geometry_qml.cpp
                    tests/qml/test_extensions_settings_qml.cpp
                    tests/qml/test_scheme_repl_qml.cpp
                    tests/qml/test_repl_script_file.cpp
                    tests/qml/test_repl_script_store.cpp
                    tests/qml/test_repl_assist_qml.cpp
                    tests/qml/test_language_service_qml.cpp
                    tests/qml/test_extension_commands_qml.cpp
                    tests/qml/test_extension_ui_qml.cpp
                    tests/qml/test_settings_dialog_dark_theme_qml.cpp
                    tests/qml/test_settings_combo_box_theme_qml.cpp
                    tests/qml/test_settings_check_box_theme_qml.cpp
                    tests/qml/test_date_picker_popup_qml.cpp
                    tests/qml/test_dialogs_dark_theme_qml.cpp
                    tests/qml/test_settings_dialog_device_name_qml.cpp
                    tests/qml/test_user_settings_qml.cpp
                    tests/qml/test_share_menus_qml.cpp
                    tests/qml/test_shared_user_pairing_dialog_qml.cpp
                    tests/qml/test_devices_settings_connect_feedback_qml.cpp
                    tests/qml/test_devices_settings_layout_qml.cpp
                    tests/qml/test_settings_row_layout_qml.cpp
                    tests/qml/test_settings_search_qml.cpp
			        tests/qml/test_attachments_disk_storage.cpp
			        tests/qml/test_block_editor_cursor_visibility_qml.cpp
                    tests/qml/test_block_editor_remote_refresh_focus_qml.cpp
                    tests/qml/test_live_document_seam_qml.cpp
                    tests/qml/test_script_api_qml.cpp
                    tests/qml/test_milestone5_api.cpp
                    tests/qml/test_mcp_gui_integration.cpp
			        tests/qml/test_block_editor_enter_logic_qml.cpp
                    tests/qml/test_sync_conflict_queue_qml.cpp
                    tests/qml/test_pairing_logic_qml.cpp
                    tests/qml/test_peer_request_dialog_qml.cpp
                    tests/qml/test_text_position_qml.cpp
                    tests/qml/test_block_editor_slash_commands_qml.cpp
                    tests/qml/test_block_editor_backspace_delete_empty_block_qml.cpp
                    tests/qml/test_block_editor_home_end_shortcuts_qml.cpp
                    tests/qml/test_block_editor_todo_checkbox_keyboard_qml.cpp
                    tests/qml/test_block_editor_ime_composition_qml.cpp
                    tests/qml/test_block_editor_mobile_margin_dismiss_qml.cpp
                    tests/qml/test_block_editor_multi_block_context_menu_qml.cpp
                    tests/qml/test_block_editor_load_trace_qml.cpp
                    tests/qml/test_block_editor_sync_loading_qml.cpp
			        tests/qml/test_paragraph_block_destroy_qml.cpp
			        tests/qml/test_block_model.cpp
		        tests/qml/test_block_model_undo.cpp
                    tests/qml/test_page_tree_model.cpp
                    tests/qml/test_visible_rows_proxy_model.cpp
                    tests/qml/test_block_lazy_controls_qml.cpp
                    tests/qml/test_template_macros.cpp
                    tests/qml/test_journal.cpp
                    tests/qml/test_datastore_journal.cpp
                    tests/qml/test_page_graph.cpp
			        tests/qml/test_markdown_blocks.cpp
			        tests/qml/test_toggle_block_body_qml.cpp
                    tests/qml/test_snapshot_builder.cpp
			        tests/qml/test_inline_formatting.cpp
			        tests/qml/test_inline_rich_text.cpp
                tests/qml/test_spellcheck.cpp
                tests/qml/test_lazy_popup_qml.cpp
			        tests/qml/test_inline_highlighter_binding_loop.cpp
				        tests/qml/test_cmark.cpp
				        tests/qml/test_inline_format_bar_qml.cpp
                tests/qml/test_page_icon_catalog_qml.cpp
                tests/qml/test_multi_remote_cursor_qml.cpp
                tests/qml/test_page_tree_remote_cursor_qml.cpp
		        tests/qml/test_sync_controller_settings.cpp
		        tests/qml/test_device_identity.cpp
                tests/qml/test_sync_inbound_coordinator.cpp
                tests/qml/test_sync_outbound_coordinator.cpp
                tests/qml/test_loopback_sync_transport.cpp
                tests/qml/test_discovery_interfaces.cpp
                tests/qml/test_discovery_lifecycle.cpp
                tests/qml/test_sync_settings_page_qml.cpp
                tests/qml/test_sync_incoming_approval.cpp
                tests/qml/test_sync_unpair.cpp
                tests/qml/test_llm_controller.cpp
                tests/qml/test_llm_settings_qml.cpp
		        tests/qml/test_sync_buttons_qml.cpp
                tests/qml/test_main_sync_relay_qml.cpp
                tests/qml/test_main_reconnect_qml.cpp
		        tests/qml/test_sync_presence_parse.cpp
		        tests/qml/test_sync_conflict_dialog_qml.cpp
		        tests/qml/test_hello_policy.cpp
		        tests/qml/test_network_ports.cpp
		        tests/qml/test_window_manager_qml.cpp
		        tests/qml/test_sync_mixed_version.cpp
		        tests/qml/test_startup_page_settings.cpp
		        tests/qml/test_startup_cursor_settings.cpp
		        tests/qml/test_editor_mode_settings.cpp
		        tests/qml/test_editor_full_width_qml.cpp
		        tests/qml/test_editor_tabs_qml.cpp
		        tests/qml/test_keyboard_shortcuts_settings_qml.cpp
		        tests/qml/test_formatting_shortcuts_qml.cpp
		        tests/qml/test_pairing_dialog_qml.cpp
		        tests/qml/test_main_workspace_startup_qml.cpp
		        tests/qml/test_search_dialog_qml.cpp
		        tests/qml/test_markdown_editor_qml.cpp
		        tests/qml/test_code_block_qml.cpp
                    tests/qml/test_columns_block_qml.cpp
                    tests/qml/test_table_block_qml.cpp
                    tests/qml/test_kanban_block_qml.cpp
                    tests/qml/test_recurring_list_block_qml.cpp
                    tests/qml/test_calendar_block_qml.cpp
		        tests/qml/test_slash_menu_qml.cpp
				        tests/qml/test_image_block_interactions.cpp
				        tests/qml/test_page_tree_keyboard_shortcut_qml.cpp
	                    tests/qml/test_page_tree_collapse_spacing_qml.cpp
                        tests/qml/test_page_tree_expansion_state_persistence_qml.cpp
                        tests/qml/test_page_tree_shared_only_qml.cpp
                        tests/qml/test_page_tree_drag_qml.cpp
                        tests/qml/test_layout_padding_qml.cpp
                        tests/qml/test_user_profile.cpp
                        tests/qml/test_clipboard_image_urls.cpp
                        tests/qml/test_clipboard_table.cpp
                        tests/qml/test_page_tree_hover_stability_qml.cpp
                        tests/qml/test_page_tree_sync_scroll_stability_qml.cpp
                        tests/qml/test_page_tree_remote_cursor_scroll_stability_qml.cpp
                        tests/qml/test_delete_notebook_dialog_qml.cpp
				        tests/qml/test_sidebar_toggle_button_qml.cpp
				        tests/qml/test_desktop_sidebar_actions_qml.cpp
				        tests/qml/test_mobile_sidebar_actions_qml.cpp
                    tests/qml/test_mobile_navigation_controls_qml.cpp
                    tests/qml/test_mobile_back_behavior_qml.cpp
	                    tests/qml/test_editor_gutter_settings_qml.cpp
                    tests/qml/test_window_position_settings_qml.cpp
                    tests/qml/test_logging_settings.cpp
	                    tests/qml/test_title_editing_commit_qml.cpp
                    tests/qml/test_external_link_tooltip_qml.cpp
                    tests/qml/test_slash_menu_page_command_qml.cpp
                    tests/qml/test_task_marker_rendering_qml.cpp
                    tests/qml/test_block_render_style_qml.cpp
                    tests/qml/test_database_close_clears_ui_qml.cpp
                    tests/qml/test_process_signals.cpp
                    tests/qml/test_auto_updater.cpp
                    tests/qml/test_update_install.cpp
                    tests/qml/test_developer_console_controller.cpp
                    tests/qml/test_locale_manager.cpp
                    tests/qml/test_text_collation.cpp
                    tests/qml/test_locale_format.cpp
                    tests/qml/test_text_analysis.cpp
                    tests/qml/test_input_triggers_qml.cpp
                    tests/qml/test_font_fallback.cpp
                    tests/qml/test_platform_info.cpp
                    tests/qml/test_menu_theme_qml.cpp
				    )

    qt_add_qml_module(zinc_qml_tests
        URI zinc
        VERSION 1.0
        OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/zinc_qml_tests_qml
        QML_FILES
            ${ZINC_QML_FILES}
        RESOURCES
            src/assets/document.svg
            src/assets/chevron-up.svg
    )

    target_link_libraries(zinc_qml_tests PRIVATE
        zinc_ui
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::Test
        Catch2::Catch2
    )

    target_include_directories(zinc_qml_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    # Characterization tests run the real binary (tests/qml/test_cli_process.cpp).
    add_dependencies(zinc_qml_tests appzinc zinc-mcp)
    target_compile_definitions(zinc_qml_tests PRIVATE
        ZINC_APP_BINARY_PATH="$<TARGET_FILE:appzinc>"
        ZINC_MCP_BINARY_PATH="$<TARGET_FILE:zinc-mcp>"
        ZINC_SOURCE_DIR_PATH="${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(zinc_qml_tests PRIVATE
        ZINC_EXTENSION_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/extensions/fixtures"
    )
    
    if(TARGET zinc_extension_host AND ZINC_EXTENSIONS)
        target_compile_definitions(zinc_qml_tests PRIVATE
            ZINC_EXTENSION_HOST_PATH="$<TARGET_FILE:zinc_extension_host>")
        add_dependencies(zinc_qml_tests zinc_extension_host)
    endif()
    if(TARGET zinc_extension_host_gambit AND ZINC_EXTENSIONS)
        target_compile_definitions(zinc_qml_tests PRIVATE
            ZINC_EXTENSION_GAMBIT_HOST_PATH="$<TARGET_FILE:zinc_extension_host_gambit>")
        add_dependencies(zinc_qml_tests zinc_extension_host_gambit)
    endif()

    if(TARGET zinc_extension_host)
        add_executable(zinc_extension_fake_host tests/extensions/fake_host_main.cpp)
        target_link_libraries(zinc_extension_fake_host PRIVATE zinc_extensions)

        add_executable(zinc_extension_tests
            tests/extensions/test_main.cpp
            tests/extensions/fixtures.hpp
            tests/extensions/test_protocol.cpp
            tests/extensions/test_manifest.cpp
            tests/extensions/test_command_run.cpp
            tests/extensions/test_ui_results.cpp
            tests/extensions/test_runtime.cpp
            tests/extensions/test_repl_providers.cpp
            tests/extensions/test_editor_assist.cpp
            tests/extensions/test_scheme_catalogue.cpp
            tests/extensions/test_repl_assist.cpp
            tests/extensions/test_external_assist.cpp
            tests/extensions/test_package_install.cpp
            tests/extensions/test_provider_protocol.cpp
            tests/extensions/test_external_repl.cpp
            tests/extensions/test_scan.cpp
            tests/extensions/test_scheme_runtime.cpp
            tests/extensions/test_host_client.cpp
            tests/extensions/test_repl.cpp
            tests/extensions/test_runtime_parity.cpp
            tests/extensions/test_host_sandbox.cpp
            tests/extensions/test_helper_control.cpp
            tests/extensions/test_session_lifecycle.cpp
            tests/extensions/test_repl_api.cpp
            tests/extensions/test_biwa_api.cpp
            tests/extensions/test_language_service.cpp
        )
        target_link_libraries(zinc_extension_tests PRIVATE
            zinc_extensions_runtime
            Catch2::Catch2
        )
        target_include_directories(zinc_extension_tests PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/extensions
        )
        target_compile_definitions(zinc_extension_tests PRIVATE
            ZINC_EXTENSION_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/extensions/fixtures"
            ZINC_EXTENSION_HOST_PATH="$<TARGET_FILE:zinc_extension_host>"
            ZINC_EXTENSION_FAKE_HOST_PATH="$<TARGET_FILE:zinc_extension_fake_host>"
        )
        add_dependencies(zinc_extension_tests zinc_extension_host zinc_extension_fake_host)
        if(TARGET zinc_extension_host_gambit)
            target_sources(zinc_extension_tests PRIVATE
                tests/extensions/test_gambit_host.cpp
                tests/extensions/test_gambit_lifecycle.cpp
                tests/extensions/test_gambit_api.cpp
                tests/extensions/test_gambit_dir.cpp
                tests/extensions/test_gambit_relocate.cpp)
            target_compile_definitions(zinc_extension_tests PRIVATE
                ZINC_EXTENSION_GAMBIT_HOST_PATH="$<TARGET_FILE:zinc_extension_host_gambit>"
                ZINC_GAMBIT_STAGED_DIR="${ZINC_GAMBIT_STAGED_DIR}")
            add_dependencies(zinc_extension_tests zinc_extension_host_gambit zinc_gambit_resources)
        endif()
    endif()

    if(TARGET zinc-mcp)
        add_executable(zinc_mcp_fake_zinc
            tests/mcp/fake_zinc_main.cpp
        )
        target_compile_features(zinc_mcp_fake_zinc PRIVATE cxx_std_20)
        target_link_libraries(zinc_mcp_fake_zinc PRIVATE Qt6::Core)

        add_executable(zinc_mcp_tests
            tests/mcp/test_main.cpp
            tests/mcp/test_mcp_launch_config.cpp
            tests/mcp/test_mcp_protocol.cpp
            tests/mcp/test_mcp_backend_fake.cpp
            tests/mcp/test_mcp_integration.cpp
        )
        target_link_libraries(zinc_mcp_tests PRIVATE
            zinc_mcp_lib
            Qt6::Core
            Qt6::Test
            Catch2::Catch2
        )
        target_include_directories(zinc_mcp_tests PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
        )
        add_dependencies(zinc_mcp_tests zinc-mcp zinc_mcp_fake_zinc appzinc)
        target_compile_definitions(zinc_mcp_tests PRIVATE
            ZINC_MCP_BINARY_PATH="$<TARGET_FILE:zinc-mcp>"
            ZINC_MCP_FAKE_ZINC_PATH="$<TARGET_FILE:zinc_mcp_fake_zinc>"
            ZINC_APP_BINARY_PATH="$<TARGET_FILE:appzinc>"
            ZINC_APP_VERSION="${PROJECT_VERSION}"
        )
    endif()
    endif() # ZINC_BUILD_DESKTOP

    include(CTest)
    include(Catch)
    catch_discover_tests(zinc_tests)
    catch_discover_tests(zinc_property_tests)
    catch_discover_tests(zinc_integration_tests)
    if(ZINC_BUILD_DAEMON)
        add_test(NAME zinc_daemon_tests
            COMMAND ${CMAKE_COMMAND} -E env --unset=DISPLAY --unset=WAYLAND_DISPLAY --unset=QT_QPA_PLATFORM $<TARGET_FILE:zinc_daemon_tests>
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        )
    endif()
    if(ZINC_BUILD_DESKTOP)
        if(TARGET zinc_mcp_tests)
            add_test(NAME zinc_mcp_tests
                COMMAND ${CMAKE_COMMAND} -E env --unset=DISPLAY --unset=WAYLAND_DISPLAY QT_QPA_PLATFORM=offscreen $<TARGET_FILE:zinc_mcp_tests>
                WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            )
        endif()
        if(TARGET zinc_extension_tests)
            add_test(NAME zinc_extension_tests COMMAND $<TARGET_FILE:zinc_extension_tests>)
            if(TARGET zinc_extension_host_gambit)
                # Phase 1 acceptance: the relocated helper imports bundled and git-installed modules.
                add_test(NAME zinc_gambit_relocate
                    COMMAND $<TARGET_FILE:zinc_extension_tests> "[gambit-dir],[relocate]")
            endif()
        endif()
        add_test(NAME zinc_qml_tests
            COMMAND ${CMAKE_COMMAND} -E env QT_QPA_PLATFORM=offscreen ZINC_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/zinc_qml_tests.db $<TARGET_FILE:zinc_qml_tests>
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        )
        # Android runs Qt's Material style, whose button insets and padding differ from the Basic
        # style the suite uses; re-run the custom pairing/device controls under it.
        add_test(NAME zinc_qml_tests_material_style
            COMMAND ${CMAKE_COMMAND} -E env QT_QPA_PLATFORM=offscreen QT_QUICK_CONTROLS_STYLE=Material ZINC_DB_PATH=${CMAKE_CURRENT_BINARY_DIR}/zinc_qml_tests_material.db $<TARGET_FILE:zinc_qml_tests> "-#" "[#test_peer_request_dialog_qml]"
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        )
    endif()
    find_program(ZINC_BASH_EXECUTABLE bash)
    find_program(ZINC_PERL_EXECUTABLE perl)
    if(ZINC_BASH_EXECUTABLE AND ZINC_PERL_EXECUTABLE)
        add_test(NAME zinc_i18n_lint
            COMMAND ${ZINC_BASH_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_untranslated_qml.sh
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        )
        add_test(NAME zinc_i18n_cpp_lint
            COMMAND ${ZINC_BASH_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_untranslated_cpp.sh
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        )
        add_test(NAME zinc_i18n_lint_selftest
            COMMAND ${ZINC_BASH_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts/test_check_untranslated_qml.sh
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        )
        add_test(NAME zinc_i18n_cpp_lint_selftest
            COMMAND ${ZINC_BASH_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts/test_check_untranslated_cpp.sh
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        )
        add_test(NAME zinc_upload_release_selftest
            COMMAND ${ZINC_BASH_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts/test_upload_release.sh
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        )
        add_test(NAME zinc_sign_android_bundle_selftest
            COMMAND ${ZINC_BASH_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts/test_sign_android_bundle.sh
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        )
        add_test(NAME zinc_apply_update_selftest
            COMMAND ${ZINC_BASH_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts/test_apply_update.sh
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        )
        if(ZINC_BUILD_DAEMON)
            add_test(NAME zinc_build_zincd_deb_selftest
                COMMAND ${ZINC_BASH_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts/test_build_zincd_deb.sh
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            )
        endif()
        if(ZINC_BUILD_DESKTOP)
            add_test(NAME zinc_i18n_pseudo_selftest
                COMMAND ${CMAKE_COMMAND} -E env LRELEASE=$<TARGET_FILE:Qt6::lrelease>
                    ${ZINC_BASH_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts/test_pseudo_translate.sh
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            )
            # L6.3: lupdate on copies of i18n/*.ts must not change them.
            add_test(NAME zinc_i18n_ts_fresh
                COMMAND ${ZINC_BASH_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_translations_fresh.sh
                    --build-dir ${CMAKE_CURRENT_BINARY_DIR}
                    --lupdate $<TARGET_FILE:Qt6::lupdate>
                    --lconvert $<TARGET_FILE:Qt6::lconvert>
                    --generator ${Qt6LinguistTools_DIR}/GenerateLUpdateProject.cmake
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            )
        endif()
    endif()
    add_test(NAME zinc_find_mingw_icu_selftest
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/cmake/test_find_mingw_icu.cmake
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    )
    if(WIN32)
        find_program(ZINC_POWERSHELL_EXECUTABLE NAMES powershell pwsh)
        if(ZINC_POWERSHELL_EXECUTABLE)
            add_test(NAME zinc_windows_toolchain_selftest
                COMMAND ${ZINC_POWERSHELL_EXECUTABLE} -NoProfile -ExecutionPolicy Bypass
                    -File ${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts/test_windows_toolchain.ps1
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            )
        endif()
    endif()
    if(ZINC_BUILD_DESKTOP)
        add_test(NAME zinc_sync_scenario_realtime_two_client_typing
            COMMAND $<TARGET_FILE:zinc_sync_scenario_runner>
                --scenario ${CMAKE_CURRENT_SOURCE_DIR}/tests/scenarios/realtime_two_client_typing.json
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        )
    endif()
endif()
