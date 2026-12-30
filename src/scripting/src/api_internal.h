#pragma once

#include "host_guard.h"
#include "mr/core/environment.h"
#include "mr/core/functions.h"
#include "mr/core/model.h"
#include "mr/scripting/api.h"
#include "script_detail.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <quickjs.h>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace mr::scripting::detail {

/// Bookkeeping bytes charged per host-side entry (map node, vector slot) on top of its text.
constexpr std::int64_t kHostEntryBytes = 64;

/// Bytes the host keeps for one entry holding @p a and @p b.
constexpr std::int64_t entryBytes(std::size_t a, std::size_t b) {
    return static_cast<std::int64_t>(a + b) + kHostEntryBytes;
}

/// The latest edit of one (scope, name): its value and when it was made.
struct EditSlot {
    /// Position in the order of last writes.
    std::uint64_t order = 0;
    /// The new current value; nullopt unsets it.
    std::optional<std::string> value;
    /// The folder of a `Folder` edit.
    core::FolderPath folder;
};

/// What an edit is about: its scope, the `core::folderKey` of its folder (empty for the other
/// scopes) and the variable name.
using EditKey = std::tuple<core::EditScope, std::string, std::string>;

/// What the host functions behind `req`, `res`, `env`, ... read and change during one run.
struct ApiState {
    core::Request request;
    const core::Response* response = nullptr;
    core::ScopeValues scopes;
    const core::ScopeValues* stored = nullptr;
    /// Only the last edit per (scope, name) is kept: applying edits is last-wins per name.
    std::map<EditKey, EditSlot> edits;
    std::uint64_t nextEditOrder = 0;
    /// Bytes the host state grew by since the scripts started (negative when it shrank); charged
    /// against the memory limit of each script run.
    std::int64_t hostBytes = 0;
    bool hasEnvironment = false;
    /// What `Uuidv4`, `ParentDir` and `Timestamp` use (`now` already resolved).
    core::FunctionContext functions;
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

/// The edits of @p state in the order of their last write.
std::vector<core::VariableEdit> takeEdits(ApiState& state);

/// Adds @p delta to the host bytes of @p state and charges them against the memory limit of the
/// run of @p ctx. False when they do not fit: nothing changes and the run is out of memory (return
/// `throwOutOfMemory(ctx)`). Call it before making the change it pays for.
bool chargeHost(JSContext* ctx, ApiState& state, std::int64_t delta);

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

/// Adds the `Uuidv4`, `ParentDir` and `Timestamp` functions to @p host.
void addFunctionsHost(JSContext* ctx, JSValueConst host);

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

/// JavaScript that defines the function globals: the body of a function taking `(h, inTests)`.
extern const char* const kFunctionsGlue;

} // namespace mr::scripting::detail
