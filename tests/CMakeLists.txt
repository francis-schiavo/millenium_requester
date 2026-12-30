include(GoogleTest)

add_library(mr_test_support INTERFACE)
target_include_directories(mr_test_support INTERFACE support)
target_link_libraries(mr_test_support INTERFACE httplib::httplib)

# qt_wait.h includes <QTest> and <gtest/gtest.h>: a target that uses it links this one.
add_library(mr_qt_test_support INTERFACE)
target_link_libraries(mr_qt_test_support INTERFACE mr_test_support GTest::gtest Qt6::Test)

add_executable(mr_core_tests core/collection_test.cpp core/variables_test.cpp core/environment_test.cpp core/json_format_test.cpp core/url_test.cpp
                         core/curl_export_test.cpp core/inherit_test.cpp core/cookies_test.cpp core/oauth2_test.cpp core/digest_test.cpp core/functions_test.cpp core/resource_test.cpp)
target_link_libraries(mr_core_tests PRIVATE mr_core GTest::gtest_main)
gtest_discover_tests(mr_core_tests DISCOVERY_TIMEOUT 60)

add_executable(mr_scripting_tests scripting/script_test.cpp scripting/api_test.cpp
    scripting/expect_test.cpp)
# qjs: host_guard.h tests register their own host functions.
target_link_libraries(mr_scripting_tests PRIVATE mr_scripting qjs GTest::gtest_main)
target_include_directories(mr_scripting_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/scripting/src)
gtest_discover_tests(mr_scripting_tests DISCOVERY_TIMEOUT 60)

add_executable(mr_openapi_tests openapi/spec_test.cpp openapi/examples_test.cpp openapi/import_test.cpp openapi/export_test.cpp)
target_link_libraries(mr_openapi_tests PRIVATE mr_openapi GTest::gtest_main)
target_include_directories(mr_openapi_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/openapi/src)
target_compile_definitions(mr_openapi_tests PRIVATE MR_OPENAPI_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/openapi/fixtures")
# The two timing tests run alone (RUN_SERIAL): under a parallel ctest of a Debug build their time
# limits do not hold. Two discoveries split them from the rest.
set(MR_OPENAPI_SERIAL_TESTS
    "Spec.HugeFileOfTinyScalarsIsRefusedQuicklyAndCheaply:Spec.LargeMappingsLoadInLinearTime")
gtest_discover_tests(mr_openapi_tests DISCOVERY_TIMEOUT 60 TEST_FILTER "-${MR_OPENAPI_SERIAL_TESTS}")
gtest_discover_tests(mr_openapi_tests DISCOVERY_TIMEOUT 60 TEST_FILTER "${MR_OPENAPI_SERIAL_TESTS}"
    TEST_LIST mr_openapi_serial_tests PROPERTIES RUN_SERIAL TRUE)

add_executable(mr_storage_tests storage/format_test.cpp storage/store_test.cpp storage/environment_store_test.cpp storage/app_data_test.cpp storage/history_test.cpp storage/tokens_test.cpp storage/redact_test.cpp storage/archive_test.cpp)
target_link_libraries(mr_storage_tests PRIVATE mr_storage miniz GTest::gtest_main)
target_include_directories(mr_storage_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/storage/src)
gtest_discover_tests(mr_storage_tests DISCOVERY_TIMEOUT 60)

add_executable(mr_http_tests http/client_test.cpp http/curl_wire_test.cpp http/body_test.cpp http/cookies_test.cpp http/oauth2_test.cpp http/callback_listener_test.cpp
    http/mock_server_test.cpp http/mock_oauth_test.cpp http/mock_pets_test.cpp http/mock_docs_test.cpp http/mock_raw_test.cpp)
target_link_libraries(mr_http_tests PRIVATE mr_http mr_test_support GTest::gtest_main)
if(WIN32)
    # The callback listener tests open raw Winsock sockets.
    target_link_libraries(mr_http_tests PRIVATE ws2_32)
endif()
target_include_directories(mr_http_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/http/src)
target_compile_definitions(mr_http_tests PRIVATE MR_MANUAL_DIR="${PROJECT_SOURCE_DIR}/docs/manual")
gtest_discover_tests(mr_http_tests DISCOVERY_TIMEOUT 60)

add_executable(mr_ui_tests ui/main.cpp ui/skin_test.cpp ui/appearance_test.cpp ui/code_editor_test.cpp ui/main_window_test.cpp ui/request_tabs_test.cpp
    ui/collection_session_test.cpp ui/session_environment_test.cpp ui/collection_tree_test.cpp ui/collection_tree_move_test.cpp ui/app_state_test.cpp
    ui/request_controller_test.cpp ui/request_editor_tabs_test.cpp
    ui/auth_options_test.cpp ui/body_rows_test.cpp ui/response_view_test.cpp ui/environment_send_test.cpp ui/environment_editor_test.cpp ui/variable_highlight_test.cpp ui/variable_completer_test.cpp ui/variable_fields_test.cpp ui/cookies_dialog_test.cpp ui/history_dock_test.cpp ui/script_send_test.cpp ui/script_ui_test.cpp ui/runner_test.cpp ui/oauth2_send_test.cpp ui/oauth2_ui_test.cpp ui/openapi_ui_test.cpp ui/perf_test.cpp ui/manual_library_test.cpp ui/manual_ui_test.cpp ui/script_examples_test.cpp ui/manual_examples_test.cpp ui/manual_shortcuts_test.cpp ui/mock_ui_test.cpp ui/samples_test.cpp ui/method_colours_test.cpp ui/manual_screenshots_test.cpp ui/new_resource_test.cpp)
target_link_libraries(mr_ui_tests PRIVATE mr_ui mr_storage mr_openapi mr_qt_test_support)
target_include_directories(mr_ui_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/ui/src)
target_compile_definitions(mr_ui_tests PRIVATE MR_EXPECTED_VERSION="${PROJECT_VERSION}" MR_OPENAPI_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/openapi/fixtures"
    MR_MANUAL_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/ui/manual_fixture"
    MR_MANUAL_IMAGES="${PROJECT_SOURCE_DIR}/docs/manual/images")
# The UI-stall tests measure the longest pause of the UI thread; under a parallel ctest other tests
# take the CPU and the pause grows, so they run alone too (RUN_SERIAL).
set(MR_UI_SERIAL_TESTS "ResponseView.*DoesNotStall")
gtest_discover_tests(mr_ui_tests DISCOVERY_TIMEOUT 60 TEST_FILTER "-${MR_UI_SERIAL_TESTS}")
gtest_discover_tests(mr_ui_tests DISCOVERY_TIMEOUT 60 TEST_FILTER "${MR_UI_SERIAL_TESTS}"
    TEST_LIST mr_ui_serial_tests PROPERTIES RUN_SERIAL TRUE)
add_executable(mr_app_tests app/cli_test.cpp)
target_link_libraries(mr_app_tests PRIVATE mr_app_cli GTest::gtest_main)
target_compile_definitions(mr_app_tests PRIVATE MR_EXPECTED_VERSION="${PROJECT_VERSION}")
gtest_discover_tests(mr_app_tests DISCOVERY_TIMEOUT 60)
foreach(t mr_app_tests mr_core_tests mr_scripting_tests mr_openapi_tests mr_storage_tests mr_http_tests mr_ui_tests)
    mr_target_defaults(${t})
endforeach()

add_executable(mr_mcp_protocol_tests mcp/protocol_test.cpp)
target_link_libraries(mr_mcp_protocol_tests PRIVATE mr_mcp_protocol GTest::gtest_main)
gtest_discover_tests(mr_mcp_protocol_tests DISCOVERY_TIMEOUT 60)
mr_target_defaults(mr_mcp_protocol_tests)

add_executable(mr_mcp_tests mcp/main.cpp mcp/read_tools_test.cpp mcp/write_tools_test.cpp mcp/vars_tools_test.cpp mcp/check_tools_test.cpp mcp/send_tools_test.cpp)
target_link_libraries(mr_mcp_tests PRIVATE mr_mcp mr_ui mr_storage mr_qt_test_support)
target_include_directories(mr_mcp_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/mcp/src ${PROJECT_SOURCE_DIR}/src/ui/src
    ${CMAKE_CURRENT_SOURCE_DIR}/mcp)
gtest_discover_tests(mr_mcp_tests DISCOVERY_TIMEOUT 60)
mr_target_defaults(mr_mcp_tests)

add_executable(mr_mcp_e2e_tests mcp/main.cpp mcp/e2e_test.cpp)
target_link_libraries(mr_mcp_e2e_tests PRIVATE Qt6::Core nlohmann_json::nlohmann_json GTest::gtest)
target_compile_definitions(mr_mcp_e2e_tests PRIVATE MR_APP_BINARY="$<TARGET_FILE:millenium_requester>")
add_dependencies(mr_mcp_e2e_tests millenium_requester)
gtest_discover_tests(mr_mcp_e2e_tests DISCOVERY_TIMEOUT 60)
mr_target_defaults(mr_mcp_e2e_tests)
