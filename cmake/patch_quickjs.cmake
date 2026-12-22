# Run by FetchContent's PATCH_COMMAND:
#   cmake -DQJS_SOURCE=<dir> -DQJS_INTERRUPT_COUNTER=<n> -P patch_quickjs.cmake
# Makes QuickJS-ng check its interrupt handler every QJS_INTERRUPT_COUNTER operations instead of
# 10,000, so the wall time limit and Cancel hold even when each loop iteration is one long built-in
# call (such as `indexOf` over a string of megabytes). Idempotent: it also rewrites a source an
# earlier version of this script patched to another value. Fails when the line is not found so a
# QuickJS upgrade notices.
# Dependencies.cmake only checks (WARNING) a FETCHCONTENT_SOURCE_DIR_QUICKJS_NG tree.
if(NOT QJS_INTERRUPT_COUNTER MATCHES "^[0-9]+$")
    message(FATAL_ERROR "patch_quickjs: QJS_INTERRUPT_COUNTER must be a number")
endif()
set(_file "${QJS_SOURCE}/quickjs.c")
file(READ "${_file}" _text)
set(_want "#define JS_INTERRUPT_COUNTER_INIT ${QJS_INTERRUPT_COUNTER}")
string(REGEX MATCH "#define JS_INTERRUPT_COUNTER_INIT [0-9]+" _found "${_text}")
if(_found STREQUAL "")
    message(FATAL_ERROR "patch_quickjs: JS_INTERRUPT_COUNTER_INIT not found in ${_file}; update cmake/patch_quickjs.cmake for this QuickJS version")
elseif(NOT _found STREQUAL _want)
    string(REPLACE "${_found}" "${_want}" _text "${_text}")
    file(WRITE "${_file}" "${_text}")
endif()
