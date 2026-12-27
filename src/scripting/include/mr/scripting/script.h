#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace mr::scripting {

/// Resource limits of one script run.
struct ScriptLimits {
    /// Wall-clock time after which the script is stopped.
    std::chrono::milliseconds wallTime{5000};
    /// Memory the script may use: its JavaScript heap plus what the API makes the host keep
    /// (variables, edits, the request, test results). Console output has its own cap.
    std::size_t memoryBytes = std::size_t{64} * 1024 * 1024;
};

/// Severity of a console line.
enum class LogLevel : std::uint8_t { Log, Info, Warn, Error };

/// One line written by a script through `console.*`.
struct ConsoleLine {
    /// Severity (`console.log` is Log, `console.error` is Error, ...).
    LogLevel level = LogLevel::Log;
    /// The text: arguments joined with spaces.
    std::string text;
    /// Which script wrote it (`ScriptSource::origin`).
    std::string origin;
};

/// An error that ended a script run.
struct ScriptError {
    /// Which script failed (`ScriptSource::origin`).
    std::string origin;
    /// Message such as `ReferenceError: x is not defined`.
    std::string message;
    /// 1-based line in the script, 0 when unknown.
    int line = 0;
};

/// A script to run.
struct ScriptSource {
    /// What the UI shows, e.g. `Collection pre-request` or `Request tests`.
    std::string origin;
    /// Collection-relative file name used in stack traces, e.g. `pets/_folder.pre.js`.
    std::string fileName;
    /// The JavaScript source (UTF-8).
    std::string code;
};

/// The outcome of one script run.
struct ScriptRun {
    /// Console output, in order.
    std::vector<ConsoleLine> console;
    /// Set when the script threw, hit a limit, was cancelled or was not valid UTF-8.
    std::optional<ScriptError> error;
};

/// Returns true when the running script should stop.
using CancelCheck = std::function<bool()>;

/// Runs @p source in a fresh sandbox (new JavaScript runtime and context: no file system, no
/// network, no process access, no modules, no timers) as a global script, then runs pending
/// promise jobs. Stops at the wall-time or memory limit or when @p cancelled returns true.
/// The limits are enforced at QuickJS's interrupt checks (every 100 operations or calls, see
/// cmake/patch_quickjs.cmake) and, while the compiled script runs, at every 64th allocation (never
/// while QuickJS compiles the script, `eval` code or a Function constructor's source: its compiler
/// does not survive a refused allocation). Residual limit: a loop of long
/// built-in calls that allocate nothing overruns the wall time and Cancel by up to a few dozen of
/// those calls (measured with a 1 s limit, `for(;;) s.indexOf('y')` stops after 1.1 s over a 3 MB
/// string, 2.7 s over 30 MB and 6 s over 60 MB in a RelWithDebInfo build; 1.9 s and 18.7 s for
/// 3 and 30 MB in Debug); one single such call is never interrupted.
/// Must be called on a thread with at least 4 MiB of stack. Thread-safe: runs are independent.
ScriptRun runScript(const ScriptSource& source, const ScriptLimits& limits,
                    const CancelCheck& cancelled);

} // namespace mr::scripting
