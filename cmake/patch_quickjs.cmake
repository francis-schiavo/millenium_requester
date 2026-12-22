# Run by FetchContent's PATCH_COMMAND: cmake -DQJS_SOURCE=<dir> -P patch_quickjs.cmake
# Makes QuickJS-ng check its interrupt handler every 1,000 operations instead of 10,000, so the wall
# time limit and Cancel hold even when each loop iteration is one long built-in call. Idempotent;
# fails when the line is not found so a QuickJS upgrade notices.
set(_file "${QJS_SOURCE}/quickjs.c")
file(READ "${_file}" _text)
if(_text MATCHES "#define JS_INTERRUPT_COUNTER_INIT 10000")
    string(REPLACE "#define JS_INTERRUPT_COUNTER_INIT 10000"
                   "#define JS_INTERRUPT_COUNTER_INIT 1000" _text "${_text}")
    file(WRITE "${_file}" "${_text}")
elseif(NOT _text MATCHES "#define JS_INTERRUPT_COUNTER_INIT 1000[^0-9]")
    message(FATAL_ERROR "patch_quickjs: JS_INTERRUPT_COUNTER_INIT not found in ${_file}; update cmake/patch_quickjs.cmake for this QuickJS version")
endif()
