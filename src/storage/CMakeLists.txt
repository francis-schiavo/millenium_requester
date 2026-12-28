add_library(mr_storage STATIC src/format.cpp src/format_common.cpp src/format_fields.cpp src/format_env.cpp src/app_data.cpp src/history.cpp src/store.cpp src/store_scripts.cpp src/store_common.cpp src/store_env.cpp src/variable_names.cpp src/tokens.cpp src/redact.cpp src/archive.cpp)
target_include_directories(mr_storage PUBLIC include)
target_link_libraries(mr_storage PUBLIC mr_core PRIVATE yaml-cpp::yaml-cpp miniz)
mr_target_defaults(mr_storage)
