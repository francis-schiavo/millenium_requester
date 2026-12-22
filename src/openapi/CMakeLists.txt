add_library(mr_openapi STATIC src/spec.cpp src/examples.cpp src/yaml_json.cpp src/yaml_json.h)
target_include_directories(mr_openapi PUBLIC include)
target_link_libraries(mr_openapi PUBLIC mr_core nlohmann_json::nlohmann_json PRIVATE yaml-cpp::yaml-cpp)
mr_target_defaults(mr_openapi)
