set(CMAKE_AUTOMOC ON)

add_library(mr_ui STATIC
    src/skin.cpp
    src/code_editor.cpp
    src/request_controller.cpp
    src/send_prepare.cpp
    src/send_prepare.h
    src/request_editor.cpp
    src/response_view.cpp
    src/response_format.cpp
    src/response_format.h
    src/field_table.cpp
    src/field_table.h
    src/params_tab.cpp
    src/params_tab.h
    src/body_tab.cpp
    src/body_tab.h
    src/variable_highlight.cpp
    src/variable_highlight.h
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
    src/collection_session_util.h
    src/collection_tree.cpp
    src/collection_tree_menu.cpp
    src/collection_wiring.cpp
    src/collection_wiring.h
    src/app_state.cpp
    src/app_paths.cpp
    src/main_window.cpp
    src/main_window_env.cpp
    src/main_window_cookies.cpp
    src/cookie_jars.cpp
    src/cookies_dialog.cpp
    include/mr/ui/skin.h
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
    include/mr/ui/environment_editor.h
    include/mr/ui/cookie_jars.h
    include/mr/ui/cookies_dialog.h
    include/mr/ui/main_window.h)
target_include_directories(mr_ui PUBLIC include)
target_link_libraries(mr_ui PUBLIC mr_core mr_http Qt6::Widgets Qt6::Concurrent
                                   KF6::SyntaxHighlighting)
target_link_libraries(mr_ui PRIVATE mr_storage)
mr_target_defaults(mr_ui)
