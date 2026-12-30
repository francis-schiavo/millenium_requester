cmake_minimum_required(VERSION 3.28)
project(millenium_requester VERSION 0.6.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
# No C++ modules are used; avoids GCC-only module flags that break clang-tidy.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    enable_testing()
endif()

option(MR_WARNINGS_AS_ERRORS "Treat warnings in project targets as errors" OFF)

include(cmake/Dependencies.cmake)

# Warning policy for our own targets only (never for fetched third-party code).
function(mr_target_defaults target)
    if(NOT MSVC)
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wshadow)
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 13)
            # GCC 12 at -O2 gives false -Wrestrict errors inside libstdc++ string code
            # (GCC bug 105329, fixed in 13); the Linux release build uses GCC 12.
            target_compile_options(${target} PRIVATE -Wno-restrict)
        endif()
    else()
        target_compile_options(${target} PRIVATE /W4 /utf-8)
    endif()
    if(WIN32)
        # windows.h (pulled in by curl/winsock) defines min/max macros that break std::min/max.
        target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    if(MR_WARNINGS_AS_ERRORS)
        set_target_properties(${target} PROPERTIES COMPILE_WARNING_AS_ERROR ON)
    endif()
endfunction()

add_subdirectory(src/core)
add_subdirectory(src/http)
add_subdirectory(src/openapi)
add_subdirectory(src/scripting)
add_subdirectory(src/storage)
add_subdirectory(src/ui)
add_subdirectory(src/mcp)
add_subdirectory(src/app)
add_subdirectory(tests)
