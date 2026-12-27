#include "mr/scripting/script.h"

#include "host_guard.h"
#include "script_detail.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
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
    /// The run's runtime, for `JS_IsCompiling` (patched in by cmake/patch_quickjs.cmake).
    JSRuntime* runtime = nullptr;
    /// Set once the compiled script starts to run. Only then, and never while QuickJS compiles
    /// (`eval`, the Function constructors), may the allocator refuse for time or cancel: unpatched,
    /// QuickJS's compiler does not survive a refused allocation (cmake/patch_quickjs.cmake).
    bool running = false;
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
    if (state.running && state.stop == Stop::None && !state.outOfMemory && !state.describing) {
        // Time and cancel: refuse once, when first noticed while the script runs (not while the
        // engine starts, the API is set up or code is compiled). Afterwards allocations must
        // succeed so the engine can build its uncatchable "interrupted" error.
        constexpr std::size_t kCheckEvery = 64;
        if (++state.allocCount % kCheckEvery == 0 && !JS_IsCompiling(state.runtime) &&
            shouldStop(state)) {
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

/// Writes JSON text for a thrown value made only of plain data, the way `JSON.stringify` would,
/// without running user code: no getters, proxies, `toJSON` or class instances are touched.
class PlainJson {
  public:
    explicit PlainJson(JSContext* ctx) : ctx_(ctx) {
        JSValue object = JS_NewObject(ctx);
        JSValue array = JS_NewArray(ctx);
        if (!JS_IsException(object) && !JS_IsException(array)) {
            objectClass_ = JS_GetClassID(object);
            objectProto_ = JS_GetPrototype(ctx, object);
            arrayProto_ = JS_GetPrototype(ctx, array);
        }
        JS_FreeValue(ctx, object);
        JS_FreeValue(ctx, array);
        clearException();
    }
    PlainJson(const PlainJson&) = delete;
    PlainJson& operator=(const PlainJson&) = delete;
    ~PlainJson() {
        JS_FreeValue(ctx_, objectProto_);
        JS_FreeValue(ctx_, arrayProto_);
    }

    /// JSON text of @p value, or nullopt when it is not plain data (or has a cycle or a bigint).
    std::optional<std::string> write(JSValueConst value) {
        if (!JS_IsObject(objectProto_) || !JS_IsObject(arrayProto_) ||
            hasOwn(objectProto_, "toJSON") || hasOwn(arrayProto_, "toJSON")) {
            return std::nullopt;
        }
        JSValue arrayProtoProto = JS_GetPrototype(ctx_, arrayProto_);
        const bool plainChain = JS_IsObject(arrayProtoProto) &&
                                JS_VALUE_GET_PTR(arrayProtoProto) == JS_VALUE_GET_PTR(objectProto_);
        JS_FreeValue(ctx_, arrayProtoProto);
        clearException();
        if (!plainChain || !writeValue(value)) {
            return std::nullopt;
        }
        return std::move(out_);
    }

  private:
    static constexpr std::size_t kMaxValues = 10'000;
    static constexpr std::size_t kMaxDepth = 64;

    void clearException() {
        if (JS_HasException(ctx_)) {
            JS_FreeValue(ctx_, JS_GetException(ctx_));
        }
    }

    bool hasOwn(JSValueConst obj, const char* name) {
        const JSAtom atom = JS_NewAtom(ctx_, name);
        JSPropertyDescriptor desc{};
        const int found = JS_GetOwnProperty(ctx_, &desc, obj, atom);
        JS_FreeAtom(ctx_, atom);
        if (found > 0) {
            JS_FreeValue(ctx_, desc.value);
            JS_FreeValue(ctx_, desc.getter);
            JS_FreeValue(ctx_, desc.setter);
        }
        clearException();
        return found != 0; // an error counts as present: not plain
    }

    bool sameObject(JSValueConst a, JSValueConst b) {
        return JS_IsObject(a) && JS_IsObject(b) && JS_VALUE_GET_PTR(a) == JS_VALUE_GET_PTR(b);
    }

    /// Appends @p chars as a JSON string; lone surrogates (3-byte CESU form) become `\uXXXX`.
    void writeString(const char* chars, std::size_t len) {
        static constexpr std::string_view kHex = "0123456789abcdef";
        const auto hex4 = [&](unsigned code) {
            out_ += "\\u";
            for (int shift = 12; shift >= 0; shift -= 4) {
                out_ += kHex[(code >> static_cast<unsigned>(shift)) & 0xFU];
            }
        };
        out_ += '"';
        for (std::size_t i = 0; i < len && out_.size() <= kMaxConsoleLineBytes; ++i) {
            const auto c = static_cast<unsigned char>(chars[i]);
            const auto next = [&](std::size_t k) {
                return i + k < len ? static_cast<unsigned char>(chars[i + k]) : 0U;
            };
            if (c == '"' || c == '\\') {
                out_ += '\\';
                out_ += static_cast<char>(c);
            } else if (c == '\n') {
                out_ += "\\n";
            } else if (c == '\r') {
                out_ += "\\r";
            } else if (c == '\t') {
                out_ += "\\t";
            } else if (c == '\b') {
                out_ += "\\b";
            } else if (c == '\f') {
                out_ += "\\f";
            } else if (c < 0x20U) {
                hex4(c);
            } else if (c == 0xEDU && next(1) >= 0xA0U && next(1) <= 0xBFU && i + 2 < len) {
                hex4(0xD000U | ((next(1) & 0x3FU) << 6U) | (next(2) & 0x3FU));
                i += 2;
            } else {
                out_ += static_cast<char>(c);
            }
        }
        out_ += '"';
    }

    /// Appends the text of a primitive @p value; false for a bigint (JSON refuses it).
    bool primitive(JSValueConst value) {
        if (JS_IsNull(value)) {
            out_ += "null";
        } else if (JS_IsBool(value)) {
            out_ += JS_ToBool(ctx_, value) != 0 ? "true" : "false";
        } else if (JS_IsNumber(value)) {
            double number = 0;
            if (JS_ToFloat64(ctx_, &number, value) != 0 || !std::isfinite(number)) {
                clearException();
                out_ += "null";
                return true;
            }
            size_t len = 0;
            const char* chars = JS_ToCStringLen(ctx_, &len, value); // a number: no user code
            if (chars == nullptr) {
                clearException();
                return false;
            }
            out_.append(chars, len);
            JS_FreeCString(ctx_, chars);
        } else if (JS_IsString(value)) {
            size_t len = 0;
            const char* chars = JS_ToCStringLen(ctx_, &len, value);
            if (chars == nullptr) {
                clearException();
                return false;
            }
            writeString(chars, len);
            JS_FreeCString(ctx_, chars);
        } else {
            return false;
        }
        return true;
    }

    /// True for values JSON leaves out of objects (and writes as null in arrays).
    bool skipped(JSValueConst value) {
        return JS_IsUndefined(value) || JS_IsSymbol(value) ||
               (JS_IsObject(value) && JS_IsFunction(ctx_, value) && !JS_IsProxy(value));
    }

    /// The data value of own property @p atom of @p obj; nullopt when absent, an accessor or an
    /// error. The returned value is owned.
    std::optional<JSValue> dataProperty(JSValueConst obj, JSAtom atom) {
        JSPropertyDescriptor desc{};
        const int found = JS_GetOwnProperty(ctx_, &desc, obj, atom);
        if (found <= 0) {
            clearException();
            return std::nullopt;
        }
        JS_FreeValue(ctx_, desc.getter);
        JS_FreeValue(ctx_, desc.setter);
        if ((desc.flags & JS_PROP_GETSET) != 0) {
            JS_FreeValue(ctx_, desc.value);
            return std::nullopt;
        }
        return desc.value;
    }

    bool writeValue(JSValueConst value) {
        if (++values_ > kMaxValues || out_.size() > kMaxConsoleLineBytes) {
            return out_.size() > kMaxConsoleLineBytes; // past the line cap: the rest is cut
        }
        if (!JS_IsObject(value)) {
            return primitive(value);
        }
        if (JS_IsProxy(value) || stack_.size() >= kMaxDepth ||
            std::ranges::any_of(stack_,
                                [&](const void* p) { return p == JS_VALUE_GET_PTR(value); }) ||
            hasOwn(value, "toJSON")) {
            return false;
        }
        JSValue proto = JS_GetPrototype(ctx_, value);
        clearException();
        const bool isArray = JS_IsArray(value);
        const bool plain = isArray ? sameObject(proto, arrayProto_)
                                   : (JS_GetClassID(value) == objectClass_ &&
                                      (JS_IsNull(proto) || sameObject(proto, objectProto_)));
        JS_FreeValue(ctx_, proto);
        if (!plain) {
            return false;
        }
        stack_.push_back(JS_VALUE_GET_PTR(value));
        const bool ok = isArray ? array(value) : object(value);
        stack_.pop_back();
        return ok;
    }

    bool array(JSValueConst value) {
        const JSAtom lengthAtom = JS_NewAtom(ctx_, "length");
        const std::optional<JSValue> lengthValue = dataProperty(value, lengthAtom);
        JS_FreeAtom(ctx_, lengthAtom);
        std::uint32_t length = 0;
        if (!lengthValue || JS_ToUint32(ctx_, &length, *lengthValue) != 0) {
            clearException();
            if (lengthValue) {
                JS_FreeValue(ctx_, *lengthValue);
            }
            return false;
        }
        JS_FreeValue(ctx_, *lengthValue);
        out_ += '[';
        for (std::uint32_t i = 0; i < length; ++i) {
            if (out_.size() > kMaxConsoleLineBytes) {
                return true;
            }
            if (i > 0) {
                out_ += ',';
            }
            const JSAtom atom = JS_NewAtomUInt32(ctx_, i);
            const std::optional<JSValue> element = dataProperty(value, atom);
            JS_FreeAtom(ctx_, atom);
            if (!element) {
                return false; // a hole (read through the prototypes) or an accessor
            }
            bool ok = true;
            if (skipped(*element)) {
                out_ += "null";
            } else {
                ok = writeValue(*element);
            }
            JS_FreeValue(ctx_, *element);
            if (!ok) {
                return false;
            }
        }
        out_ += ']';
        return true;
    }

    bool object(JSValueConst value) {
        JSPropertyEnum* names = nullptr;
        std::uint32_t count = 0;
        if (JS_GetOwnPropertyNames(ctx_, &names, &count, value,
                                   JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) != 0) {
            clearException();
            return false;
        }
        bool ok = true;
        bool first = true;
        out_ += '{';
        for (std::uint32_t i = 0; ok && i < count && out_.size() <= kMaxConsoleLineBytes; ++i) {
            const std::optional<JSValue> member = dataProperty(value, names[i].atom);
            if (!member) {
                ok = false;
                break;
            }
            if (!skipped(*member)) {
                size_t len = 0;
                const char* key = JS_AtomToCStringLen(ctx_, &len, names[i].atom);
                if (key == nullptr) {
                    clearException();
                    ok = false;
                } else {
                    out_ += first ? "" : ",";
                    first = false;
                    writeString(key, len);
                    JS_FreeCString(ctx_, key);
                    out_ += ':';
                    ok = writeValue(*member);
                }
            } else if (++values_ > kMaxValues) {
                ok = false; // left out of the text, but still counted: the walk stays bounded
            }
            JS_FreeValue(ctx_, *member);
        }
        JS_FreePropertyEnum(ctx_, names, count);
        out_ += '}';
        return ok;
    }

    JSContext* ctx_;
    JSClassID objectClass_ = 0;
    JSValue objectProto_ = JS_UNDEFINED;
    JSValue arrayProto_ = JS_UNDEFINED;
    std::vector<const void*> stack_;
    std::size_t values_ = 0;
    std::string out_;
};

/// Message for a thrown (or, with @p rejection, rejected) non-Error value without running user
/// code: primitives as themselves, plain data as JSON, other objects as a fixed text.
std::string describeThrown(JSContext* ctx, JSValueConst value, bool rejection) {
    const std::string prefix = rejection ? "Unhandled promise rejection: " : "Uncaught ";
    std::string out;
    if (JS_IsObject(value)) {
        std::optional<std::string> json;
        try {
            json = PlainJson(ctx).write(value);
        } catch (const std::bad_alloc&) {
            json.reset();
        }
        if (!json) {
            return prefix + (rejection ? "(non-Error object)" : "exception (non-Error object)");
        }
        out = std::move(*json);
    } else {
        size_t len = 0;
        const char* chars = JS_ToCStringLen(ctx, &len, value); // primitives only: runs no user code
        if (chars == nullptr) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return prefix + (rejection ? "(unreadable value)" : "exception");
        }
        out.assign(chars, std::min<std::size_t>(len, kMaxConsoleLineBytes));
        JS_FreeCString(ctx, chars);
    }
    capUtf8(out, kMaxConsoleLineBytes);
    return prefix + out;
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

/// Describes the thrown (or, with @p rejection, rejected) value @p exc (not consumed) as a
/// ScriptError.
ScriptError describeError(JSContext* ctx, JSValue exc, RunState& state, const ScriptLimits& limits,
                          bool rejection = false) {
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
        error.message = describeThrown(ctx, exc, rejection);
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
    state.runtime = rt;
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
                        JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        if (!JS_IsException(value)) {
            state.running = true;
            value = JS_EvalFunction(ctx, value); // consumes the compiled function
        }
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
        state.result.error =
            describeError(ctx, state.unhandled.front().second, state, limits, true);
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
