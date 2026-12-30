add_library(mr_core STATIC src/collection.cpp src/variables.cpp src/json_format.cpp src/url.cpp src/curl_export.cpp src/inherit.cpp src/environment.cpp src/cookies.cpp src/oauth2.cpp src/digest.cpp src/functions.cpp src/resource.cpp)
target_include_directories(mr_core PUBLIC include)
target_link_libraries(mr_core PUBLIC nlohmann_json::nlohmann_json)
mr_target_defaults(mr_core)
