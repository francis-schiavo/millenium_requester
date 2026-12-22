add_library(mr_core STATIC src/placeholder.cpp)
target_include_directories(mr_core PUBLIC include)
target_link_libraries(mr_core PUBLIC nlohmann_json::nlohmann_json)
mr_target_defaults(mr_core)
