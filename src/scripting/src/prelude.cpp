#include "api_internal.h"
#include "host_guard.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <quickjs.h>
#include <string>
#include <utility>

namespace mr::scripting::detail {
namespace {

enum Fn : std::uint8_t { Begin, End };

/// More tests than this in one run are refused (the results list lives outside the script heap).
constexpr std::size_t kMaxTests = 10000;
constexpr std::size_t kMaxNameBytes = 1000;
constexpr std::size_t kMaxMessageBytes = 4000;

/// Cuts @p text to at most @p maxBytes without splitting a UTF-8 sequence.
void cutUtf8(std::string& text, std::size_t maxBytes) {
    if (text.size() <= maxBytes) {
        return;
    }
    std::size_t end = maxBytes;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) {
        --end;
    }
    text.resize(end);
}

JSValue hostFnImpl(JSContext* ctx, int argc, JSValueConst* argv, int magic) {
    ApiState& st = apiState();
    if (magic == Begin) {
        std::string name;
        if (argc < 1 || !argString(ctx, argv[0], name)) {
            return JS_EXCEPTION;
        }
        if (st.tests.size() >= kMaxTests) {
            return JS_ThrowRangeError(ctx, "too many tests in one script run");
        }
        cutUtf8(name, kMaxNameBytes);
        if (!chargeHost(ctx, st, entryBytes(name.size(), st.origin.size()))) {
            return throwOutOfMemory(ctx);
        }
        st.tests.push_back({name, false, "", st.origin});
        st.testDone.push_back(false);
        return JS_NewInt64(ctx, static_cast<int64_t>(st.tests.size() - 1));
    }
    int64_t index = 0;
    std::string message;
    if (argc < 3 || JS_ToInt64(ctx, &index, argv[0]) < 0 || !argString(ctx, argv[2], message)) {
        return JS_EXCEPTION;
    }
    if (index < 0 || static_cast<std::size_t>(index) >= st.tests.size() ||
        st.testDone.at(static_cast<std::size_t>(index))) {
        return JS_UNDEFINED;
    }
    auto& result = st.tests.at(static_cast<std::size_t>(index));
    result.passed = JS_ToBool(ctx, argv[1]) > 0;
    cutUtf8(message, kMaxMessageBytes);
    if (!result.passed) {
        if (!chargeHost(ctx, st, static_cast<std::int64_t>(message.size()))) {
            return throwOutOfMemory(ctx);
        }
        result.message = std::move(message);
    }
    st.testDone.at(static_cast<std::size_t>(index)) = true;
    return JS_UNDEFINED;
}

JSValue hostFn(JSContext* ctx, JSValueConst /*thisVal*/, int argc, JSValueConst* argv, int magic) {
    return guardHost(ctx, [&] { return hostFnImpl(ctx, argc, argv, magic); });
}

} // namespace

void addTestHost(JSContext* ctx, JSValueConst host) {
    const std::array<const char*, 2> names = {"testBegin", "testEnd"};
    for (std::size_t i = 0; i < names.size(); ++i) {
        JS_SetPropertyStr(ctx, host, names.at(i),
                          JS_NewCFunctionMagic(ctx, hostFn, names.at(i), 3, JS_CFUNC_generic_magic,
                                               static_cast<int>(i)));
    }
}

// The readable source of test() and expect(); this is the only copy.
const char* const kPreludeGlue = R"JS(
class AssertionError extends Error {
  constructor(message) { super(message); this.name = 'AssertionError'; }
}

const show = (v) => {
  let text;
  if (v === undefined || typeof v === 'function' || typeof v === 'symbol' ||
      typeof v === 'bigint' || typeof v === 'number') {
    text = String(v);
    if (typeof v === 'bigint') text += 'n';
    if (Object.is(v, -0)) text = '-0';
  } else {
    try { text = JSON.stringify(v); } catch (e) { text = String(v); }
    if (text === undefined) text = String(v);
  }
  return text.length > 200 ? text.slice(0, 200) + '...' : text;
};

const Uint8ArrayCtor = Uint8Array;
const tagOf = (v) => Object.prototype.toString.call(v);
const boxedTags = ['[object Number]', '[object String]', '[object Boolean]', '[object BigInt]',
                   '[object Symbol]'];
const ownKeys = (o) => Object.keys(o).concat(
    Object.getOwnPropertySymbols(o).filter((k) => Object.prototype.propertyIsEnumerable.call(o, k)));

const deepEqual = (a, b, seen) => {
  if (Object.is(a, b)) return true;
  if (typeof a !== 'object' || typeof b !== 'object' || a === null || b === null) return false;
  if (Object.getPrototypeOf(a) !== Object.getPrototypeOf(b)) return false;
  const tag = tagOf(a);
  if (tag !== tagOf(b)) return false;
  if (seen.length > 100) return false;
  if (seen.some(([x, y]) => x === a && y === b)) return true;
  const next = seen.concat([[a, b]]);
  if (tag === '[object Date]') return Object.is(a.getTime(), b.getTime());
  if (tag === '[object RegExp]') return a.source === b.source && a.flags === b.flags;
  if (boxedTags.includes(tag)) return Object.is(a.valueOf(), b.valueOf());
  if (tag === '[object Error]') {
    if (a.name !== b.name || a.message !== b.message) return false;
  } else if (tag === '[object Map]') {
    if (a.size !== b.size) return false;
    // Same keys first; a key b lacks must deep-equal one b key nobody else matched.
    const spare = [];
    for (const [k, v] of b) if (!a.has(k)) spare.push([k, v]);
    for (const [k, v] of a) {
      if (b.has(k)) {
        if (!deepEqual(v, b.get(k), next)) return false;
        continue;
      }
      const i = spare.findIndex(([k2, v2]) => deepEqual(k, k2, next) && deepEqual(v, v2, next));
      if (i < 0) return false;
      spare.splice(i, 1);
    }
    return true;
  } else if (tag === '[object Set]') {
    if (a.size !== b.size) return false;
    const spare = [];
    for (const v of b) if (!a.has(v)) spare.push(v);
    for (const v of a) {
      if (b.has(v)) continue;
      const i = spare.findIndex((w) => deepEqual(v, w, next));
      if (i < 0) return false;
      spare.splice(i, 1);
    }
    return true;
  } else if (tag === '[object DataView]' || tag === '[object ArrayBuffer]') {
    const bytesA = tag === '[object DataView]'
        ? new Uint8ArrayCtor(a.buffer, a.byteOffset, a.byteLength) : new Uint8ArrayCtor(a);
    const bytesB = tag === '[object DataView]'
        ? new Uint8ArrayCtor(b.buffer, b.byteOffset, b.byteLength) : new Uint8ArrayCtor(b);
    if (bytesA.length !== bytesB.length) return false;
    for (let i = 0; i < bytesA.length; i++) if (bytesA[i] !== bytesB[i]) return false;
    return true;
  } else if (Array.isArray(a) || ArrayBuffer.isView(a)) {
    if (a.length !== b.length) return false;
    for (let i = 0; i < a.length; i++) if (!deepEqual(a[i], b[i], next)) return false;
    return true;
  } else if (tag !== '[object Object]' && tag !== '[object Arguments]') {
    return false;
  }
  const keysA = ownKeys(a);
  if (keysA.length !== ownKeys(b).length) return false;
  for (const k of keysA) {
    if (!Object.prototype.hasOwnProperty.call(b, k) || !deepEqual(a[k], b[k], next)) return false;
  }
  return true;
};

const parsePath = (path) => {
  if (Array.isArray(path)) return path.map(String);
  const parts = [];
  String(path).replace(/[^.[\]]+|\[(\d+)\]/g, (m, index) => { parts.push(index !== undefined ? index : m); return m; });
  return parts;
};

const isNumeric = (v) => typeof v === 'number' || typeof v === 'bigint';
const needNumbers = (a, e) => {
  if (!isNumeric(a) || !isNumeric(e)) {
    throw new TypeError('expected a number or bigint, got ' + show(a) + ' and ' + show(e));
  }
};
const compare = (op) => (a, e) => { needNumbers(a, e); return op(a, e); };

// name -> [phrase, takes an expected value, test(actual, expected, argCount) -> boolean]
const matchers = {
  toBe: ['to be', true, (a, e) => Object.is(a, e)],
  toEqual: ['to equal', true, (a, e) => deepEqual(a, e, [])],
  toContain: ['to contain', true, (a, e) => {
    if (typeof a === 'string') {
      if (typeof e !== 'string') throw new TypeError('expected a string to look for, got ' + show(e));
      return a.includes(e);
    }
    if (Array.isArray(a)) return a.some((x) => Object.is(x, e));
    throw new TypeError('expected a string or an array, got ' + show(a));
  }],
  toMatch: ['to match', true, (a, e) => {
    if (typeof a !== 'string') throw new TypeError('expected a string, got ' + show(a));
    if (e instanceof RegExp) return new RegExp(e.source, e.flags.replace(/[gy]/g, '')).test(a);
    return a.includes(String(e));
  }],
  toBeTruthy: ['to be truthy', false, (a) => !!a],
  toBeFalsy: ['to be falsy', false, (a) => !a],
  toBeDefined: ['to be defined', false, (a) => a !== undefined],
  toBeUndefined: ['to be undefined', false, (a) => a === undefined],
  toBeNull: ['to be null', false, (a) => a === null],
  toBeGreaterThan: ['to be greater than', true, compare((a, e) => a > e)],
  toBeGreaterThanOrEqual: ['to be greater than or equal to', true,
    compare((a, e) => a >= e)],
  toBeLessThan: ['to be less than', true, compare((a, e) => a < e)],
  toBeLessThanOrEqual: ['to be less than or equal to', true,
    compare((a, e) => a <= e)],
  toHaveLength: ['to have length', true,
    (a, e) => {
      if (a === null || a === undefined || typeof a.length !== 'number') {
        throw new TypeError('expected a value with a length, got ' + show(a));
      }
      return a.length === e;
    }],
  toHaveProperty: ['to have property', true, (a, path, n, value) => {
    if (a === null || a === undefined) throw new TypeError('expected an object, got ' + show(a));
    let cur = Object(a);
    for (const key of parsePath(path)) {
      if (cur === null || cur === undefined || !(key in Object(cur))) return false;
      cur = cur[key];
    }
    return n < 2 || deepEqual(cur, value, []);
  }],
};

const makeMatchers = (actual, negate) => {
  const out = {};
  for (const name of Object.keys(matchers)) {
    const [phrase, takes, check] = matchers[name];
    out[name] = (...args) => {
      const ok = check(actual, args[0], args.length, args[1]);
      if (ok === negate) {
        let text = 'expected ' + show(actual) + (negate ? ' not ' : ' ') + phrase;
        if (takes) text += ' ' + show(args[0]);
        if (name === 'toHaveProperty' && args.length > 1) text += ' with value ' + show(args[1]);
        throw new AssertionError(text);
      }
    };
  }
  return out;
};

globalThis.expect = (actual) => {
  const m = makeMatchers(actual, false);
  m.not = makeMatchers(actual, true);
  return m;
};

const messageOf = (e) => {
  if (e !== null && typeof e === 'object') {
    if (e instanceof AssertionError) return String(e.message);
    const name = typeof e.name === 'string' ? e.name : 'Error';
    return name + ': ' + String(e.message);
  }
  return String(e);
};

globalThis.test = (name, fn) => {
  const index = h.testBegin(String(name));
  let result;
  try {
    result = fn();
  } catch (e) {
    h.testEnd(index, false, messageOf(e));
    return;
  }
  if (result !== null && (typeof result === 'object' || typeof result === 'function') &&
      typeof result.then === 'function') {
    result.then(() => h.testEnd(index, true, ''), (e) => h.testEnd(index, false, messageOf(e)));
  } else {
    h.testEnd(index, true, '');
  }
};
)JS";

} // namespace mr::scripting::detail
