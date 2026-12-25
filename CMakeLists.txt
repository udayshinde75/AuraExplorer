cmake_minimum_required(VERSION 3.21)
project(AURA VERSION 0.1.0 DESCRIPTION "AI-native desktop browser" LANGUAGES CXX)

option(AURA_BUILD_TESTS "Build the C++ tests" ON)
option(AURA_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(AURA_SANITIZE "Build with address and undefined behaviour sanitizers" OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Network Sql Svg Concurrent WebEngineCore WebEngineWidgets)
qt_standard_project_setup()
set(CMAKE_AUTORCC ON)

add_library(aura_options INTERFACE)
target_include_directories(aura_options INTERFACE include)
target_compile_definitions(aura_options INTERFACE
    QT_NO_CAST_FROM_BYTEARRAY QT_NO_FOREACH QT_USE_QSTRINGBUILDER AURA_VERSION="${PROJECT_VERSION}")
target_compile_options(aura_options INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor -Woverloaded-virtual)
if(AURA_WARNINGS_AS_ERRORS)
    target_compile_options(aura_options INTERFACE -Werror)
endif()
if(AURA_SANITIZE)
    target_compile_options(aura_options INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(aura_options INTERFACE -fsanitize=address,undefined)
endif()

# Logic without widgets or web engine: fast to test.
add_library(aura_core STATIC
    app/common/Log.cpp include/aura/common/Log.h
    app/common/Resources.cpp include/aura/common/Resources.h resources/aura.qrc
    app/common/UrlUtils.cpp include/aura/common/UrlUtils.h
    app/storage/Database.cpp include/aura/storage/Database.h
    app/storage/Stores.cpp include/aura/storage/Stores.h
    app/settings/SettingsManager.cpp include/aura/settings/SettingsManager.h
    app/settings/CredentialStore.cpp include/aura/settings/CredentialStore.h
    app/ai/ApiTypes.cpp include/aura/ai/ApiTypes.h
    app/ai/PageContent.cpp include/aura/ai/PageContent.h
    app/ai/SseParser.cpp include/aura/ai/SseParser.h
    app/ai/ApiClient.cpp include/aura/ai/ApiClient.h
    app/ai/BackendProcess.cpp include/aura/ai/BackendProcess.h
    app/ai/ProviderCatalog.cpp include/aura/ai/ProviderCatalog.h
    app/safety/SiteGuard.cpp include/aura/safety/SiteGuard.h
    app/agent/AgentPolicy.cpp include/aura/agent/AgentPolicy.h
    app/agent/AgentRunner.cpp include/aura/agent/AgentRunner.h
    include/aura/agent/BrowserTools.h
)
target_link_libraries(aura_core PUBLIC aura_options Qt6::Core Qt6::Network Qt6::Sql Qt6::Concurrent)
target_compile_definitions(aura_core PRIVATE AURA_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

if(APPLE)
    target_link_libraries(aura_core PRIVATE "-framework Security" "-framework CoreFoundation")
elseif(UNIX)
    find_package(PkgConfig)
    if(PkgConfig_FOUND)
        pkg_check_modules(LIBSECRET IMPORTED_TARGET libsecret-1)
    endif()
    if(LIBSECRET_FOUND)
        target_link_libraries(aura_core PRIVATE PkgConfig::LIBSECRET)
        target_compile_definitions(aura_core PRIVATE AURA_HAVE_LIBSECRET)
    else()
        message(STATUS "libsecret not found: the OpenAI key can only come from the environment")
    endif()
endif()

# Everything that needs the web engine.
add_library(aura_browser STATIC
    app/browser/PageScript.cpp include/aura/browser/PageScript.h
    app/browser/PageExtractor.cpp include/aura/browser/PageExtractor.h
    app/browser/WebPage.cpp include/aura/browser/WebPage.h
    app/browser/BrowserContext.cpp include/aura/browser/BrowserContext.h
    app/browser/DownloadManager.cpp include/aura/browser/DownloadManager.h
    app/browser/BrowserController.cpp include/aura/browser/BrowserController.h
    app/tabs/Tab.cpp include/aura/tabs/Tab.h
    app/tabs/TabManager.cpp include/aura/tabs/TabManager.h
    app/ai/AssistantSession.cpp include/aura/ai/AssistantSession.h
    app/browser/Workspace.cpp include/aura/browser/Workspace.h
    app/navigation/NavigationController.cpp include/aura/navigation/NavigationController.h
)
target_link_libraries(aura_browser PUBLIC aura_core Qt6::WebEngineWidgets Qt6::WebEngineCore Qt6::Widgets)

set(AURA_UI)
foreach(name ActionRegistry ActivityDialog AddressBar AgentView AiPanel ChatView CommandPalette ConversationsDialog
             ErrorCard FindBar LibraryDialog MainWindow MessageList MessageView NoticeBar PagePrompts PromptEdit
             ProviderButton SettingsDialog TabPicker TabStrip Theme)
    list(APPEND AURA_UI app/ui/${name}.cpp include/aura/ui/${name}.h)
endforeach()
add_library(aura_ui STATIC ${AURA_UI} app/Application.cpp include/aura/Application.h)
target_link_libraries(aura_ui PUBLIC aura_browser Qt6::Svg)

add_executable(aura app/main.cpp)
target_link_libraries(aura PRIVATE aura_ui)

include(GNUInstallDirs)
if(APPLE)
    set_target_properties(aura PROPERTIES
        OUTPUT_NAME AURA
        MACOSX_BUNDLE ON
        MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/Info.plist.in
        MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
        MACOSX_BUNDLE_GUI_IDENTIFIER dev.aura.browser)
    set(AURA_ICNS ${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/aura.icns)
    target_sources(aura PRIVATE ${AURA_ICNS})
    set_source_files_properties(${AURA_ICNS} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    install(TARGETS aura BUNDLE DESTINATION .)
    set(AURA_BACKEND_DESTINATION AURA.app/Contents/Resources)
else()
    install(TARGETS aura RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES resources/linux/aura.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES resources/icons/aura.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
    set(AURA_BACKEND_DESTINATION ${CMAKE_INSTALL_DATADIR}/aura)
endif()
# The backend is installed as source. scripts/setup.sh --app creates its Python environment in the user's data folder.
install(DIRECTORY backend/app DESTINATION ${AURA_BACKEND_DESTINATION}/backend
    PATTERN "__pycache__" EXCLUDE PATTERN "*.pyc" EXCLUDE)
install(FILES backend/requirements.txt backend/requirements-embeddings.txt DESTINATION ${AURA_BACKEND_DESTINATION}/backend)
install(PROGRAMS scripts/setup.sh DESTINATION ${AURA_BACKEND_DESTINATION})
install(DIRECTORY database/migrations/knowledge DESTINATION ${AURA_BACKEND_DESTINATION}/database/migrations)

if(AURA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
