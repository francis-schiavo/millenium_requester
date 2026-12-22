# mr_scripting

**Owns:** running user JavaScript in a sandbox (`script.h`): QuickJS-ng embedded, a fresh runtime and
context per run, wall-time and memory limits, cancellation, `console` capture and error reporting
(message and line). Later tasks add the `req`/`res`/`env` API on top through the private
`detail::runScript(..., installApi)` hook in `src/script_detail.h`.

**Must not:** include or link Qt; reach the file system, the network or processes from a script
(no `quickjs-libc`: no `std`/`os` modules, no module loader, no timers). `mr_core` is the only
project dependency.

**Public entry points** (`include/mr/scripting/script.h`, namespace `mr::scripting`): `runScript`,
`ScriptSource`, `ScriptLimits` (5 s, 64 MB by default), `ScriptRun`, `ScriptError`, `ConsoleLine`,
`LogLevel`, `CancelCheck`. No QuickJS type appears in a public header. Callers must run `runScript`
on a thread with at least 4 MiB of stack.

**Test:** `build/dev/tests/mr_scripting_tests` (sources in `tests/scripting`).
