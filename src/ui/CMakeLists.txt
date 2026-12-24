set(CMAKE_AUTOMOC ON)

add_library(mr_ui STATIC
    src/skin.cpp
    src/appearance.cpp
    src/code_editor.cpp
    src/request_controller.cpp
    src/send_prepare.cpp
    src/send_prepare.h
    src/send_pipeline.cpp
    src/send_pipeline.h
    src/token_broker.cpp
    src/token_broker.h
    src/oauth2_login.cpp
    src/oauth2_login.h
    src/request_editor.cpp
    src/response_view.cpp
    src/test_results_view.cpp
    src/preferences_dialog.cpp
    src/response_format.cpp
    src/response_format.h
    src/elided_label.cpp
    src/elided_label.h
    src/field_table.cpp
    src/field_table.h
    src/params_tab.cpp
    src/params_tab.h
    src/body_tab.cpp
    src/body_tab.h
    src/variable_highlight.cpp
    src/variable_highlight.h
    src/variable_completer.cpp
    src/variable_completer.h
    src/auth_tab.cpp
    src/auth_editor.h
    src/options_tab.cpp
    src/options_editor.h
    src/inherit_info.cpp
    src/inherit_info.h
    src/properties_dialog.cpp
    src/variable_table.cpp
    src/variable_table.h
    src/environment_editor.cpp
    src/globals_dialog.cpp
    src/request_tabs.cpp
    src/collection_session.cpp
    src/collection_session_watch.cpp
    src/collection_session_env.cpp
    src/collection_session_import.cpp
    src/collection_session_util.h
    src/collection_session_slugs.h
    src/collection_tree.cpp
    src/collection_tree_menu.cpp
    src/collection_wiring.cpp
    src/collection_wiring.h
    src/collection_wiring_scripts.cpp
    src/collection_wiring_run.cpp
    src/collection_wiring_scripts.h
    src/run_plan.cpp
    src/run_plan.h
    src/runner_window.cpp
    src/app_state.cpp
    src/app_paths.cpp
    src/main_window.cpp
    src/main_window_env.cpp
    src/main_window_cookies.cpp
    src/main_window_recent.cpp
    src/cookie_jars.cpp
    src/cookies_dialog.cpp
    src/history_store.cpp
    src/history_dock.cpp
    src/import_wizard.cpp
    src/export_dialog.cpp
    include/mr/ui/skin.h
    include/mr/ui/appearance.h
    include/mr/ui/code_editor.h
    include/mr/ui/request_controller.h
    include/mr/ui/request_editor.h
    include/mr/ui/response_view.h
    include/mr/ui/request_tabs.h
    include/mr/ui/collection_session.h
    include/mr/ui/collection_tree.h
    include/mr/ui/app_state.h
    include/mr/ui/app_paths.h
    include/mr/ui/properties_dialog.h
    include/mr/ui/preferences_dialog.h
    src/test_results_view.h
    include/mr/ui/environment_editor.h
    include/mr/ui/cookie_jars.h
    include/mr/ui/cookies_dialog.h
    include/mr/ui/history_store.h
    include/mr/ui/history_dock.h
    include/mr/ui/runner_window.h
    include/mr/ui/import_wizard.h
    include/mr/ui/export_dialog.h
    include/mr/ui/main_window.h)
target_include_directories(mr_ui PUBLIC include)
target_compile_definitions(mr_ui PRIVATE MR_VERSION="${PROJECT_VERSION}")
target_link_libraries(mr_ui PUBLIC mr_core mr_http mr_scripting Qt6::Widgets Qt6::Concurrent
                                   KF6::SyntaxHighlighting)
target_link_libraries(mr_ui PRIVATE mr_storage mr_openapi)
mr_target_defaults(mr_ui)

qt_add_resources(mr_ui skins
    PREFIX "/"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}"
    FILES skins/win2000/skin.json skins/win2000/skin.qss skins/modern-light/skin.json
          skins/modern-dark/skin.json skins/high-contrast/skin.json)
