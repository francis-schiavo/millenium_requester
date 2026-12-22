add_library(mr_ui STATIC src/placeholder.cpp)
target_include_directories(mr_ui PUBLIC include)
target_link_libraries(mr_ui PUBLIC mr_core mr_http Qt6::Widgets Qt6::Concurrent
                                   KF6::SyntaxHighlighting)
mr_target_defaults(mr_ui)
