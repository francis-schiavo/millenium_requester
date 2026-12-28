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

# Every fetched dependency is SYSTEM: its headers are system includes for our targets, so our
# warning flags (-Wshadow, ...) never fire inside third-party code.
FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW ON
    SYSTEM)
FetchContent_Declare(googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.15.2
    GIT_SHALLOW ON
    SYSTEM)
FetchContent_Declare(httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG v0.18.3
    GIT_SHALLOW ON
    SYSTEM)

FetchContent_Declare(yaml_cpp
    GIT_REPOSITORY https://github.com/jbeder/yaml-cpp.git
    GIT_TAG 0.8.0
    GIT_SHALLOW ON
    SYSTEM)

# cpp-httplib ships in the app (the mock server) and serves the tests: plain HTTP only. Its CMake
# would otherwise link OpenSSL, zlib and Brotli whenever it finds them.
set(HTTPLIB_USE_OPENSSL_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_ZLIB_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_BROTLI_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_CERTS_FROM_MACOSX_KEYCHAIN OFF CACHE BOOL "" FORCE)
set(HTTPLIB_REQUIRE_OPENSSL OFF CACHE BOOL "" FORCE)
set(HTTPLIB_REQUIRE_ZLIB OFF CACHE BOOL "" FORCE)
set(HTTPLIB_REQUIRE_BROTLI OFF CACHE BOOL "" FORCE)
set(HTTPLIB_INSTALL OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(nlohmann_json googletest httplib)

# yaml-cpp: static, no tests/tools/contrib. The options and BUILD_SHARED_LIBS are scoped to it.
set(YAML_CPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_CONTRIB OFF CACHE BOOL "" FORCE)
set(YAML_CPP_INSTALL OFF CACHE BOOL "" FORCE)
# yaml-cpp reads its own cached option, not BUILD_SHARED_LIBS: force it off too.
set(YAML_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(_mr_saved_shared "${BUILD_SHARED_LIBS}")
set(BUILD_SHARED_LIBS OFF)
# yaml-cpp 0.8.0 declares cmake_minimum_required(3.4), which CMake 4.x rejects; scoped to this call.
set(_mr_saved_policy_min "${CMAKE_POLICY_VERSION_MINIMUM}")
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
FetchContent_MakeAvailable(yaml_cpp)
set(CMAKE_POLICY_VERSION_MINIMUM "${_mr_saved_policy_min}")
set(BUILD_SHARED_LIBS "${_mr_saved_shared}")

# miniz: writes the collection zip (mr_storage). Static, no examples, fuzzers or install; it
# declares cmake_minimum_required(3.0), which CMake 4.x rejects, so the policy floor is scoped.
FetchContent_Declare(miniz
    GIT_REPOSITORY https://github.com/richgel999/miniz.git
    GIT_TAG 3.0.2
    GIT_SHALLOW ON
    SYSTEM)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_FUZZERS OFF CACHE BOOL "" FORCE)
set(BUILD_HEADER_ONLY OFF CACHE BOOL "" FORCE)
set(AMALGAMATE_SOURCES OFF CACHE BOOL "" FORCE)
set(INSTALL_PROJECT OFF CACHE BOOL "" FORCE)
set(_mr_saved_shared "${BUILD_SHARED_LIBS}")
set(BUILD_SHARED_LIBS OFF)
set(_mr_saved_policy_min "${CMAKE_POLICY_VERSION_MINIMUM}")
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
FetchContent_MakeAvailable(miniz)
set(CMAKE_POLICY_VERSION_MINIMUM "${_mr_saved_policy_min}")
set(BUILD_SHARED_LIBS "${_mr_saved_shared}")

# QuickJS-ng: static library only (no qjs/qjsc executables, no examples, no tests).
# The interrupt counter and the hash of patch_quickjs.cmake are part of the patch command, so
# changing either makes existing build trees patch their source again.
set(MR_QJS_INTERRUPT_COUNTER 100)
file(SHA256 "${CMAKE_CURRENT_LIST_DIR}/patch_quickjs.cmake" MR_QJS_PATCH_HASH)
# A change to the patch script alone must also re-run the configure step that hashes it.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${CMAKE_CURRENT_LIST_DIR}/patch_quickjs.cmake")
FetchContent_Declare(quickjs_ng
    GIT_REPOSITORY https://github.com/quickjs-ng/quickjs.git
    GIT_TAG v0.18.0
    GIT_SHALLOW ON
    # LF checkout everywhere (Windows runners set core.autocrlf); patch_quickjs.cmake also copes
    # with CRLF.
    GIT_CONFIG core.autocrlf=false
    PATCH_COMMAND ${CMAKE_COMMAND} -DQJS_SOURCE=<SOURCE_DIR>
                  -DQJS_INTERRUPT_COUNTER=${MR_QJS_INTERRUPT_COUNTER}
                  -DQJS_PATCH_HASH=${MR_QJS_PATCH_HASH}
                  -P ${CMAKE_CURRENT_LIST_DIR}/patch_quickjs.cmake
    # EXCLUDE_FROM_ALL: only the `qjs` library is built (as a dependency); the qjs/qjsc executables,
    # api-test and friends are not. SYSTEM: its headers never trip our warning flags.
    EXCLUDE_FROM_ALL
    SYSTEM)
set(QJS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_LIBC OFF CACHE BOOL "" FORCE)
set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_WERROR OFF CACHE BOOL "" FORCE)
set(_mr_saved_shared "${BUILD_SHARED_LIBS}")
set(BUILD_SHARED_LIBS OFF)
FetchContent_MakeAvailable(quickjs_ng)
set(BUILD_SHARED_LIBS "${_mr_saved_shared}")
if(FETCHCONTENT_SOURCE_DIR_QUICKJS_NG)
    # FetchContent skips PATCH_COMMAND for a source given by the user; never change that tree, but
    # say when the script time limit cannot be relied on, and stop when JS_IsCompiling is missing.
    file(STRINGS "${quickjs_ng_SOURCE_DIR}/quickjs.c" _mr_qjs_counter
         REGEX "^#define JS_INTERRUPT_COUNTER_INIT ")
    if(NOT _mr_qjs_counter STREQUAL "#define JS_INTERRUPT_COUNTER_INIT ${MR_QJS_INTERRUPT_COUNTER}")
        message(WARNING "FETCHCONTENT_SOURCE_DIR_QUICKJS_NG is used as is and its quickjs.c does not "
                        "have '#define JS_INTERRUPT_COUNTER_INIT ${MR_QJS_INTERRUPT_COUNTER}' "
                        "(found '${_mr_qjs_counter}'). Script time limits and Cancel then overrun "
                        "by many built-in calls. Run: cmake -DQJS_SOURCE=<dir> "
                        "-DQJS_INTERRUPT_COUNTER=${MR_QJS_INTERRUPT_COUNTER} "
                        "-P cmake/patch_quickjs.cmake")
    endif()
    file(STRINGS "${quickjs_ng_SOURCE_DIR}/quickjs.h" _mr_qjs_compiling REGEX "JS_IsCompiling")
    if(NOT _mr_qjs_compiling)
        message(FATAL_ERROR "FETCHCONTENT_SOURCE_DIR_QUICKJS_NG is used as is and its quickjs.h "
                            "has no JS_IsCompiling, which mr_scripting needs. Run: cmake "
                            "-DQJS_SOURCE=<dir> -DQJS_INTERRUPT_COUNTER=${MR_QJS_INTERRUPT_COUNTER} "
                            "-P cmake/patch_quickjs.cmake")
    endif()
    file(STRINGS "${quickjs_ng_SOURCE_DIR}/cutils.h" _mr_qjs_sticky
         REGEX "mr patch: a failed DynBuf stays failed")
    file(STRINGS "${quickjs_ng_SOURCE_DIR}/quickjs.c" _mr_qjs_default
         REGEX "mr patch: skip on a failed buffer \\(default\\)")
    if(NOT _mr_qjs_sticky OR NOT _mr_qjs_default)
        message(WARNING "FETCHCONTENT_SOURCE_DIR_QUICKJS_NG is used as is and lacks the "
                        "out-of-memory compile fixes of cmake/patch_quickjs.cmake: a script that "
                        "hits its memory limit while compiling can read past QuickJS byte code. "
                        "Run: cmake -DQJS_SOURCE=<dir> "
                        "-DQJS_INTERRUPT_COUNTER=${MR_QJS_INTERRUPT_COUNTER} "
                        "-P cmake/patch_quickjs.cmake")
    endif()
endif()
# The global CMAKE_AUTOMOC would add a pointless moc step to the C library.
set_target_properties(qjs PROPERTIES AUTOMOC OFF)

if(MR_FETCH_KSYNTAXHIGHLIGHTING)
    # KSyntaxHighlighting calls find_package(ECM NO_MODULE), which needs an installed
    # ECMConfig.cmake. FetchContent only populates the sources; configure and install ECM into a
    # build-tree prefix at configure time and point ECM_DIR at it.
    FetchContent_Declare(extra_cmake_modules
        GIT_REPOSITORY https://github.com/KDE/extra-cmake-modules.git
        GIT_TAG v6.13.0
        GIT_SHALLOW ON
        SOURCE_SUBDIR mr_no_add_subdirectory)
    FetchContent_Declare(syntax_highlighting
        GIT_REPOSITORY https://github.com/KDE/syntax-highlighting.git
        GIT_TAG v6.13.0
        GIT_SHALLOW ON
        # Skip its translations: building them needs Qt LinguistTools (lrelease), which we do not
        # otherwise require.
        PATCH_COMMAND ${CMAKE_COMMAND} -E remove_directory poqm
        SYSTEM)
    FetchContent_MakeAvailable(extra_cmake_modules)

    set(_mr_ecm_prefix "${CMAKE_BINARY_DIR}/ecm-install")
    if(NOT EXISTS "${_mr_ecm_prefix}/share/ECM/cmake/ECMConfig.cmake")
        execute_process(
            COMMAND ${CMAKE_COMMAND} -S "${extra_cmake_modules_SOURCE_DIR}"
                    -B "${CMAKE_BINARY_DIR}/ecm-build" -G "${CMAKE_GENERATOR}"
                    "-DCMAKE_INSTALL_PREFIX=${_mr_ecm_prefix}"
                    -DBUILD_TESTING=OFF -DBUILD_HTML_DOCS=OFF -DBUILD_MAN_DOCS=OFF
                    -DBUILD_QTHELP_DOCS=OFF
            RESULT_VARIABLE _mr_ecm_rc)
        if(_mr_ecm_rc EQUAL 0)
            execute_process(
                COMMAND ${CMAKE_COMMAND} --install "${CMAKE_BINARY_DIR}/ecm-build"
                RESULT_VARIABLE _mr_ecm_rc)
        endif()
        if(NOT _mr_ecm_rc EQUAL 0)
            message(FATAL_ERROR "Failed to configure/install extra-cmake-modules")
        endif()
    endif()
    set(ECM_DIR "${_mr_ecm_prefix}/share/ECM/cmake" CACHE PATH "" FORCE)

    # Scope the options to the KSyntaxHighlighting build.
    set(_mr_saved_shared "${BUILD_SHARED_LIBS}")
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(BUILD_QCH OFF CACHE BOOL "" FORCE)
    # Its QtQuick bindings are not used; a Qt with Quick (the online installer's) would build them.
    set(CMAKE_DISABLE_FIND_PACKAGE_Qt6Quick ON)
    FetchContent_MakeAvailable(syntax_highlighting)
    unset(CMAKE_DISABLE_FIND_PACKAGE_Qt6Quick)
    set(BUILD_SHARED_LIBS "${_mr_saved_shared}")
    if(NOT TARGET KF6::SyntaxHighlighting)
        add_library(KF6::SyntaxHighlighting ALIAS KF6SyntaxHighlighting)
    endif()
else()
    find_package(KF6SyntaxHighlighting 6.0 REQUIRED)
endif()
