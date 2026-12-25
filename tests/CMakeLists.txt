find_package(GTest REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Test)
include(GoogleTest)

add_library(aura_test_support STATIC support/main.cpp support/HttpServer.cpp support/HttpServer.h)
target_include_directories(aura_test_support PUBLIC support)
target_link_libraries(aura_test_support PUBLIC aura_core Qt6::Test Qt6::Widgets GTest::gtest)
target_compile_definitions(aura_test_support PUBLIC AURA_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

# Offscreen: no display is needed. The browser tests start Chromium, for which running as root in a container
# needs QTWEBENGINE_DISABLE_SANDBOX=1. scripts/test.sh sets it only then.
function(aura_test name label)
    add_executable(${name} ${ARGN})
    gtest_discover_tests(${name} TEST_PREFIX "${label}." DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 60
        PROPERTIES LABELS ${label} TIMEOUT 120)
endfunction()

aura_test(aura_unit_tests unit
    unit/test_url.cpp unit/test_ai_types.cpp unit/test_storage.cpp unit/test_agent_policy.cpp
    unit/test_agent_runner.cpp unit/test_api_client.cpp unit/test_site_guard.cpp)
target_link_libraries(aura_unit_tests PRIVATE aura_test_support)

add_library(aura_browser_support INTERFACE)
target_link_libraries(aura_browser_support INTERFACE aura_test_support aura_browser)

aura_test(aura_browser_tests browser browser/test_tabs.cpp browser/test_extraction.cpp browser/test_controller.cpp
    browser/test_warning.cpp)
target_link_libraries(aura_browser_tests PRIVATE aura_browser_support)

aura_test(aura_ui_tests ui browser/test_ui.cpp)
target_link_libraries(aura_ui_tests PRIVATE aura_browser_support aura_ui)

# These start the real backend, against a fake model server. They need backend/.venv, see scripts/setup.sh.
aura_test(aura_integration_tests integration integration/test_assistant.cpp integration/test_library_agent.cpp)
target_link_libraries(aura_integration_tests PRIVATE aura_browser_support aura_ui)

# Prints measurements. Built with the tests, but not one of them.
add_executable(aura_measure perf/measure.cpp)
target_link_libraries(aura_measure PRIVATE aura_browser_support)
