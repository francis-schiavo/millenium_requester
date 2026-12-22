#include "mr/scripting/script.h"

#include "script_detail.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <quickjs.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::scripting {
namespace {

constexpr std::size_t kMaxConsoleLineBytes = 10'000;
constexpr std::size_t kMaxConsoleLines = 1'000;
constexpr std::size_t kMaxStackBytes = std::size_t{1024} * 1024;

/// Why the interrupt handler stopped the script.
enum class Stop : std::uint8_t { None, Timeout, Cancelled };

/// Everything one run shares with the C callbacks.
struct RunState {
    const ScriptSource* source = nullptr;
    const CancelCheck* cancelled = nullptr;
    std::chrono::steady_clock::time_point deadline;
    Stop stop = Stop::None;
    ScriptRun result;
    bool consoleTruncated = false;
    /// Rejected promises nobody handled (yet): promise and reason, both owned.
    std::vector<std::pair<JSValue, JSValue>> unhandled;
};

RunState* stateOf(JSContext* ctx) { return static_cast<RunState*>(JS_GetContextOpaque(ctx)); }

/// True when the run must stop now; records why.
bool shouldStop(RunState& state) {
    if (state.stop != Stop::None) {
        return true;
    }
    if (*state.cancelled && (*state.cancelled)()) {
        state.stop = Stop::Cancelled;
    } else if (std::chrono::steady_clock::now() >= state.deadline) {
        state.stop = Stop::Timeout;
    }
    return state.stop != Stop::None;
}

int interruptHandler(JSContext* /*ctx*/, void* opaque) {
    return shouldStop(*static_cast<RunState*>(opaque)) ? 1 : 0;
}

void rejectionTracker(JSContext* ctx, JSValueConst promise, JSValueConst reason, bool isHandled,
                      void* opaque) {
    auto& state = *static_cast<RunState*>(opaque);
    if (!isHandled) {
        state.unhandled.emplace_back(JS_DupValue(ctx, promise), JS_DupValue(ctx, reason));
        return;
    }
    for (auto it = state.unhandled.begin(); it != state.unhandled.end(); ++it) {
        if (JS_VALUE_GET_PTR(it->first) == JS_VALUE_GET_PTR(promise)) {
            JS_FreeValue(ctx, it->first);
            JS_FreeValue(ctx, it->second);
            state.unhandled.erase(it);
            return;
        }
    }
}

bool isValidUtf8(std::string_view s) {
    std::size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        std::size_t extra = 0;
        std::uint32_t cp = 0;
        std::uint32_t min = 0;
        if (c < 0x80U) {
            ++i;
            continue;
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
            return false;
        }
        if (i + extra >= s.size()) {
            return false;
        }
        for (std::size_t k = 1; k <= extra; ++k) {
            const auto cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xC0U) != 0x80U) {
                return false;
            }
            cp = (cp << 6U) | (cc & 0x3FU);
        }
        if (cp < min || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
            return false;
        }
        i += extra + 1;
    }
    return true;
}

/// Cuts @p text to at most @p maxBytes without splitting a UTF-8 sequence.
void capUtf8(std::string& text, std::size_t maxBytes) {
    if (text.size() <= maxBytes) {
        return;
    }
    std::size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0U) == 0x80U) {
        --cut;
    }
    text.resize(cut);
}

/// Text of a JS value as `console` prints it. Never leaves an exception pending.
std::string describe(JSContext* ctx, JSValueConst value) {
    if (JS_IsObject(value)) {
        JSValue json = JS_JSONStringify(ctx, value, JS_UNDEFINED, JS_UNDEFINED);
        if (!JS_IsException(json) && JS_IsString(json)) {
            size_t len = 0;
            const char* chars = JS_ToCStringLen(ctx, &len, json);
            std::string out = chars != nullptr ? std::string(chars, len) : std::string();
            JS_FreeCString(ctx, chars);
            JS_FreeValue(ctx, json);
            return out;
        }
        if (JS_IsException(json)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
        }
        JS_FreeValue(ctx, json);
    }
    size_t len = 0;
    const char* chars = JS_ToCStringLen(ctx, &len, value);
    if (chars == nullptr) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return "[unprintable]";
    }
    std::string out(chars, len);
    JS_FreeCString(ctx, chars);
    return out;
}

JSValue consoleWrite(JSContext* ctx, JSValueConst /*thisVal*/, int argc, JSValueConst* argv,
                     int magic) {
    RunState& state = *stateOf(ctx);
    if (state.consoleTruncated) {
        return JS_UNDEFINED;
    }
    if (state.result.console.size() >= kMaxConsoleLines) {
        state.consoleTruncated = true;
        state.result.console.push_back(
            {LogLevel::Warn, "\xE2\x80\xA6 console output truncated", state.source->origin});
        return JS_UNDEFINED;
    }
    std::string text;
    for (int i = 0; i < argc; ++i) {
        if (i > 0) {
            text += ' ';
        }
        if (JS_IsString(argv[i])) {
            size_t len = 0;
            const char* chars = JS_ToCStringLen(ctx, &len, argv[i]);
            if (chars != nullptr) {
                text.append(chars, len);
            }
            JS_FreeCString(ctx, chars);
        } else {
            text += describe(ctx, argv[i]);
        }
        if (text.size() > kMaxConsoleLineBytes) {
            break;
        }
    }
    capUtf8(text, kMaxConsoleLineBytes);
    state.result.console.push_back(
        {static_cast<LogLevel>(magic), std::move(text), state.source->origin});
    return JS_UNDEFINED;
}

void installConsole(JSContext* ctx) {
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue console = JS_NewObject(ctx);
    const std::array<const char*, 4> names{"log", "info", "warn", "error"};
    for (int i = 0; i < 4; ++i) {
        JS_SetPropertyStr(ctx, console, names.at(static_cast<std::size_t>(i)),
                          JS_NewCFunctionMagic(ctx, consoleWrite,
                                               names.at(static_cast<std::size_t>(i)), 0,
                                               JS_CFUNC_generic_magic, i));
    }
    JS_SetPropertyStr(ctx, global, "console", console);
    JS_FreeValue(ctx, global);
}

/// Property @p name of @p obj as a string; empty when missing.
std::string stringProperty(JSContext* ctx, JSValueConst obj, const char* name) {
    JSValue v = JS_GetPropertyStr(ctx, obj, name);
    std::string out;
    if (JS_IsString(v)) {
        size_t len = 0;
        const char* chars = JS_ToCStringLen(ctx, &len, v);
        if (chars != nullptr) {
            out.assign(chars, len);
        }
        JS_FreeCString(ctx, chars);
    }
    JS_FreeValue(ctx, v);
    return out;
}

/// Line number of the first `<fileName>:<line>` in @p stack, 0 if none.
int lineFromStack(const std::string& stack, std::string_view fileName) {
    const std::string needle = std::string(fileName) + ":";
    std::size_t pos = stack.find(needle);
    while (pos != std::string::npos) {
        std::size_t i = pos + needle.size();
        int line = 0;
        bool any = false;
        while (i < stack.size() && stack[i] >= '0' && stack[i] <= '9' && line < 100'000'000) {
            line = line * 10 + (stack[i] - '0');
            any = true;
            ++i;
        }
        if (any) {
            return line;
        }
        pos = stack.find(needle, pos + 1);
    }
    return 0;
}

std::string secondsText(std::chrono::milliseconds ms) {
    std::array<char, 32> buf{};
    std::snprintf(buf.data(), buf.size(), "%.1f", static_cast<double>(ms.count()) / 1000.0);
    std::string s = buf.data();
    if (s.size() > 2 && s.compare(s.size() - 2, 2, ".0") == 0) {
        s.resize(s.size() - 2);
    }
    return s;
}

/// Describes the thrown value @p exc (not consumed) as a ScriptError.
ScriptError describeError(JSContext* ctx, JSValue exc, RunState& state,
                          const ScriptLimits& limits) {
    ScriptError error;
    error.origin = state.source->origin;
    std::string message;
    std::string stack;
    if (JS_IsError(exc)) {
        const std::string name = stringProperty(ctx, exc, "name");
        const std::string msg = stringProperty(ctx, exc, "message");
        message = name.empty() ? msg : (msg.empty() ? name : name + ": " + msg);
        stack = stringProperty(ctx, exc, "stack");
    } else {
        message = "Uncaught " + describe(ctx, exc);
    }

    if (state.stop == Stop::Timeout) {
        message = "Script stopped after " + secondsText(limits.wallTime) +
                  " s (limit in Tools \xE2\x80\xBA Preferences)";
    } else if (state.stop == Stop::Cancelled) {
        message = "Cancelled";
    } else if (message.find("Maximum call stack size exceeded") != std::string::npos) {
        message = "InternalError: stack overflow";
        error.line = lineFromStack(stack, state.source->fileName);
    } else if (message.find("out of memory") != std::string::npos) {
        message = "Script ran out of memory (" +
                  std::to_string(limits.memoryBytes / (std::size_t{1024} * 1024)) + " MB limit)";
    } else {
        error.line = lineFromStack(stack, state.source->fileName);
    }
    error.message = std::move(message);
    return error;
}

/// Turns the pending exception of @p ctx into a ScriptError.
ScriptError takeError(JSContext* ctx, RunState& state, const ScriptLimits& limits) {
    JSValue exc = JS_GetException(ctx);
    ScriptError error = describeError(ctx, exc, state, limits);
    JS_FreeValue(ctx, exc);
    return error;
}

} // namespace

namespace detail {

ScriptRun runScript(const ScriptSource& source, const ScriptLimits& limits,
                    const CancelCheck& cancelled,
                    const std::function<void(JSContext*)>& installApi) {
    RunState state;
    state.source = &source;
    state.cancelled = &cancelled;
    state.deadline = std::chrono::steady_clock::now() + limits.wallTime;

    if (!isValidUtf8(source.code)) {
        state.result.error = ScriptError{
            .origin = source.origin, .message = source.fileName + " is not valid UTF-8", .line = 0};
        return std::move(state.result);
    }

    JSRuntime* rt = JS_NewRuntime();
    if (rt == nullptr) {
        state.result.error = ScriptError{
            .origin = source.origin, .message = "Could not start the script engine", .line = 0};
        return std::move(state.result);
    }
    JS_SetMemoryLimit(rt, limits.memoryBytes);
    JS_SetMaxStackSize(rt, kMaxStackBytes);
    JS_SetInterruptHandler(rt, interruptHandler, &state);
    JS_SetHostPromiseRejectionTracker(rt, rejectionTracker, &state);
    JSContext* ctx = JS_NewContext(rt);
    if (ctx == nullptr) {
        JS_FreeRuntime(rt);
        state.result.error = ScriptError{
            .origin = source.origin, .message = "Could not start the script engine", .line = 0};
        return std::move(state.result);
    }
    JS_SetContextOpaque(ctx, &state);

    installConsole(ctx);
    if (installApi) {
        installApi(ctx);
    }

    bool failed = false;
    JSValue value = JS_Eval(ctx, source.code.data(), source.code.size(), source.fileName.c_str(),
                            JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(value)) {
        failed = true;
    }
    JS_FreeValue(ctx, value);

    // Promise jobs: until none are left, an error, or a limit.
    while (!failed && JS_IsJobPending(rt)) {
        if (shouldStop(state)) {
            // Let the pending job raise the interrupt error uniformly: report directly instead.
            state.result.error = takeError(ctx, state, limits);
            failed = true;
            break;
        }
        JSContext* jobCtx = nullptr;
        if (JS_ExecutePendingJob(rt, &jobCtx) < 0) {
            failed = true;
        }
    }

    if (failed && !state.result.error) {
        // Raising the limit lets us read the error object even after running out of memory.
        JS_SetMemoryLimit(rt, 0);
        state.result.error = takeError(ctx, state, limits);
    }

    if (!failed && !state.unhandled.empty()) {
        state.result.error = describeError(ctx, state.unhandled.front().second, state, limits);
        if (state.result.error->message.starts_with("Uncaught ")) {
            state.result.error->message.replace(0, 9, "Unhandled promise rejection: ");
        }
    }
    for (auto& [promise, reason] : state.unhandled) {
        JS_FreeValue(ctx, promise);
        JS_FreeValue(ctx, reason);
    }
    state.unhandled.clear();
    JS_SetInterruptHandler(rt, nullptr, nullptr);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return std::move(state.result);
}

} // namespace detail

ScriptRun runScript(const ScriptSource& source, const ScriptLimits& limits,
                    const CancelCheck& cancelled) {
    return detail::runScript(source, limits, cancelled, {});
}

} // namespace mr::scripting
