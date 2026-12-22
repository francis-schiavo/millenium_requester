#pragma once

#include <new>
#include <quickjs.h>
#include <utility>

namespace mr::scripting::detail {

/// Marks the run of @p ctx out of memory and throws the engine's out-of-memory error; the run then
/// ends with `Script ran out of memory (N MB limit)` even when the script catches it.
JSValue throwOutOfMemory(JSContext* ctx);

/// Runs @p body (a host function body returning a JSValue) and turns any C++ exception into a
/// JavaScript one: `std::bad_alloc` into the memory-limit error, anything else into an
/// InternalError. Exceptions must never cross the engine's C frames.
template <class Body> JSValue guardHost(JSContext* ctx, Body&& body) noexcept {
    try {
        return std::forward<Body>(body)();
    } catch (const std::bad_alloc&) {
        return throwOutOfMemory(ctx);
    } catch (...) {
        return JS_ThrowInternalError(ctx, "host function failed");
    }
}

} // namespace mr::scripting::detail
