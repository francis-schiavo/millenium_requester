add_library(mr_http STATIC src/client.cpp src/cookies.cpp src/cookies.h src/body.cpp src/body.h src/http_version.h src/oauth2.cpp include/mr/http/oauth2.h)
target_include_directories(mr_http PUBLIC include)
target_link_libraries(mr_http PUBLIC mr_core CURL::libcurl)
mr_target_defaults(mr_http)
