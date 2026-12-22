# All third-party dependencies of Millenium Requester.
include(FetchContent)

if(WIN32 OR APPLE)
    set(_mr_fetch_ksh_default ON)
else()
    set(_mr_fetch_ksh_default OFF)
endif()
option(MR_FETCH_KSYNTAXHIGHLIGHTING
       "Build extra-cmake-modules and KSyntaxHighlighting from source" ${_mr_fetch_ksh_default})

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Concurrent Test)
find_package(CURL REQUIRED)

FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW ON)
FetchContent_Declare(googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.15.2
    GIT_SHALLOW ON)
FetchContent_Declare(httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG v0.18.3
    GIT_SHALLOW ON)

set(JSON_Install OFF CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(nlohmann_json googletest httplib)

if(MR_FETCH_KSYNTAXHIGHLIGHTING)
    FetchContent_Declare(extra_cmake_modules
        GIT_REPOSITORY https://github.com/KDE/extra-cmake-modules.git
        GIT_TAG v6.13.0
        GIT_SHALLOW ON)
    FetchContent_Declare(syntax_highlighting
        GIT_REPOSITORY https://github.com/KDE/syntax-highlighting.git
        GIT_TAG v6.13.0
        GIT_SHALLOW ON)
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(BUILD_QCH OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(KSYNTAXHIGHLIGHTING_USE_GUI ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(extra_cmake_modules)
    list(APPEND CMAKE_MODULE_PATH "${extra_cmake_modules_SOURCE_DIR}/modules"
         "${extra_cmake_modules_SOURCE_DIR}/find-modules")
    FetchContent_MakeAvailable(syntax_highlighting)
else()
    find_package(KF6SyntaxHighlighting 6.0 REQUIRED)
endif()
