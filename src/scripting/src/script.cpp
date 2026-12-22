#include "mr/scripting/script.h"

#include "host_guard.h"
#include "script_detail.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <optional>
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
    /// Heap accounting done by the allocator (QuickJS's own limit is off).
    std::size_t heapLimit = 0;
    std::size_t heapUsed = 0;
    std::size_t allocCount = 0;
    /// Bytes the host holds for the script (`detail::setHostBytes`), counted with the heap.
    std::size_t hostBytes = 0;
    /// An allocation was refused because of the memory limit.
    bool outOfMemory = false;
    /// Set while the error is described: the allocator then no longer refuses for time or cancel.
    bool describing = false;
    /// Headroom was granted after the memory limit was hit (so the interrupt error can be built).
    bool headroomGiven = false;
    /// A rejection could not be recorded (out of host memory).
    bool unhandledLost = false;
    /// The engine's own `Error.prototype.stack` getter, captured before any user code runs.
    JSValue stackGetter = JS_UNDEFINED;
    /// Rejected promises nobody handled (yet): promise and reason, both owned.
    std::vector<std::pair<JSValue, JSValue>> unhandled;
};

RunState* stateOf(JSContext* ctx) { return static_cast<RunState*>(JS_GetContextOpaque(ctx)); }

/// True when the run must stop now; records why.
bool shouldStop(RunState& state) {
    if (state.stop != Stop::None) {
        return true;
    }
    if (state.outOfMemory) {
        return true; // an out-of-memory error must not be caught by the script
    }
    if (*state.cancelled && (*state.cancelled)()) {
        state.stop = Stop::Cancelled;
    } else if (std::chrono::steady_clock::now() >= state.deadline) {
        state.stop = Stop::Timeout;
    }
    return state.stop != Stop::None;
}

/// Allocator header: keeps the requested size in front of every block (16 bytes keep alignment).
constexpr std::size_t kHeader = 16;

std::size_t blockSize(const void* user) {
    std::size_t size = 0;
    std::memcpy(&size, static_cast<const char*>(user) - kHeader, sizeof size);
    return size;
}

void* baseOf(void* user) { return static_cast<char*>(user) - kHeader; }

/// Counts @p extra new bytes against the limit; false (with the reason recorded) when refused.
bool admit(RunState& state, std::size_t extra) {
    if (state.stop == Stop::None && !state.outOfMemory && !state.describing) {
        // Time and cancel: refuse once, when first noticed. Afterwards allocations must succeed so
        // the engine can build its uncatchable "interrupted" error.
        constexpr std::size_t kCheckEvery = 64;
        if (++state.allocCount % kCheckEvery == 0 && shouldStop(state)) {
            return false;
        }
    }
    if (state.outOfMemory && !state.headroomGiven) {
        // Same for the memory limit: a little room for the interrupt error.
        state.headroomGiven = true;
        state.heapLimit += std::size_t{1024} * 1024;
    }
    const std::size_t used = state.heapUsed + state.hostBytes;
    if (extra > state.heapLimit || used > state.heapLimit - extra) {
        state.outOfMemory = true;
        return false;
    }
    return true;
}

void* hostMalloc(void* opaque, std::size_t size) {
    auto& state = *static_cast<RunState*>(opaque);
    if (size > SIZE_MAX - kHeader || !admit(state, size)) {
        return nullptr;
    }
    void* base = std::malloc(size + kHeader);
    if (base == nullptr) {
        return nullptr;
    }
    std::memcpy(base, &size, sizeof size);
    state.heapUsed += size;
    return static_cast<char*>(base) + kHeader;
}

void* hostCalloc(void* opaque, std::size_t count, std::size_t size) {
    if (size != 0 && count > (SIZE_MAX - kHeader) / size) {
        return nullptr;
    }
    void* p = hostMalloc(opaque, count * size);
    if (p != nullptr) {
        std::memset(p, 0, count * size);
    }
    return p;
}

void hostFree(void* opaque, void* ptr) {
    if (ptr == nullptr) {
        return;
    }
    static_cast<RunState*>(opaque)->heapUsed -= blockSize(ptr);
    std::free(baseOf(ptr));
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): signature fixed by JSMallocFunctions
void* hostRealloc(void* opaque, void* ptr, std::size_t size) {
    if (ptr == nullptr) {
        return hostMalloc(opaque, size);
    }
    auto& state = *static_cast<RunState*>(opaque);
    const std::size_t old = blockSize(ptr);
    if (size > SIZE_MAX - kHeader) {
        return nullptr;
    }
    if (size > old && !admit(state, size - old)) {
        return nullptr;
    }
    void* base = std::realloc(baseOf(ptr), size + kHeader);
    if (base == nullptr) {
        return nullptr;
    }
    std::memcpy(base, &size, sizeof size);
    state.heapUsed = state.heapUsed - old + size;
    return static_cast<char*>(base) + kHeader;
}

std::size_t hostUsableSize(const void* ptr) { return blockSize(ptr); }

int interruptHandler(JSContext* /*ctx*/, void* opaque) {
    return shouldStop(*static_cast<RunState*>(opaque)) ? 1 : 0;
}

void rejectionTracker(JSContext* ctx, JSValueConst promise, JSValueConst reason, bool isHandled,
                      void* opaque) {
    auto& state = *static_cast<RunState*>(opaque);
    if (!isHandled) {
        try {
            state.unhandled.emplace_back(JS_DupValue(ctx, promise), JS_DupValue(ctx, reason));
        } catch (const std::bad_alloc&) {
            // An unhandled rejection that cannot be recorded is ignored.
            state.unhandledLost = true;
        }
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

/// Text of a JS value as `console` prints it. Never leaves an exception pending. Runs user code
/// (`toJSON`, `toString`) under the script's own limits.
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

JSValue consoleWriteImpl(JSContext* ctx, int argc, JSValueConst* argv, int magic) {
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
    for (int i = 0; i < argc && text.size() <= kMaxConsoleLineBytes; ++i) {
        if (i > 0) {
            text += ' ';
        }
        std::string part;
        if (JS_IsString(argv[i])) {
            size_t len = 0;
            const char* chars = JS_ToCStringLen(ctx, &len, argv[i]);
            if (chars != nullptr) {
                part.assign(chars, std::min<std::size_t>(len, kMaxConsoleLineBytes + 4));
            } else {
                JS_FreeValue(ctx, JS_GetException(ctx));
            }
            JS_FreeCString(ctx, chars);
        } else {
            part = describe(ctx, argv[i]);
        }
        text.append(part, 0,
                    kMaxConsoleLineBytes + 4 - std::min(text.size(), kMaxConsoleLineBytes));
    }
    capUtf8(text, kMaxConsoleLineBytes);
    state.result.console.push_back(
        {static_cast<LogLevel>(magic), std::move(text), state.source->origin});
    return JS_UNDEFINED;
}

JSValue consoleWrite(JSContext* ctx, JSValueConst /*thisVal*/, int argc, JSValueConst* argv,
                     int magic) {
    return detail::guardHost(ctx, [&] { return consoleWriteImpl(ctx, argc, argv, magic); });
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

/// Own data property @p name of @p obj when it is a string, without running any user code (no
/// getters, no Proxy traps). Empty when missing or not a plain string.
std::string ownDataString(JSContext* ctx, JSValueConst obj, const char* name) {
    if (JS_IsProxy(obj)) {
        return {};
    }
    const JSAtom atom = JS_NewAtom(ctx, name);
    JSPropertyDescriptor desc{};
    const int found = JS_GetOwnProperty(ctx, &desc, obj, atom);
    JS_FreeAtom(ctx, atom);
    if (found < 0) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return {};
    }
    std::string out;
    if (found > 0) {
        if ((desc.flags & JS_PROP_GETSET) == 0 && JS_IsString(desc.value)) {
            size_t len = 0;
            const char* chars = JS_ToCStringLen(ctx, &len, desc.value);
            if (chars != nullptr) {
                out.assign(chars, len);
            } else {
                JS_FreeValue(ctx, JS_GetException(ctx));
            }
            JS_FreeCString(ctx, chars);
        }
        JS_FreeValue(ctx, desc.value);
        JS_FreeValue(ctx, desc.getter);
        JS_FreeValue(ctx, desc.setter);
    }
    return out;
}

/// The `stack` text of an Error: an own data property, else the engine's own getter (never a
/// script-defined one).
std::string errorStack(JSContext* ctx, JSValueConst error, const RunState& state) {
    std::string out = ownDataString(ctx, error, "stack");
    if (!out.empty() || JS_IsUndefined(state.stackGetter)) {
        return out;
    }
    JSValue value = JS_Call(ctx, state.stackGetter, error, 0, nullptr);
    if (JS_IsString(value)) {
        size_t len = 0;
        const char* chars = JS_ToCStringLen(ctx, &len, value);
        if (chars != nullptr) {
            out.assign(chars, len);
        }
        JS_FreeCString(ctx, chars);
    }
    if (JS_IsException(value)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
    }
    JS_FreeValue(ctx, value);
    return out;
}

/// Remembers the engine's `Error.prototype.stack` getter before user code can replace it.
void captureStackGetter(JSContext* ctx, RunState& state) {
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue errorCtor = JS_GetPropertyStr(ctx, global, "Error");
    JSValue proto = JS_GetPropertyStr(ctx, errorCtor, "prototype");
    JSPropertyDescriptor desc{};
    const JSAtom atom = JS_NewAtom(ctx, "stack");
    if (JS_IsObject(proto) && JS_GetOwnProperty(ctx, &desc, proto, atom) > 0) {
        state.stackGetter = JS_DupValue(ctx, desc.getter);
        JS_FreeValue(ctx, desc.value);
        JS_FreeValue(ctx, desc.getter);
        JS_FreeValue(ctx, desc.setter);
    }
    JS_FreeAtom(ctx, atom);
    JS_FreeValue(ctx, proto);
    JS_FreeValue(ctx, errorCtor);
    JS_FreeValue(ctx, global);
}

/// The `name` of an Error: own data property or the first one up the prototype chain. No user code.
std::string errorName(JSContext* ctx, JSValueConst error) {
    constexpr int kMaxDepth = 8;
    JSValue current = JS_DupValue(ctx, error);
    std::string name;
    for (int depth = 0; depth < kMaxDepth && JS_IsObject(current) && !JS_IsProxy(current);
         ++depth) {
        name = ownDataString(ctx, current, "name");
        if (!name.empty()) {
            break;
        }
        JSValue proto = JS_GetPrototype(ctx, current);
        JS_FreeValue(ctx, current);
        current = proto;
        if (JS_IsException(current)) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            current = JS_NULL;
        }
    }
    JS_FreeValue(ctx, current);
    return name;
}

/// Text of a thrown non-Error value without running user code: primitives as themselves, objects
/// as a fixed text.
std::string describeThrown(JSContext* ctx, JSValueConst value) {
    if (JS_IsObject(value)) {
        return "Uncaught exception (non-Error object)";
    }
    size_t len = 0;
    const char* chars = JS_ToCStringLen(ctx, &len, value); // primitives only: runs no user code
    if (chars == nullptr) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return "Uncaught exception";
    }
    std::string out(chars, std::min<std::size_t>(len, kMaxConsoleLineBytes));
    JS_FreeCString(ctx, chars);
    capUtf8(out, kMaxConsoleLineBytes);
    return "Uncaught " + out;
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

std::string memoryMessage(const ScriptLimits& limits) {
    return "Script ran out of memory (" +
           std::to_string(limits.memoryBytes / (std::size_t{1024} * 1024)) + " MB limit)";
}

/// The error for a run stopped by a limit or by Cancel, or nullopt when none applies.
std::optional<ScriptError> limitError(const RunState& state, const ScriptLimits& limits) {
    ScriptError error;
    error.origin = state.source->origin;
    if (state.stop == Stop::Timeout) {
        error.message = "Script stopped after " + detail::formatSeconds(limits.wallTime) +
                        " s (limit in Tools \xE2\x80\xBA Preferences)";
    } else if (state.stop == Stop::Cancelled) {
        error.message = "Cancelled";
    } else if (state.outOfMemory) {
        error.message = memoryMessage(limits);
    } else {
        return std::nullopt;
    }
    return error;
}

/// Lets the allocator ignore time, cancel and the memory limit (plus 1 MiB) while the error is
/// described; no user code runs then.
void beginDescribing(RunState& state) {
    state.describing = true;
    state.heapLimit += std::size_t{1024} * 1024;
}

/// Describes the thrown value @p exc (not consumed) as a ScriptError.
ScriptError describeError(JSContext* ctx, JSValue exc, RunState& state,
                          const ScriptLimits& limits) {
    if (auto limit = limitError(state, limits)) {
        return *std::move(limit);
    }
    ScriptError error;
    error.origin = state.source->origin;
    if (JS_IsError(exc)) {
        const std::string name = errorName(ctx, exc);
        const std::string msg = ownDataString(ctx, exc, "message");
        const std::string stack = errorStack(ctx, exc, state);
        if (name == "RangeError" && msg == "Maximum call stack size exceeded") {
            error.message = "InternalError: stack overflow";
        } else {
            error.message = name.empty() ? msg : (msg.empty() ? name : name + ": " + msg);
        }
        error.line = lineFromStack(stack, state.source->fileName);
    } else {
        error.message = describeThrown(ctx, exc);
    }
    return error;
}

/// Turns the pending exception of @p ctx into a ScriptError.
ScriptError takeError(JSContext* ctx, RunState& state, const ScriptLimits& limits) {
    beginDescribing(state);
    JSValue exc = JS_GetException(ctx);
    ScriptError error = describeError(ctx, exc, state, limits);
    JS_FreeValue(ctx, exc);
    return error;
}

} // namespace

namespace detail {

bool setHostBytes(JSContext* ctx, std::size_t bytes) {
    RunState& state = *stateOf(ctx);
    if (bytes > state.hostBytes &&
        (bytes > state.heapLimit || state.heapUsed > state.heapLimit - bytes)) {
        state.outOfMemory = true;
        return false;
    }
    state.hostBytes = bytes;
    return true;
}

JSValue throwOutOfMemory(JSContext* ctx) {
    stateOf(ctx)->outOfMemory = true;
    return JS_ThrowOutOfMemory(ctx);
}

std::string formatSeconds(std::chrono::milliseconds ms) {
    const long long tenths = (ms.count() + 50) / 100;
    std::string out = std::to_string(tenths / 10);
    if (tenths % 10 != 0) {
        out += '.';
        out += static_cast<char>('0' + tenths % 10);
    }
    return out;
}

ScriptRun runScript(const ScriptSource& source, const ScriptLimits& limits,
                    const CancelCheck& cancelled,
                    const std::function<bool(JSContext*)>& installApi) {
    RunState state;
    state.source = &source;
    state.cancelled = &cancelled;
    state.deadline = std::chrono::steady_clock::now() + limits.wallTime;

    if (!isValidUtf8(source.code)) {
        state.result.error = ScriptError{
            .origin = source.origin, .message = source.fileName + " is not valid UTF-8", .line = 0};
        return std::move(state.result);
    }

    state.heapLimit = limits.memoryBytes;
    const JSMallocFunctions funcs{hostCalloc, hostMalloc, hostFree, hostRealloc, hostUsableSize};
    JSRuntime* rt = JS_NewRuntime2(&funcs, &state);
    if (rt == nullptr) {
        state.result.error = ScriptError{
            .origin = source.origin, .message = "Could not start the script engine", .line = 0};
        return std::move(state.result);
    }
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

    captureStackGetter(ctx, state);
    installConsole(ctx);
    bool failed = false;
    JSValue value = JS_UNDEFINED;
    if (installApi && !installApi(ctx)) {
        failed = true;
        state.result.error = limitError(state, limits);
        if (!state.result.error) {
            state.result.error = ScriptError{
                .origin = source.origin, .message = "Could not set up the script API", .line = 0};
        }
    } else {
        value = JS_Eval(ctx, source.code.data(), source.code.size(), source.fileName.c_str(),
                        JS_EVAL_TYPE_GLOBAL);
        failed = JS_IsException(value);
    }
    JS_FreeValue(ctx, value);

    // Promise jobs: until none are left, an error, or a limit.
    while (!failed && JS_IsJobPending(rt)) {
        if (shouldStop(state)) {
            state.result.error = limitError(state, limits);
            failed = true;
            break;
        }
        JSContext* jobCtx = nullptr;
        if (JS_ExecutePendingJob(rt, &jobCtx) < 0) {
            failed = true;
        }
    }

    if (failed && !state.result.error) {
        state.result.error = takeError(ctx, state, limits);
    }

    if (!failed && state.outOfMemory) {
        // The script caught the out-of-memory error and went on: its state is not trustworthy.
        state.result.error = limitError(state, limits);
    } else if (!failed && !state.unhandled.empty()) {
        beginDescribing(state);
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
    JS_FreeValue(ctx, state.stackGetter);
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
