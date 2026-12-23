add_library(mr_http STATIC src/client.cpp src/cookies.cpp src/cookies.h src/body.cpp src/body.h src/http_version.h src/oauth2.cpp include/mr/http/oauth2.h src/callback_listener.cpp include/mr/http/callback_listener.h src/text.h)
target_include_directories(mr_http PUBLIC include)
target_link_libraries(mr_http PUBLIC mr_core CURL::libcurl)
if(WIN32)
    # The OAuth2 callback listener uses Winsock directly.
    target_link_libraries(mr_http PRIVATE ws2_32)
endif()
mr_target_defaults(mr_http)
