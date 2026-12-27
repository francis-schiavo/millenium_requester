# mr_scripting

**Owns:** running user JavaScript in a sandbox (`script.h`): QuickJS-ng embedded, a fresh runtime
and context per run, wall-time and memory limits, cancellation, `console` capture and error
reporting (message and line). Later tasks add the `req`/`res`/`env` API on top through the private
`detail::runScript(..., installApi)` hook in `src/script_detail.h`.

**Must not:** include or link Qt; reach the file system, the network or processes from a script
(no `quickjs-libc`: no `std`/`os` modules, no module loader, no timers). `mr_core` is the only
project dependency.

**Public entry points** (`include/mr/scripting/script.h`, namespace `mr::scripting`): `runScript`,
`ScriptSource`, `ScriptLimits` (5 s, 64 MB by default), `ScriptRun`, `ScriptError`, `ConsoleLine`,
`LogLevel`, `CancelCheck`. No QuickJS type appears in a public header. Callers must run `runScript`
on a thread with at least 4 MiB of stack.

**API** (`include/mr/scripting/api.h`): `runPreRequest` and `runTests` install `req`, `res` (tests
only), `env`, `collection`, `globals` and `vars` over `detail::runScript`; the JS side is a small
glue function over hidden host functions (`src/api_*.cpp`). Inputs carry a `stored` snapshot so
`unset` can fall back to stored values.

**QuickJS-ng** v0.18.0 is fetched by `cmake/Dependencies.cmake` (library only) and patched at
configure time by `cmake/patch_quickjs.cmake`: the interrupt counter goes from 10,000 to 100
operations so the wall-time limit and Cancel hold at that granularity, and `JS_IsCompiling(rt)`
is added so the allocator never refuses an allocation for time or Cancel while QuickJS compiles.
The patch also makes a compile that runs out of memory fail cleanly (unpatched, the compiler goes
on after some failed allocations and reads or patches byte code it could not write). It fails
loudly when a QuickJS upgrade moves a line it changes; a `FETCHCONTENT_SOURCE_DIR_QUICKJS_NG` tree
is only checked: a configure warning for the counter or without the out-of-memory compile fixes,
a configure error without `JS_IsCompiling`. `cmake/Dependencies.cmake` also checks QuickJS out
with `core.autocrlf=false`, and the patch reads CRLF sources too. Host functions charge what they
keep (`chargeHost`) against the run's memory limit and run inside `guardHost` so no C++ exception
crosses QuickJS's C frames. The user-facing reference is
[docs/scripting-api.md](../../docs/scripting-api.md); keep it in step with `src/api_*.cpp` and
`src/prelude.cpp`.

**Test:** `build/dev/tests/mr_scripting_tests` (sources in `tests/scripting`).
