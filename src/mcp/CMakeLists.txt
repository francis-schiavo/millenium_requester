# The Qt-free JSON-RPC / MCP framing and tool registry.
add_library(mr_mcp_protocol STATIC src/protocol.cpp)
target_include_directories(mr_mcp_protocol PUBLIC include)
target_link_libraries(mr_mcp_protocol PUBLIC nlohmann_json::nlohmann_json)
mr_target_defaults(mr_mcp_protocol)

# The tools and the stdio loop of `millenium_requester --mcp <dir>`.
set(CMAKE_AUTOMOC ON)
add_library(mr_mcp STATIC src/run_mcp.cpp src/stdio_loop.cpp src/stdio_loop.h src/tools.cpp src/tools.h
    src/tools_read.cpp src/tools_write.cpp src/tools_vars.cpp src/tools_check.cpp src/tools_send.cpp src/yaml_json.cpp src/yaml_json.h)
target_include_directories(mr_mcp PUBLIC include PRIVATE ${PROJECT_SOURCE_DIR}/src/ui/src)
target_compile_definitions(mr_mcp PRIVATE MR_APP_VERSION="${PROJECT_VERSION}")
target_link_libraries(mr_mcp PUBLIC mr_mcp_protocol PRIVATE mr_ui mr_storage mr_openapi mr_scripting mr_http mr_core Qt6::Core Qt6::Concurrent yaml-cpp::yaml-cpp)
mr_target_defaults(mr_mcp)
