#pragma once

#include "mr/core/environment.h"
#include "mr/core/functions.h"
#include "mr/core/model.h"
#include "mr/scripting/script.h"

#include <optional>
#include <string>
#include <vector>

namespace mr::scripting {

/// What pre-request scripts start from.
struct PreRequestInput {
    /// The request as typed (`{{placeholders}}` unresolved).
    core::Request request;
    /// Effective values of every scope; `scopes.local` starts empty.
    core::ScopeValues scopes;
    /// What `unset` falls back to. The caller must fill it: the stored values of each scope only
    /// (no current values; secrets absent), e.g. `core::scopeValues` over empty local state. An
    /// engaged but empty snapshot means nothing is stored. Left unset (`nullopt`), the run does
    /// not start: the error, and one failed `Script error` result, is
    /// `Script input has no stored snapshot`.
    std::optional<core::ScopeValues> stored;
    /// True when an environment is active; `env.set` throws otherwise.
    bool hasEnvironment = false;
    /// What `Uuidv4()`, `ParentDir(n)` and `Timestamp(format)` use: the folder names of the request
    /// and the instant of the send. A default context has no folders (`ParentDir` throws "needs a
    /// request in a collection"); an unset `now` (the epoch) means the time the run starts.
    core::FunctionContext functions;
};

/// The result of one `test(name, fn)`.
struct TestResult {
    /// The test name.
    std::string name;
    /// True when the test function returned without throwing and its promise (if any) resolved.
    bool passed = false;
    /// The failure message; empty when passed.
    std::string message;
    /// Which script defined the test.
    std::string origin;
};

/// What pre-request scripts produced.
struct PreRequestOutput {
    /// The request after every script that ran.
    core::Request request;
    /// The scopes after every edit (feed `core::toScopes`).
    core::ScopeValues scopes;
    /// Current-value edits in the order the scripts made them (also from a failing script, up to
    /// its error).
    std::vector<core::VariableEdit> edits;
    /// Console lines of all scripts and the first error, if any.
    ScriptRun run;
    /// Results of `test()` calls in pre-request scripts, in call order.
    std::vector<TestResult> tests;
};

/// Runs @p scripts in order on the same request and scopes (`req`, `env`, `collection`, `globals`,
/// `vars` and `folder` are available; `res` is not). Stops at the first error: later scripts do not
/// run. Same thread-stack requirement as `runScript`.
PreRequestOutput runPreRequest(const std::vector<ScriptSource>& scripts, PreRequestInput input,
                               const ScriptLimits& limits, const CancelCheck& cancelled);

/// What test scripts start from.
struct TestsInput {
    /// The request that was sent (read-only for scripts).
    core::Request sentRequest;
    /// The response (`res`).
    core::Response response;
    /// Effective values of every scope; `scopes.local` carries the pre-request `vars`.
    core::ScopeValues scopes;
    /// What `unset` falls back to. The caller must fill it: the stored values of each scope only
    /// (no current values; secrets absent), e.g. `core::scopeValues` over empty local state. An
    /// engaged but empty snapshot means nothing is stored. Left unset (`nullopt`), the run does
    /// not start: the error, and one failed `Script error` result, is
    /// `Script input has no stored snapshot`.
    std::optional<core::ScopeValues> stored;
    /// True when an environment is active; `env.set` throws otherwise.
    bool hasEnvironment = false;
    /// What `Uuidv4()`, `ParentDir(n)` and `Timestamp(format)` use: the folder names of the request
    /// and the instant of the send. A default context has no folders (`ParentDir` throws "needs a
    /// request in a collection"); an unset `now` (the epoch) means the time the run starts.
    core::FunctionContext functions;
};

/// What test scripts produced.
struct TestsOutput {
    /// One entry per test, plus a failed `Script error` entry for each script that threw.
    std::vector<TestResult> results;
    /// Current-value edits in order.
    std::vector<core::VariableEdit> edits;
    /// The scopes after every edit.
    core::ScopeValues scopes;
    /// Console lines of all scripts.
    std::vector<ConsoleLine> console;
    /// Script-level errors (each also appears in `results`).
    std::vector<ScriptError> errors;
    /// `TestsInput::response`, moved back out after the run (also when the run was refused).
    core::Response response;
};

/// Runs @p scripts in order on the response; every script runs even when an earlier one failed.
/// `req` is read-only. Same thread-stack requirement as `runScript`.
TestsOutput runTests(const std::vector<ScriptSource>& scripts, TestsInput input,
                     const ScriptLimits& limits, const CancelCheck& cancelled);

} // namespace mr::scripting
