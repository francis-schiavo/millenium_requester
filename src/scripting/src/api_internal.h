#pragma once

#include "mr/core/environment.h"
#include "mr/core/model.h"
#include "mr/scripting/api.h"

#include <cstddef>
#include <quickjs.h>
#include <string>
#include <string_view>
#include <vector>

namespace mr::scripting::detail {

/// What the host functions behind `req`, `res`, `env`, ... read and change during one run.
struct ApiState {
    core::Request request;
    const core::Response* response = nullptr;
    core::ScopeValues scopes;
    const core::ScopeValues* stored = nullptr;
    std::vector<core::VariableEdit> edits;
    bool hasEnvironment = false;
    std::size_t memoryBytes = 0;
    /// Origin of the script running now (stamped on its tests).
    std::string origin;
    /// Results of `test()` calls, in call order; `testDone[i]` is false while test i is pending.
    std::vector<TestResult> tests;
    std::vector<bool> testDone;
};

/// The state of the run in progress on this thread (set by `ApiScope`).
ApiState& apiState();

/// Makes @p state the current state of this thread for its lifetime.
class ApiScope {
  public:
    explicit ApiScope(ApiState& state);
    ~ApiScope();
    ApiScope(const ApiScope&) = delete;
    ApiScope& operator=(const ApiScope&) = delete;
    ApiScope(ApiScope&&) = delete;
    ApiScope& operator=(ApiScope&&) = delete;
};

/// A JavaScript string from UTF-8 @p text; invalid sequences become U+FFFD. May return an
/// exception value when memory runs out.
JSValue newString(JSContext* ctx, std::string_view text);

/// The UTF-8 text of argument @p v; false (exception pending) when it cannot be converted.
bool argString(JSContext* ctx, JSValueConst v, std::string& out);

/// ASCII case-insensitive equality (header names).
bool iequals(std::string_view a, std::string_view b);

/// Adds the `req`/`res` host functions to @p host (a JS object).
void addReqResHost(JSContext* ctx, JSValueConst host);

/// Adds the `env`/`collection`/`globals`/`vars` host functions to @p host.
void addVarsHost(JSContext* ctx, JSValueConst host);

/// Adds `testBegin`/`testEnd` to @p host.
void addTestHost(JSContext* ctx, JSValueConst host);

/// Adds the digest, HMAC, UUID and base64 functions to @p host.
void addCryptoHost(JSContext* ctx, JSValueConst host);

/// JavaScript that builds `req`/`res` from the host functions: the body of a function taking
/// `(h, inTests)`.
extern const char* const kReqResGlue;

/// JavaScript that builds `env`/`collection`/`globals`/`vars`: the body of a function taking
/// `(h, inTests)`.
extern const char* const kVarsGlue;

/// JavaScript that builds `test` and `expect`: the body of a function taking `(h, inTests)`.
extern const char* const kPreludeGlue;

/// JavaScript that builds `crypto` and `base64`: the body of a function taking `(h, inTests)`.
extern const char* const kCryptoGlue;

} // namespace mr::scripting::detail
