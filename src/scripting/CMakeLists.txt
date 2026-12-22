add_library(mr_scripting STATIC src/script.cpp src/script_detail.h)
target_include_directories(mr_scripting PUBLIC include)
target_link_libraries(mr_scripting PUBLIC mr_core PRIVATE qjs)
mr_target_defaults(mr_scripting)
