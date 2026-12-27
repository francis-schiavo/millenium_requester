# Run by FetchContent's PATCH_COMMAND:
#   cmake -DQJS_SOURCE=<dir> -DQJS_INTERRUPT_COUNTER=<n> -P patch_quickjs.cmake
# Three changes to QuickJS-ng, all idempotent (a source patched before is patched again correctly):
# 1. It checks its interrupt handler every QJS_INTERRUPT_COUNTER operations instead of 10,000, so
#    the wall time limit and Cancel hold even when each loop iteration is one long built-in call
#    (such as `indexOf` over a string of megabytes). An earlier value is rewritten.
# 2. `JS_IsCompiling(rt)` is true while QuickJS compiles source (JS_Eval, eval, the Function
#    constructors), not while the compiled code runs. The app's allocator then never refuses an
#    allocation for time or Cancel. Unpatched, QuickJS-ng's compiler does not survive a refused
#    allocation; 3 makes it fail cleanly, and this keeps time and Cancel out of the compiler anyway.
# 3. A compile that runs out of memory fails cleanly with "out of memory". QuickJS-ng's parser and
#    code generator ignore some failed allocations (a DynBuf write, a constant pool slot, a label,
#    a closure variable) and go on; the later passes then read and patch byte code that was cut
#    short. Now a failed DynBuf stays failed (no later write lands after the gap), the parse fails
#    when an allocation failed during it, js_create_function stops before each pass that would
#    read a failed buffer, resolve_labels stops at the first failed write and keeps what it copied
#    (it owns those atoms), resolve_scope_var never indexes a closure variable it could not add,
#    and three parser patches of the byte code are skipped when the buffer failed. The checks for
#    a pending exception rely on none being pending when a compile starts (the interpreter and
#    the host clear it before they go on), so a pending one means a failure that was ignored.
#    These out-of-memory paths leak some atom references (a write that fails after the first error
#    drops the atom it would have held); the atoms are freed with the runtime at the end of the run.
# Fails when a line it changes is not found, so a QuickJS upgrade notices. An edit counts as done
# when its marker is in the file, so a tree patched before keeps an edit's old text: change an
# edit only together with a new marker and an anchor that also matches the old patched text, or
# have trees patched from a fresh checkout (delete _deps/quickjs_ng-*).
# Dependencies.cmake only checks a FETCHCONTENT_SOURCE_DIR_QUICKJS_NG tree.
if(NOT QJS_INTERRUPT_COUNTER MATCHES "^[0-9]+$")
    message(FATAL_ERROR "patch_quickjs: QJS_INTERRUPT_COUNTER must be a number")
endif()
set(_file "${QJS_SOURCE}/quickjs.c")
set(_header "${QJS_SOURCE}/quickjs.h")
# The anchors below are LF (CMake reads its listfiles with LF). A checkout with CRLF line endings
# (git core.autocrlf on Windows) is normalised first, so the anchors match; a patched file is
# written with LF, which every compiler accepts.
file(READ "${_file}" _text)
string(REPLACE "\r\n" "\n" _text "${_text}")
file(READ "${_header}" _htext)
string(REPLACE "\r\n" "\n" _htext "${_htext}")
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

set(_cutils "${QJS_SOURCE}/cutils.h")
file(READ "${_cutils}" _ctext)
string(REPLACE "\r\n" "\n" _ctext "${_ctext}")
set(_old_ctext "${_ctext}")
# A failed DynBuf stays failed: no write lands after the gap (QuickJS also sets the error by hand,
# and the parser cuts the size back, so the fast paths must test it too).
_mr_patch_once(_ctext "sticky DynBuf error (claim)" "mr patch: a failed DynBuf stays failed"
"static inline int dbuf_claim(DynBuf *s, size_t len)
{
    size_t new_size, size, new_allocated_size;
    uint8_t *new_buf;
"
"static inline int dbuf_claim(DynBuf *s, size_t len)
{
    size_t new_size, size, new_allocated_size;
    uint8_t *new_buf;
    if (s->error)
        return -1; /* mr patch: a failed DynBuf stays failed */
")
foreach(_n 1 2 4 8)
    _mr_patch_once(_ctext "sticky DynBuf error (${_n} bytes)" "s->error || (s->allocated_size - s->size) < ${_n})"
"    if (unlikely((s->allocated_size - s->size) < ${_n}))"
"    if (unlikely(s->error || (s->allocated_size - s->size) < ${_n}))")
endforeach()
foreach(_f "dbuf_put(DynBuf *s, const void *data, size_t len)"
           "dbuf_put_self(DynBuf *s, size_t offset, size_t len)")
    _mr_patch_once(_ctext "sticky DynBuf error (${_f})" "${_f}
{
    if (unlikely(s->error ||"
"${_f}
{
    if (unlikely((s->size + len) > s->allocated_size)) {"
"${_f}
{
    if (unlikely(s->error || (s->size + len) > s->allocated_size)) {")
endforeach()

_mr_patch_once(_text "parse fails after an ignored allocation failure" "mr patch: an allocation failed"
"    err = js_parse_program(s);
    if (err) {"
"    err = js_parse_program(s);
    if (!err && JS_HasException(ctx))
        err = -1; /* mr patch: an allocation failed during the parse and it went on */
    if (err) {")

_mr_patch_once(_text "js_create_function entry check" "mr patch: never read a failed buffer"
"    int closure_var_offset, vardefs_offset;

    /* recompute scope linkage */"
"    int closure_var_offset, vardefs_offset;

    /* mr patch: never read a failed buffer or go on after a failed allocation */
    if (dbuf_error(&fd->byte_code))
        JS_ThrowOutOfMemory(ctx);
    if (JS_HasException(ctx))
        goto fail;

    /* recompute scope linkage */")

_mr_patch_once(_text "add_eval_variables check" "mr patch: add_eval_variables"
"        add_eval_variables(ctx, fd);
"
"        add_eval_variables(ctx, fd);
    if (JS_HasException(ctx))
        goto fail; /* mr patch: add_eval_variables ran out of memory */
")

_mr_patch_once(_text "resolve_variables check" "mr patch: resolve_variables"
"    if (resolve_variables(ctx, fd))
        goto fail;
"
"    if (resolve_variables(ctx, fd) || JS_HasException(ctx))
        goto fail; /* mr patch: resolve_variables may ignore a failed allocation */
")

_mr_patch_once(_text "resolve_labels check" "mr patch: resolve_labels"
"    if (resolve_labels(ctx, fd))
        goto fail;
"
"    if (resolve_labels(ctx, fd) || JS_HasException(ctx))
        goto fail; /* mr patch: resolve_labels may ignore a failed allocation */
    if (dbuf_error(&fd->pc2line)) {
        JS_ThrowOutOfMemory(ctx);
        goto fail;
    }
")

_mr_patch_once(_text "resolve_labels loop check" "mr patch: stop at the first failed write"
"    for (pos = 0; pos < bc_len; pos = pos_next) {
        int val;
        op = bc_buf[pos];"
"    for (pos = 0; pos < bc_len; pos = pos_next) {
        int val;
        if (dbuf_error(&bc_out))
            goto fail; /* mr patch: stop at the first failed write */
        op = bc_buf[pos];")

_mr_patch_once(_text "resolve_labels check after the loop" "mr patch: no jump patching after a failed write"
"    /* check that there were no missing labels */
    for(i = 0; i < s->label_count; i++) {"
"    if (dbuf_error(&bc_out))
        goto fail; /* mr patch: no jump patching after a failed write */
    /* check that there were no missing labels */
    for(i = 0; i < s->label_count; i++) {")

_mr_patch_once(_text "resolve_labels fail path" "mr patch: keep what was copied"
" fail:
    /* XXX: not safe */
    dbuf_free(&bc_out);
    return -1;"
" fail:
    /* mr patch: keep what was copied: it owns the atoms it holds, and some atoms of the input
       were already freed. The relocations left are freed here. */
    for (i = 0; i < s->label_count; i++) {
        for (re = label_slots[i].first_reloc; re != NULL; re = re_next) {
            re_next = re->next;
            js_free(ctx, re);
        }
        label_slots[i].first_reloc = NULL;
    }
    dbuf_free(&s->byte_code);
    s->byte_code = bc_out;
    s->use_short_opcodes = true;
    return -1;")

_mr_patch_once(_text "direct eval closure variable" "mr patch: get_closure_var ran out of memory"
"                                          cv->is_lexical, cv->var_kind);
                } else {
                    idx = idx1;
                }
                goto has_idx;"
"                                          cv->is_lexical, cv->var_kind);
                } else {
                    idx = idx1;
                }
                if (idx < 0)
                    goto done; /* mr patch: get_closure_var ran out of memory */
                goto has_idx;")

_mr_patch_once(_text "switch default label patch" "mr patch: skip on a failed buffer (default)"
"            if (default_label_pos >= 0) {
                /* Ugly patch for the `default` label, shameful and risky */"
"            if (default_label_pos >= 0 && label_case >= 0 &&
                !dbuf_error(&s->cur_func->byte_code)) { /* mr patch: skip on a failed buffer (default) */
                /* Ugly patch for the `default` label, shameful and risky */")

_mr_patch_once(_text "class constructor index patch" "mr patch: skip on a failed buffer (ctor)"
"    put_u32(fd->byte_code.buf + ctor_cpool_offset, ctor_fd->parent_cpool_idx);"
"    if (!dbuf_error(&fd->byte_code)) /* mr patch: skip on a failed buffer (ctor) */
        put_u32(fd->byte_code.buf + ctor_cpool_offset, ctor_fd->parent_cpool_idx);")

_mr_patch_once(_text "class brand patch" "mr patch: skip on a failed buffer (brand)"
"            cf->fields_init_fd->byte_code.buf[cf->brand_push_pos] = OP_push_true;"
"            if (!dbuf_error(&cf->fields_init_fd->byte_code)) /* mr patch: skip on a failed buffer (brand) */
                cf->fields_init_fd->byte_code.buf[cf->brand_push_pos] = OP_push_true;")

if(NOT _ctext STREQUAL _old_ctext)
    file(WRITE "${_cutils}" "${_ctext}")
endif()
if(NOT _text STREQUAL _old_text)
    file(WRITE "${_file}" "${_text}")
endif()
if(NOT _htext STREQUAL _old_htext)
    file(WRITE "${_header}" "${_htext}")
endif()
