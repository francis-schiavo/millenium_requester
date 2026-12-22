add_library(mr_storage STATIC src/format.cpp src/format_common.cpp src/format_fields.cpp src/store.cpp)
target_include_directories(mr_storage PUBLIC include)
target_link_libraries(mr_storage PUBLIC mr_core PRIVATE yaml-cpp::yaml-cpp)
mr_target_defaults(mr_storage)
