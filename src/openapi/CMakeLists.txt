add_library(mr_openapi STATIC src/spec.cpp src/spec_internal.h src/examples.cpp src/examples_internal.h src/yaml_json.cpp src/yaml_json.h src/import.cpp src/import_params.cpp src/import_body.cpp src/import_auth.cpp src/import_internal.h src/ascii.h src/export.cpp)
target_include_directories(mr_openapi PUBLIC include)
target_link_libraries(mr_openapi PUBLIC mr_core nlohmann_json::nlohmann_json PRIVATE yaml-cpp::yaml-cpp)
mr_target_defaults(mr_openapi)
