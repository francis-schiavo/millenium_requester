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
    /// Memory the script's JavaScript heap may use.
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
/// The limits are enforced at QuickJS's interrupt checks (every 1,000 operations or calls) and at
/// every 64th allocation. Residual limit: one single built-in call that neither allocates nor
/// returns for a long time (e.g. a huge regular expression match or sort) can overrun the wall
/// time and Cancel until it returns.
/// Must be called on a thread with at least 4 MiB of stack. Thread-safe: runs are independent.
ScriptRun runScript(const ScriptSource& source, const ScriptLimits& limits,
                    const CancelCheck& cancelled);

} // namespace mr::scripting
