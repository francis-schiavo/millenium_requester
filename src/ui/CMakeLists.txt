set(CMAKE_AUTOMOC ON)

add_library(mr_ui STATIC
    src/skin.cpp
    src/code_editor.cpp
    src/request_controller.cpp
    src/request_editor.cpp
    src/request_tabs.cpp
    src/main_window.cpp
    include/mr/ui/skin.h
    include/mr/ui/code_editor.h
    include/mr/ui/request_controller.h
    include/mr/ui/request_editor.h
    include/mr/ui/request_tabs.h
    include/mr/ui/main_window.h)
target_include_directories(mr_ui PUBLIC include)
target_link_libraries(mr_ui PUBLIC mr_core mr_http Qt6::Widgets Qt6::Concurrent
                                   KF6::SyntaxHighlighting)
mr_target_defaults(mr_ui)
