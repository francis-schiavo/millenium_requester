add_library(mr_http STATIC src/placeholder.cpp)
target_include_directories(mr_http PUBLIC include)
target_link_libraries(mr_http PUBLIC mr_core CURL::libcurl)
mr_target_defaults(mr_http)
