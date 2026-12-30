set(CMAKE_AUTOMOC ON)

add_library(mr_ui STATIC
    src/skin.cpp
    src/method_colors.cpp
    src/method_colors.h
    src/method_delegate.cpp
    src/method_delegate.h
    src/request_tab_bar.cpp
    src/request_tab_bar.h
    src/appearance.cpp
    src/code_editor.cpp
    src/request_controller.cpp
    src/send_prepare.cpp
    src/send_prepare.h
    src/send_pipeline.cpp
    src/send_pipeline.h
    src/token_broker.cpp
    src/token_broker.h
    src/tree_watch_reports.h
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
    src/move_to_folder_dialog.cpp
    src/move_to_folder_dialog.h
    src/new_resource_dialog.cpp
    src/new_resource_dialog.h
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
    src/import_into_open.cpp
    src/import_into_open.h
    src/resource_add.cpp
    src/resource_add.h
    src/export_dialog.cpp
    src/manual_library.cpp
    src/manual_library.h
    src/manual_window.cpp
    src/manual_window.h
    src/mock_controller.cpp
    src/mock_controller.h
    src/sample_copy.cpp
    src/sample_copy.h
    src/script_examples.cpp
    src/script_examples.h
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
if(WIN32)
    # One recursive watch per collection instead of a handle per folder (CollectionSession).
    target_sources(mr_ui PRIVATE src/win_tree_watcher.cpp src/win_tree_watcher.h)
endif()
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

# The app icon at :/icons/millenium-requester-<N>.png (the 512 px one is only installed).
set(MR_ICON_DIR "${PROJECT_SOURCE_DIR}/packaging/icons/png")
qt_add_resources(mr_ui app_icon
    PREFIX "/icons"
    BASE "${MR_ICON_DIR}"
    FILES "${MR_ICON_DIR}/millenium-requester-16.png" "${MR_ICON_DIR}/millenium-requester-24.png"
          "${MR_ICON_DIR}/millenium-requester-32.png" "${MR_ICON_DIR}/millenium-requester-48.png"
          "${MR_ICON_DIR}/millenium-requester-64.png" "${MR_ICON_DIR}/millenium-requester-128.png"
          "${MR_ICON_DIR}/millenium-requester-256.png")

# The user manual (docs/manual/) and the reference pages it links (docs/), read by ManualLibrary at
# :/manual/<chapter>.md and :/manual/reference/<name>.md. List every file: a new chapter must be
# added here.
set(MR_DOCS_DIR "${PROJECT_SOURCE_DIR}/docs")
qt_add_resources(mr_ui manual
    PREFIX "/manual"
    BASE "${MR_DOCS_DIR}/manual"
    FILES "${MR_DOCS_DIR}/manual/index.md"
          "${MR_DOCS_DIR}/manual/01-getting-started.md"
          "${MR_DOCS_DIR}/manual/02-requests-and-responses.md"
          "${MR_DOCS_DIR}/manual/03-collections-and-files.md"
          "${MR_DOCS_DIR}/manual/04-variables-and-environments.md"
          "${MR_DOCS_DIR}/manual/05-auth.md"
          "${MR_DOCS_DIR}/manual/06-scripting-tutorial.md"
          "${MR_DOCS_DIR}/manual/07-run-folder.md"
          "${MR_DOCS_DIR}/manual/08-openapi.md"
          "${MR_DOCS_DIR}/manual/09-history-and-cookies.md"
          "${MR_DOCS_DIR}/manual/10-skins-and-preferences.md"
          "${MR_DOCS_DIR}/manual/11-keyboard-shortcuts.md"
          "${MR_DOCS_DIR}/manual/12-limits-and-troubleshooting.md"
          "${MR_DOCS_DIR}/manual/13-samples-and-mock-server.md"
          "${MR_DOCS_DIR}/manual/14-ai-agents.md")
qt_add_resources(mr_ui manual_reference
    PREFIX "/manual/reference"
    BASE "${MR_DOCS_DIR}"
    FILES "${MR_DOCS_DIR}/scripting-api.md" "${MR_DOCS_DIR}/oauth2.md" "${MR_DOCS_DIR}/file-format.md"
          "${MR_DOCS_DIR}/openapi.md" "${MR_DOCS_DIR}/skins.md" "${MR_DOCS_DIR}/history.md"
          "${MR_DOCS_DIR}/mcp.md")
# Images of the manual at :/manual/images/<file> (none yet is fine): lowercase .png, .svg, .jpg,
# .jpeg, .gif or .webp; other files there are not bundled.
file(GLOB MR_MANUAL_IMAGES CONFIGURE_DEPENDS "${MR_DOCS_DIR}/manual/images/*.png"
     "${MR_DOCS_DIR}/manual/images/*.svg" "${MR_DOCS_DIR}/manual/images/*.jpg"
     "${MR_DOCS_DIR}/manual/images/*.jpeg" "${MR_DOCS_DIR}/manual/images/*.gif"
     "${MR_DOCS_DIR}/manual/images/*.webp")
if(MR_MANUAL_IMAGES)
    qt_add_resources(mr_ui manual_images
        PREFIX "/manual/images"
        BASE "${MR_DOCS_DIR}/manual/images"
        FILES ${MR_MANUAL_IMAGES})
endif()

# The sample collection (samples/collection/, a normal collection folder) at
# :/samples/collection/..., copied by File › Open Sample Collection. Only the collection's own file
# types are bundled: never local values (*.local.yaml), editor backups or OS litter.
set(MR_SAMPLES_DIR "${PROJECT_SOURCE_DIR}/samples")
file(GLOB_RECURSE MR_SAMPLE_FILES CONFIGURE_DEPENDS LIST_DIRECTORIES false
     "${MR_SAMPLES_DIR}/collection/*.yaml" "${MR_SAMPLES_DIR}/collection/*.js"
     "${MR_SAMPLES_DIR}/collection/.gitignore")
list(FILTER MR_SAMPLE_FILES EXCLUDE REGEX "\\.local\\.yaml$")
qt_add_resources(mr_ui samples
    PREFIX "/samples"
    BASE "${MR_SAMPLES_DIR}"
    FILES ${MR_SAMPLE_FILES})
