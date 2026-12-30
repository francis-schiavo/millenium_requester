#include "api_internal.h"
#include "mr/core/environment.h"
#include "mr/core/functions.h"
#include "mr/scripting/api.h"
#include "mr/scripting/script.h"
#include "script_detail.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <quickjs.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::scripting {
namespace detail {

/// The error of a run refused because its input has no stored snapshot (`stored` left unset):
/// the run's error for pre-request scripts, one failed `Script error` row for test scripts.
constexpr std::string_view kNoStoredSnapshot = "Script input has no stored snapshot";
namespace {

thread_local ApiState* currentState = nullptr;

constexpr std::string_view kReplacement = "\xEF\xBF\xBD";

/// Length of the valid UTF-8 sequence at the start of @p s, 0 when it is invalid.
std::size_t validSequence(std::string_view s) {
    const auto c = static_cast<unsigned char>(s[0]);
    std::size_t extra = 0;
    std::uint32_t cp = 0;
    std::uint32_t min = 0;
    if (c < 0x80U) {
        return 1;
    }
    if (c >= 0xC2U && c <= 0xDFU) {
        extra = 1;
        cp = c & 0x1FU;
        min = 0x80;
    } else if (c >= 0xE0U && c <= 0xEFU) {
        extra = 2;
        cp = c & 0x0FU;
        min = 0x800;
    } else if (c >= 0xF0U && c <= 0xF4U) {
        extra = 3;
        cp = c & 0x07U;
        min = 0x10000;
    } else {
        return 0;
    }
    if (extra >= s.size()) {
        return 0;
    }
    for (std::size_t k = 1; k <= extra; ++k) {
        const auto cc = static_cast<unsigned char>(s[k]);
        if ((cc & 0xC0U) != 0x80U) {
            return 0;
        }
        cp = (cp << 6U) | (cc & 0x3FU);
    }
    if (cp < min || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
        return 0;
    }
    return extra + 1;
}

/// Runs the glue (@p glue is a function body over `h` and `inTests`) on the fresh context.
bool runGlue(JSContext* ctx, const std::string& glue, JSValueConst host, bool inTests) {
    const std::string source = "(function (h, inTests) {'use strict';" + glue + "})";
    JSValue fn = JS_Eval(ctx, source.data(), source.size(), "<api>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(fn)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return false;
    }
    std::array<JSValue, 2> args = {JS_DupValue(ctx, host), JS_NewBool(ctx, inTests)};
    JSValue result = JS_Call(ctx, fn, JS_UNDEFINED, 2, args.data());
    const bool ok = !JS_IsException(result);
    if (!ok) {
        JS_FreeValue(ctx, JS_GetException(ctx));
    }
    JS_FreeValue(ctx, result);
    JS_FreeValue(ctx, args.at(0));
    JS_FreeValue(ctx, args.at(1));
    JS_FreeValue(ctx, fn);
    return ok;
}

bool install(JSContext* ctx, bool inTests) {
    JSValue host = JS_NewObject(ctx);
    addReqResHost(ctx, host);
    addVarsHost(ctx, host);
    addTestHost(ctx, host);
    addCryptoHost(ctx, host);
    addFunctionsHost(ctx, host);
    const bool ok =
        runGlue(ctx, kReqResGlue, host, inTests) && runGlue(ctx, kVarsGlue, host, inTests) &&
        runGlue(ctx, kPreludeGlue, host, inTests) && runGlue(ctx, kCryptoGlue, host, inTests) &&
        runGlue(ctx, kFunctionsGlue, host, inTests);
    JS_FreeValue(ctx, host);
    return ok;
}

/// Runs one script with @p state as the API state; its `test()` results (unfinished ones failed)
/// are appended to @p tests.
ScriptRun runOne(const ScriptSource& script, ApiState& state, const ScriptLimits& limits,
                 const CancelCheck& cancelled, bool inTests, std::vector<TestResult>& tests) {
    const ApiScope scope(state);
    state.origin = script.origin;
    ScriptRun run = runScript(script, limits, cancelled, [inTests, &state](JSContext* ctx) {
        // What earlier scripts made the host keep counts against this run too.
        return chargeHost(ctx, state, 0) && install(ctx, inTests);
    });
    for (std::size_t i = 0; i < state.tests.size(); ++i) {
        if (!state.testDone.at(i)) {
            state.tests[i].passed = false;
            state.tests[i].message = "test did not finish";
        }
        tests.push_back(std::move(state.tests[i]));
    }
    state.tests.clear();
    state.testDone.clear();
    return run;
}

void prepareScopes(ApiState& state, core::ScopeValues scopes, const core::ScopeValues* stored,
                   bool hasEnvironment) {
    state.scopes = std::move(scopes);
    state.stored = stored;
    state.hasEnvironment = hasEnvironment;
    if (hasEnvironment && !state.scopes.environment) {
        state.scopes.environment.emplace();
    } else if (!hasEnvironment) {
        state.scopes.environment.reset();
    }
}

/// @p context with an unset `now` (the epoch) replaced by the current time.
core::FunctionContext resolveFunctionContext(core::FunctionContext context) {
    if (context.now == std::chrono::system_clock::time_point{}) {
        context.now = std::chrono::system_clock::now();
    }
    return context;
}

} // namespace

ApiState& apiState() { return *currentState; }

std::vector<core::VariableEdit> takeEdits(ApiState& state) {
    std::vector<std::pair<std::uint64_t, core::VariableEdit>> ordered;
    ordered.reserve(state.edits.size());
    while (!state.edits.empty()) {
        auto node = state.edits.extract(state.edits.begin());
        ordered.emplace_back(node.mapped().order,
                             core::VariableEdit{.scope = std::get<0>(node.key()),
                                                .name = std::move(std::get<2>(node.key())),
                                                .value = std::move(node.mapped().value),
                                                .folder = std::move(node.mapped().folder)});
    }
    std::ranges::sort(ordered, {}, &std::pair<std::uint64_t, core::VariableEdit>::first);
    std::vector<core::VariableEdit> out;
    out.reserve(ordered.size());
    for (auto& entry : ordered) {
        out.push_back(std::move(entry.second));
    }
    return out;
}

bool chargeHost(JSContext* ctx, ApiState& state, std::int64_t delta) {
    const std::int64_t next = state.hostBytes + delta;
    if (!setHostBytes(ctx, static_cast<std::size_t>(std::max<std::int64_t>(next, 0)))) {
        return false;
    }
    state.hostBytes = next;
    return true;
}

ApiScope::ApiScope(ApiState& state) { currentState = &state; }
ApiScope::~ApiScope() { currentState = nullptr; }

JSValue newString(JSContext* ctx, std::string_view text) {
    std::string fixed;
    bool changed = false;
    for (std::size_t i = 0; i < text.size();) {
        const std::size_t n = validSequence(text.substr(i));
        if (n == 0) {
            if (!changed) {
                fixed.assign(text.substr(0, i));
                changed = true;
            }
            fixed += kReplacement;
            ++i;
            continue;
        }
        if (changed) {
            fixed.append(text.substr(i, n));
        }
        i += n;
    }
    return changed ? JS_NewStringLen(ctx, fixed.data(), fixed.size())
                   : JS_NewStringLen(ctx, text.data(), text.size());
}

bool argString(JSContext* ctx, JSValueConst v, std::string& out) {
    std::size_t len = 0;
    const char* chars = JS_ToCStringLen(ctx, &len, v);
    if (chars == nullptr) {
        return false;
    }
    out.assign(chars, len);
    JS_FreeCString(ctx, chars);
    return true;
}

bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        auto x = static_cast<unsigned char>(a[i]);
        auto y = static_cast<unsigned char>(b[i]);
        x = (x >= 'A' && x <= 'Z') ? static_cast<unsigned char>(x + 32) : x;
        y = (y >= 'A' && y <= 'Z') ? static_cast<unsigned char>(y + 32) : y;
        if (x != y) {
            return false;
        }
    }
    return true;
}

} // namespace detail

PreRequestOutput runPreRequest(const std::vector<ScriptSource>& scripts, PreRequestInput input,
                               const ScriptLimits& limits, const CancelCheck& cancelled) {
    if (!input.stored) {
        PreRequestOutput refused;
        refused.request = std::move(input.request);
        refused.scopes = std::move(input.scopes);
        refused.run.error =
            ScriptError{.origin = {}, .message = std::string(detail::kNoStoredSnapshot)};
        return refused;
    }
    detail::ApiState state;
    state.request = std::move(input.request);
    state.memoryBytes = limits.memoryBytes;
    state.functions = detail::resolveFunctionContext(std::move(input.functions));
    detail::prepareScopes(state, std::move(input.scopes), &*input.stored, input.hasEnvironment);
    PreRequestOutput out;
    for (const auto& script : scripts) {
        ScriptRun run = detail::runOne(script, state, limits, cancelled, false, out.tests);
        for (auto& line : run.console) {
            out.run.console.push_back(std::move(line));
        }
        if (run.error) {
            out.run.error = std::move(run.error);
            break;
        }
    }
    out.request = std::move(state.request);
    out.scopes = std::move(state.scopes);
    out.edits = detail::takeEdits(state);
    return out;
}

TestsOutput runTests(const std::vector<ScriptSource>& scripts, TestsInput input,
                     const ScriptLimits& limits, const CancelCheck& cancelled) {
    if (!input.stored) {
        TestsOutput refused;
        const std::string message(detail::kNoStoredSnapshot);
        // One row, like a script that threw: the Test Results tab says why nothing ran.
        refused.results.push_back(
            {.name = "Script error", .passed = false, .message = message, .origin = {}});
        refused.errors.push_back(ScriptError{.origin = {}, .message = message});
        refused.scopes = std::move(input.scopes);
        refused.response = std::move(input.response);
        return refused;
    }
    detail::ApiState state;
    state.request = std::move(input.sentRequest);
    state.response = &input.response;
    state.memoryBytes = limits.memoryBytes;
    state.functions = detail::resolveFunctionContext(std::move(input.functions));
    detail::prepareScopes(state, std::move(input.scopes), &*input.stored, input.hasEnvironment);
    TestsOutput out;
    for (const auto& script : scripts) {
        ScriptRun run = detail::runOne(script, state, limits, cancelled, true, out.results);
        for (auto& line : run.console) {
            out.console.push_back(std::move(line));
        }
        if (run.error) {
            out.results.push_back({"Script error", false, run.error->message, script.origin});
            out.errors.push_back(std::move(*run.error));
        }
    }
    out.edits = detail::takeEdits(state);
    out.scopes = std::move(state.scopes);
    state.response = nullptr;
    out.response = std::move(input.response); // moved through, never copied
    return out;
}

} // namespace mr::scripting
