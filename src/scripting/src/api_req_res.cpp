#include "api_internal.h"
#include "host_guard.h"
#include "mr/core/model.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <quickjs.h>
#include <string>
#include <string_view>
#include <vector>

namespace mr::scripting::detail {
namespace {

enum Fn : std::uint8_t {
    GetMethod,
    SetMethod,
    GetUrl,
    SetUrl,
    HeaderGet,
    HeaderSet,
    HeaderRemove,
    HeaderAll,
    BodyGet,
    BodySet,
    ResStatus,
    ResReason,
    ResHeaderGet,
    ResHeaderAll,
    ResBody,
    ResTime,
    ResTimings,
    FnCount
};

constexpr std::array<const char*, FnCount> kNames{
    "getMethod",    "setMethod",    "getUrl",  "setUrl",  "headerGet", "headerSet",
    "headerRemove", "headerAll",    "bodyGet", "bodySet", "resStatus", "resReason",
    "resHeaderGet", "resHeaderAll", "resBody", "resTime", "resTimings"};

std::string formEncode(std::string_view text) {
    static constexpr std::string_view kHex = "0123456789ABCDEF";
    std::string out;
    for (const char c : text) {
        const auto b = static_cast<unsigned char>(c);
        const bool plain = (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') ||
                           (b >= '0' && b <= '9') || b == '-' || b == '.' || b == '_' || b == '~';
        if (plain) {
            out += c;
        } else {
            out += '%';
            out += kHex[b >> 4U];
            out += kHex[b & 0x0FU];
        }
    }
    return out;
}

JSValue headerObject(JSContext* ctx, const core::Header& h) {
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "name", newString(ctx, h.name));
    JS_SetPropertyStr(ctx, o, "value", newString(ctx, h.value));
    return o;
}

JSValue requestHeader(JSContext* ctx, ApiState& st, int fn, const std::string& name,
                      const std::string& value) {
    auto& headers = st.request.headers;
    if (fn == HeaderGet) {
        for (const auto& h : headers) {
            if (h.enabled && iequals(h.name, name)) {
                return newString(ctx, h.value);
            }
        }
        return JS_UNDEFINED;
    }
    std::size_t firstAt = headers.size();
    std::int64_t delta = fn == HeaderSet ? entryBytes(name.size(), value.size()) : 0;
    for (std::size_t i = 0; i < headers.size(); ++i) {
        if (iequals(headers[i].name, name)) {
            firstAt = std::min(firstAt, i);
            delta -= entryBytes(headers[i].name.size(), headers[i].value.size());
        }
    }
    if (!chargeHost(ctx, st, delta)) {
        return throwOutOfMemory(ctx);
    }
    const auto removed =
        std::erase_if(headers, [&](const core::Header& h) { return iequals(h.name, name); });
    if (fn == HeaderSet) {
        const core::Header row{.name = name, .value = value, .enabled = true};
        if (removed > 0) {
            headers.insert(headers.begin() + static_cast<std::ptrdiff_t>(firstAt), row);
        } else {
            headers.push_back(row);
        }
    }
    return JS_UNDEFINED;
}

JSValue requestBody(JSContext* ctx, ApiState& st, int fn, const std::string& text) {
    core::Body& body = st.request.body;
    if (fn == BodyGet) {
        switch (body.kind) {
        case core::BodyKind::Json:
        case core::BodyKind::Raw:
            return newString(ctx, body.text);
        case core::BodyKind::Form: {
            std::string out;
            for (const auto& f : body.fields) {
                if (!f.enabled || f.name.empty()) {
                    continue;
                }
                if (!out.empty()) {
                    out += '&';
                }
                out += formEncode(f.name) + '=' + formEncode(f.value);
            }
            return newString(ctx, out);
        }
        default:
            return JS_NULL;
        }
    }
    // What the host keeps for the body before and after the change.
    std::int64_t delta =
        static_cast<std::int64_t>(text.size()) - static_cast<std::int64_t>(body.text.size());
    if (body.kind != core::BodyKind::Json) {
        for (const auto& f : body.fields) {
            delta -= entryBytes(f.name.size() + f.contentType.size(), f.value.size());
        }
    }
    if (!chargeHost(ctx, st, delta)) {
        return throwOutOfMemory(ctx);
    }
    if (body.kind != core::BodyKind::Json) {
        if (body.kind == core::BodyKind::None) {
            body.contentType = "text/plain";
        } else if (body.kind == core::BodyKind::Form) {
            body.contentType = "application/x-www-form-urlencoded";
        }
        body.kind = core::BodyKind::Raw;
        body.fields.clear();
    }
    body.text = text;
    return JS_UNDEFINED;
}

JSValue responseValue(JSContext* ctx, ApiState& st, int fn, const std::string& name) {
    const core::Response& r = *st.response;
    const auto ms = [](std::chrono::microseconds us) {
        return static_cast<double>(us.count()) / 1000.0;
    };
    switch (fn) {
    case ResStatus:
        return JS_NewInt32(ctx, r.status);
    case ResReason:
        return newString(ctx, r.reason);
    case ResHeaderGet: {
        std::string joined;
        bool any = false;
        for (const auto& h : r.headers) {
            if (iequals(h.name, name)) {
                joined += any ? ", " : "";
                joined += h.value;
                any = true;
            }
        }
        return any ? newString(ctx, joined) : JS_UNDEFINED;
    }
    case ResHeaderAll: {
        JSValue arr = JS_NewArray(ctx);
        std::uint32_t i = 0;
        for (const auto& h : r.headers) {
            JS_SetPropertyUint32(ctx, arr, i++, headerObject(ctx, h));
        }
        return arr;
    }
    case ResBody:
        // Counts bytes: a JS string takes 1 or 2 bytes per character; refuse what cannot fit
        // comfortably instead of letting the allocator hit the memory limit (which would end the
        // run).
        if (r.body.size() > st.memoryBytes / 2) {
            return JS_NULL;
        }
        return newString(ctx, r.body);
    case ResTime:
        return JS_NewFloat64(ctx, ms(r.timings.total));
    default: {
        JSValue o = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, o, "dns", JS_NewFloat64(ctx, ms(r.timings.dns)));
        JS_SetPropertyStr(ctx, o, "connect", JS_NewFloat64(ctx, ms(r.timings.connect)));
        JS_SetPropertyStr(ctx, o, "tls", JS_NewFloat64(ctx, ms(r.timings.tls)));
        JS_SetPropertyStr(ctx, o, "firstByte", JS_NewFloat64(ctx, ms(r.timings.firstByte)));
        JS_SetPropertyStr(ctx, o, "total", JS_NewFloat64(ctx, ms(r.timings.total)));
        return o;
    }
    }
}

/// Charges the host for replacing @p old with @p text, then replaces it.
JSValue replaceText(JSContext* ctx, ApiState& st, std::string& old, const std::string& text) {
    if (!chargeHost(ctx, st,
                    static_cast<std::int64_t>(text.size()) -
                        static_cast<std::int64_t>(old.size()))) {
        return throwOutOfMemory(ctx);
    }
    old = text;
    return JS_UNDEFINED;
}

JSValue hostFnImpl(JSContext* ctx, int argc, JSValueConst* argv, int magic) {
    ApiState& st = apiState();
    std::string a;
    std::string b;
    if (argc > 0 && !argString(ctx, argv[0], a)) {
        return JS_EXCEPTION;
    }
    if (argc > 1 && !argString(ctx, argv[1], b)) {
        return JS_EXCEPTION;
    }
    switch (magic) {
    case GetMethod:
        return newString(ctx, st.request.method);
    case SetMethod:
        return replaceText(ctx, st, st.request.method, a);
    case GetUrl:
        return newString(ctx, st.request.url);
    case SetUrl:
        return replaceText(ctx, st, st.request.url, a);
    case HeaderGet:
    case HeaderSet:
    case HeaderRemove:
        return requestHeader(ctx, st, magic, a, b);
    case HeaderAll: {
        JSValue arr = JS_NewArray(ctx);
        std::uint32_t i = 0;
        for (const auto& h : st.request.headers) {
            if (h.enabled) {
                JS_SetPropertyUint32(ctx, arr, i++, headerObject(ctx, h));
            }
        }
        return arr;
    }
    case BodyGet:
    case BodySet:
        return requestBody(ctx, st, magic, a);
    default:
        return responseValue(ctx, st, magic, a);
    }
}

JSValue hostFn(JSContext* ctx, JSValueConst /*thisVal*/, int argc, JSValueConst* argv, int magic) {
    return guardHost(ctx, [&] { return hostFnImpl(ctx, argc, argv, magic); });
}

} // namespace

void addReqResHost(JSContext* ctx, JSValueConst host) {
    for (int i = 0; i < FnCount; ++i) {
        const char* name = kNames.at(static_cast<std::size_t>(i));
        JS_SetPropertyStr(ctx, host, name,
                          JS_NewCFunctionMagic(ctx, hostFn, name, 2, JS_CFUNC_generic_magic, i));
    }
}

const char* const kReqResGlue = R"JS(
const ro = () => { throw new TypeError('req is read-only in tests'); };
const str = (v) => String(v);
const req = {};
Object.defineProperty(req, 'method', {
  enumerable: true,
  get() { return h.getMethod(); },
  set(v) { if (inTests) ro(); h.setMethod(str(v)); },
});
Object.defineProperty(req, 'url', {
  enumerable: true,
  get() { return h.getUrl(); },
  set(v) { if (inTests) ro(); h.setUrl(str(v)); },
});
req.headers = Object.freeze({
  get(name) { return h.headerGet(str(name)); },
  set(name, value) { if (inTests) ro(); h.headerSet(str(name), str(value)); },
  remove(name) { if (inTests) ro(); h.headerRemove(str(name)); },
  all() { return h.headerAll(); },
});
req.body = Object.freeze({
  get() { return h.bodyGet(); },
  set(text) { if (inTests) ro(); h.bodySet(str(text)); },
});
globalThis.req = req;
if (inTests) {
  let bodyText;
  let haveBody = false;
  const getBody = () => {
    if (!haveBody) {
      const b = h.resBody();
      if (b === null) throw new Error('response body is too large for the script memory limit');
      bodyText = b;
      haveBody = true;
    }
    return bodyText;
  };
  const res = {
    status: h.resStatus(),
    statusText: h.resReason(),
    time: h.resTime(),
    timings: h.resTimings(),
    headers: Object.freeze({
      get(name) { return h.resHeaderGet(str(name)); },
      all() { return h.resHeaderAll(); },
    }),
    json() { return JSON.parse(getBody()); },
  };
  Object.defineProperty(res, 'body', { enumerable: true, get: getBody });
  globalThis.res = res;
}
)JS";

} // namespace mr::scripting::detail
