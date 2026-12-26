add_library(mr_http STATIC src/client.cpp src/client_seam.h src/cookies.cpp src/cookies.h src/body.cpp src/body.h src/http_version.h src/oauth2.cpp include/mr/http/oauth2.h src/callback_listener.cpp src/callback_loop.h include/mr/http/callback_listener.h src/text.h
    src/mock_server.cpp include/mr/http/mock_server.h src/port_probe.cpp src/port_probe.h src/mock_routes.cpp src/mock_routes.h)
target_include_directories(mr_http PUBLIC include)
target_link_libraries(mr_http PUBLIC mr_core CURL::libcurl)
# cpp-httplib serves the mock server; PRIVATE, so no module above sees its headers.
target_link_libraries(mr_http PRIVATE httplib::httplib)
if(WIN32)
    # The OAuth2 callback listener and the mock server use Winsock.
    target_link_libraries(mr_http PRIVATE ws2_32)
endif()
mr_target_defaults(mr_http)
