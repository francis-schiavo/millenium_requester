#include "api_internal.h"
#include "host_guard.h"
#include "mr/core/functions.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <quickjs.h>
#include <string>
#include <utility>
#include <vector>

namespace mr::scripting::detail {
namespace {

enum Fn : std::uint8_t { Uuidv4, ParentDir, Timestamp };

constexpr std::array<const char*, 3> kNames = {"Uuidv4", "ParentDir", "Timestamp"};

/// Largest number a function argument may be (the call grammar's `[0-9]{1,9}`).
constexpr double kMaxNumberArg = 999999999.0;

/// Converts one JS argument. Strings stay strings, non-negative integers up to 999999999 become
/// numbers; anything else becomes an argument of the wrong kind for @p magic, so the function
/// answers with its own "takes ..." reason. Returns false (exception pending) on a conversion
/// failure.
bool convertArg(JSContext* ctx, JSValueConst v, int magic, core::FunctionArg& out) {
    if (JS_IsString(v)) {
        std::string s;
        if (!argString(ctx, v, s)) {
            return false;
        }
        out = std::move(s);
        return true;
    }
    if (JS_IsNumber(v)) {
        double d = 0;
        if (JS_ToFloat64(ctx, &d, v) < 0) {
            return false;
        }
        if (d >= 0 && d <= kMaxNumberArg &&
            d == static_cast<double>(static_cast<std::int64_t>(d))) {
            out = static_cast<std::int64_t>(d);
            return true;
        }
    }
    if (magic == ParentDir) {
        out = std::string();
    } else {
        out = static_cast<std::int64_t>(-1);
    }
    return true;
}

JSValue hostFnImpl(JSContext* ctx, int argc, JSValueConst* argv, int magic) {
    core::FunctionCall call;
    call.name = kNames.at(static_cast<std::size_t>(magic));
    for (int i = 0; i < argc; ++i) {
        core::FunctionArg arg;
        if (!convertArg(ctx, argv[i], magic, arg)) {
            return JS_EXCEPTION;
        }
        call.args.push_back(std::move(arg));
    }
    const core::FunctionResult result = core::evaluateFunction(call, apiState().functions);
    if (!result.value) {
        return JS_ThrowPlainError(ctx, "%s", result.error.c_str());
    }
    return newString(ctx, *result.value);
}

JSValue hostFn(JSContext* ctx, JSValueConst /*thisVal*/, int argc, JSValueConst* argv, int magic) {
    return guardHost(ctx, [&] { return hostFnImpl(ctx, argc, argv, magic); });
}

} // namespace

void addFunctionsHost(JSContext* ctx, JSValueConst host) {
    for (std::size_t i = 0; i < kNames.size(); ++i) {
        JS_SetPropertyStr(ctx, host, kNames.at(i),
                          JS_NewCFunctionMagic(ctx, hostFn, kNames.at(i), 1, JS_CFUNC_generic_magic,
                                               static_cast<int>(i)));
    }
}

const char* const kFunctionsGlue = R"JS(
globalThis.Uuidv4 = Object.freeze(h.Uuidv4);
globalThis.ParentDir = Object.freeze(h.ParentDir);
globalThis.Timestamp = Object.freeze(h.Timestamp);
)JS";

} // namespace mr::scripting::detail
