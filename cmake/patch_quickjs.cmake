# Run by FetchContent's PATCH_COMMAND:
#   cmake -DQJS_SOURCE=<dir> -DQJS_INTERRUPT_COUNTER=<n> -P patch_quickjs.cmake
# Two changes to QuickJS-ng, both idempotent (a source patched before is patched again correctly):
# 1. It checks its interrupt handler every QJS_INTERRUPT_COUNTER operations instead of 10,000, so
#    the wall time limit and Cancel hold even when each loop iteration is one long built-in call
#    (such as `indexOf` over a string of megabytes). An earlier value is rewritten.
# 2. `JS_IsCompiling(rt)` is true while QuickJS compiles source (JS_Eval, eval, the Function
#    constructors), not while the compiled code runs. The app's allocator then never refuses an
#    allocation for time or Cancel: QuickJS-ng's compiler does not survive a refused allocation.
# Fails when a line it changes is not found, so a QuickJS upgrade notices.
# Dependencies.cmake only checks a FETCHCONTENT_SOURCE_DIR_QUICKJS_NG tree.
if(NOT QJS_INTERRUPT_COUNTER MATCHES "^[0-9]+$")
    message(FATAL_ERROR "patch_quickjs: QJS_INTERRUPT_COUNTER must be a number")
endif()
set(_file "${QJS_SOURCE}/quickjs.c")
set(_header "${QJS_SOURCE}/quickjs.h")
file(READ "${_file}" _text)
file(READ "${_header}" _htext)
set(_old_text "${_text}")
set(_old_htext "${_htext}")

set(_want "#define JS_INTERRUPT_COUNTER_INIT ${QJS_INTERRUPT_COUNTER}")
string(REGEX MATCH "#define JS_INTERRUPT_COUNTER_INIT [0-9]+" _found "${_text}")
if(_found STREQUAL "")
    message(FATAL_ERROR "patch_quickjs: JS_INTERRUPT_COUNTER_INIT not found in ${_file}; update cmake/patch_quickjs.cmake for this QuickJS version")
elseif(NOT _found STREQUAL _want)
    string(REPLACE "${_found}" "${_want}" _text "${_text}")
endif()

# Replaces the one occurrence of _from with _to in the variable named by _var (unless _marker,
# which only the patched text has, is already there).
function(_mr_patch_once _var _what _marker _from _to)
    set(_in "${${_var}}")
    string(FIND "${_in}" "${_marker}" _done)
    if(NOT _done EQUAL -1)
        return()
    endif()
    string(FIND "${_in}" "${_from}" _first)
    string(FIND "${_in}" "${_from}" _last REVERSE)
    if(_first EQUAL -1 OR NOT _first EQUAL _last)
        message(FATAL_ERROR "patch_quickjs: ${_what}: the text to change is not found exactly once; update cmake/patch_quickjs.cmake for this QuickJS version")
    endif()
    string(REPLACE "${_from}" "${_to}" _in "${_in}")
    set(${_var} "${_in}" PARENT_SCOPE)
endfunction()

_mr_patch_once(_htext "JS_IsCompiling declaration" "JS_IsCompiling"
"JS_EXTERN void JS_SetInterruptHandler(JSRuntime *rt, JSInterruptHandler *cb, void *opaque);
"
"JS_EXTERN void JS_SetInterruptHandler(JSRuntime *rt, JSInterruptHandler *cb, void *opaque);
/* mr patch: true while source is compiled (JS_Eval, eval, Function constructors), not run */
JS_EXTERN bool JS_IsCompiling(JSRuntime *rt);
")

_mr_patch_once(_text "JSRuntime field" "int mr_compiling;"
"    JSInterruptHandler *interrupt_handler;
    void *interrupt_opaque;
"
"    JSInterruptHandler *interrupt_handler;
    void *interrupt_opaque;
    int mr_compiling; /* mr patch: see JS_IsCompiling */
")

_mr_patch_once(_text "JS_IsCompiling definition" "bool JS_IsCompiling(JSRuntime *rt)"
"void JS_SetCanBlock(JSRuntime *rt, bool can_block)
{"
"bool JS_IsCompiling(JSRuntime *rt)
{
    return rt->mr_compiling != 0;
}

void JS_SetCanBlock(JSRuntime *rt, bool can_block)
{")

_mr_patch_once(_text "compile start" "mr patch: compiling from here"
"    return ctx->eval_internal(ctx, this_obj, input, input_len, filename, line,
                              flags, scope_idx);
}"
"    {
        /* mr patch: compiling from here; __JS_EvalInternal clears it while the code runs */
        int saved = rt->mr_compiling;
        JSValue ret;
        rt->mr_compiling = 1;
        ret = ctx->eval_internal(ctx, this_obj, input, input_len, filename, line,
                                 flags, scope_idx);
        rt->mr_compiling = saved;
        return ret;
    }
}")

_mr_patch_once(_text "compile end" "mr patch: running, not compiling"
"        ret_val = JS_EvalFunctionInternal(ctx, fun_obj, this_obj, var_refs, sf);
"
"        int saved = ctx->rt->mr_compiling;
        ctx->rt->mr_compiling = 0; /* mr patch: running, not compiling */
        ret_val = JS_EvalFunctionInternal(ctx, fun_obj, this_obj, var_refs, sf);
        ctx->rt->mr_compiling = saved;
")

if(NOT _text STREQUAL _old_text)
    file(WRITE "${_file}" "${_text}")
endif()
if(NOT _htext STREQUAL _old_htext)
    file(WRITE "${_header}" "${_htext}")
endif()
