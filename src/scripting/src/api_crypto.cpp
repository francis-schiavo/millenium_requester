#include "api_internal.h"
#include "host_guard.h"
#include "mr/core/digest.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <quickjs.h>
#include <random>
#include <string>

namespace mr::scripting::detail {
namespace {

using core::Algorithm;
using core::base64Decode;
using core::base64Encode;
using core::digest;
using core::hmac;
using core::toHex;

enum Fn : std::uint8_t { Hash, Hmac, Uuid, B64Encode, B64Decode };

std::string randomUuid() {
    std::random_device rd;
    std::array<unsigned char, 16> b{};
    for (std::size_t i = 0; i < b.size(); i += 4) {
        const std::uint32_t r = rd();
        for (std::size_t k = 0; k < 4; ++k) {
            b.at(i + k) = static_cast<unsigned char>((r >> (8U * k)) & 0xFFU);
        }
    }
    b[6] = static_cast<unsigned char>((b[6] & 0x0FU) | 0x40U);
    b[8] = static_cast<unsigned char>((b[8] & 0x3FU) | 0x80U);
    const std::string hex = toHex(std::string_view(reinterpret_cast<const char*>(b.data()), 16));
    return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" +
           hex.substr(16, 4) + "-" + hex.substr(20, 12);
}

bool algorithmArg(JSContext* ctx, JSValueConst v, Algorithm& out) {
    int32_t n = 0;
    if (JS_ToInt32(ctx, &n, v) < 0) {
        return false;
    }
    out = static_cast<Algorithm>(n);
    return true;
}

JSValue hostFnImpl(JSContext* ctx, int argc, JSValueConst* argv, int magic) {
    if (magic == Uuid) {
        return newString(ctx, randomUuid());
    }
    Algorithm algorithm = Algorithm::Md5;
    std::string a;
    std::string b;
    switch (magic) {
    case Hash:
        if (argc < 2 || !algorithmArg(ctx, argv[0], algorithm) || !argString(ctx, argv[1], a)) {
            return JS_EXCEPTION;
        }
        return newString(ctx, toHex(digest(algorithm, a)));
    case Hmac:
        if (argc < 3 || !algorithmArg(ctx, argv[0], algorithm) || !argString(ctx, argv[1], a) ||
            !argString(ctx, argv[2], b)) {
            return JS_EXCEPTION;
        }
        return newString(ctx, toHex(hmac(algorithm, a, b)));
    case B64Encode:
        if (argc < 1 || !argString(ctx, argv[0], a)) {
            return JS_EXCEPTION;
        }
        return newString(ctx, base64Encode(a));
    default: {
        if (argc < 1 || !argString(ctx, argv[0], a)) {
            return JS_EXCEPTION;
        }
        const std::optional<std::string> decoded = base64Decode(a);
        return decoded ? newString(ctx, *decoded) : JS_UNDEFINED;
    }
    }
}

JSValue hostFn(JSContext* ctx, JSValueConst /*thisVal*/, int argc, JSValueConst* argv, int magic) {
    return guardHost(ctx, [&] { return hostFnImpl(ctx, argc, argv, magic); });
}

} // namespace

void addCryptoHost(JSContext* ctx, JSValueConst host) {
    const std::array<const char*, 5> names = {"hash", "hmac", "uuid", "b64Encode", "b64Decode"};
    for (std::size_t i = 0; i < names.size(); ++i) {
        JS_SetPropertyStr(ctx, host, names.at(i),
                          JS_NewCFunctionMagic(ctx, hostFn, names.at(i), 3, JS_CFUNC_generic_magic,
                                               static_cast<int>(i)));
    }
}

const char* const kCryptoGlue = R"JS(
const algorithms = {md5: 0, sha1: 1, sha256: 2, sha512: 3};
const algorithmOf = (name) => {
  const key = typeof name === 'string' ? name.toLowerCase() : '';
  if (!Object.prototype.hasOwnProperty.call(algorithms, key)) {
    throw new TypeError('unknown algorithm');
  }
  return algorithms[key];
};
const str = (v, what) => {
  if (typeof v !== 'string') throw new TypeError(what + ' must be a string');
  return v;
};
const hasher = (name) => (text) => h.hash(algorithms[name], str(text, 'text'));
globalThis.crypto = Object.freeze({
  md5: hasher('md5'),
  sha1: hasher('sha1'),
  sha256: hasher('sha256'),
  sha512: hasher('sha512'),
  hmac(algorithm, key, text) { return h.hmac(algorithmOf(algorithm), str(key, 'key'), str(text, 'text')); },
  randomUUID() { return h.uuid(); },
});
globalThis.base64 = Object.freeze({
  encode(text) { return h.b64Encode(str(text, 'text')); },
  decode(text) {
    const out = h.b64Decode(str(text, 'text'));
    if (out === undefined) throw new Error('invalid base64');
    return out;
  },
});
)JS";

} // namespace mr::scripting::detail
