#include "mr/scripting/api.h"

#include <gtest/gtest.h>
#include <string>
#include <vector>

using namespace mr::scripting;

namespace {

ScriptSource src(const std::string& code) { return {"Request tests", "t.js", code}; }

TestsOutput runT(const std::string& code) {
    TestsInput in;
    in.stored = mr::core::ScopeValues{};
    return runTests({src(code)}, in, {}, [] { return false; });
}

/// Runs `test('t', () => { <body> })` and returns its only result.
TestResult one(const std::string& body) {
    const auto out = runT("test('t', () => { " + body + " });");
    EXPECT_EQ(out.results.size(), 1U) << body;
    return out.results.empty() ? TestResult{} : out.results.front();
}

struct Case {
    const char* pass;
    const char* fail;
};

} // namespace

TEST(Expect, MatchersPassAndFail) {
    const Case cases[] = {
        {"expect(1).toBe(1)", "expect(1).toBe(2)"},
        {"expect({a:[1,{b:2}]}).toEqual({a:[1,{b:2}]})", "expect({a:[1]}).toEqual({a:[2]})"},
        {"expect('hello').toContain('ell')", "expect('hello').toContain('x')"},
        {"expect([1,2]).toContain(2)", "expect([1,2]).toContain(3)"},
        {"expect('abc').toMatch(/B/i)", "expect('abc').toMatch(/x/)"},
        {"expect('abc').toMatch('bc')", "expect('abc').toMatch('zz')"},
        {"expect(1).toBeTruthy()", "expect(0).toBeTruthy()"},
        {"expect('').toBeFalsy()", "expect('a').toBeFalsy()"},
        {"expect(0).toBeDefined()", "expect(undefined).toBeDefined()"},
        {"expect(undefined).toBeUndefined()", "expect(null).toBeUndefined()"},
        {"expect(null).toBeNull()", "expect(undefined).toBeNull()"},
        {"expect(2).toBeGreaterThan(1)", "expect(1).toBeGreaterThan(1)"},
        {"expect(1).toBeGreaterThanOrEqual(1)", "expect(0).toBeGreaterThanOrEqual(1)"},
        {"expect(1).toBeLessThan(2)", "expect(2).toBeLessThan(2)"},
        {"expect(2).toBeLessThanOrEqual(2)", "expect(3).toBeLessThanOrEqual(2)"},
        {"expect([1,2]).toHaveLength(2)", "expect([1]).toHaveLength(2)"},
        {"expect({a:{b:[5]}}).toHaveProperty('a.b[0]', 5)", "expect({a:1}).toHaveProperty('b')"},
        {"expect({a:undefined}).toHaveProperty('a')", "expect({a:1}).toHaveProperty('a', 2)"},
    };
    for (const auto& c : cases) {
        EXPECT_TRUE(one(c.pass).passed) << c.pass;
        EXPECT_FALSE(one(c.fail).passed) << c.fail;
        // `.not` inverts: the failing case passes, the passing case fails.
        const std::string notPass =
            std::string(c.fail).replace(std::string(c.fail).find(")."), 2, ").not.");
        const std::string notFail =
            std::string(c.pass).replace(std::string(c.pass).find(")."), 2, ").not.");
        EXPECT_TRUE(one(notPass).passed) << notPass;
        EXPECT_FALSE(one(notFail).passed) << notFail;
    }
    EXPECT_EQ(one("expect(1).toBe(2)").message, "expected 1 to be 2");
    EXPECT_EQ(one("expect('a').not.toBe('a')").message, "expected \"a\" not to be \"a\"");
    EXPECT_EQ(one("expect({a:1}).toEqual({a:2})").message, "expected {\"a\":1} to equal {\"a\":2}");
    EXPECT_EQ(one("expect(NaN).toBe(NaN)").passed, true);
    const auto longMsg = one("expect('" + std::string(500, 'x') + "').toBe(1)").message;
    EXPECT_EQ(longMsg, "expected \"" + std::string(199, 'x') + "... to be 1");
}

TEST(Expect, TestFailuresDoNotStopLaterTests) {
    const auto out = runT("test('a', () => { throw new TypeError('boom'); });"
                          "test('b', () => {}); test('c', () => { throw 'plain'; });");
    ASSERT_EQ(out.results.size(), 3U);
    EXPECT_FALSE(out.results[0].passed);
    EXPECT_EQ(out.results[0].message, "TypeError: boom");
    EXPECT_EQ(out.results[0].origin, "Request tests");
    EXPECT_TRUE(out.results[1].passed);
    EXPECT_EQ(out.results[2].message, "plain");
}

TEST(Expect, AsyncTestRejects) {
    const auto out = runT("test('ok', async () => { await null; });"
                          "test('bad', async () => { await null; expect(1).toBe(2); });"
                          "test('sync', () => {});");
    ASSERT_EQ(out.results.size(), 3U);
    EXPECT_EQ(out.results[0].name, "ok");
    EXPECT_TRUE(out.results[0].passed);
    EXPECT_FALSE(out.results[1].passed);
    EXPECT_EQ(out.results[1].message, "expected 1 to be 2");
    EXPECT_EQ(out.results[2].name, "sync");
    EXPECT_TRUE(out.errors.empty());
}

TEST(Expect, NeverSettlingTestFails) {
    const auto out = runT("test('hang', () => new Promise(() => {}));");
    ASSERT_EQ(out.results.size(), 1U);
    EXPECT_FALSE(out.results[0].passed);
    EXPECT_EQ(out.results[0].message, "test did not finish");
}

TEST(Expect, ScriptErrorComesAfterItsTests) {
    const auto out = runT("test('a', () => {}); throw new Error('late');");
    ASSERT_EQ(out.results.size(), 2U);
    EXPECT_EQ(out.results[0].name, "a");
    EXPECT_EQ(out.results[1].name, "Script error");
}

TEST(Expect, TestWorksInPreRequest) {
    PreRequestInput in;
    in.stored = mr::core::ScopeValues{};
    const auto out = runPreRequest({src("test('p', () => { expect(1).toBe(1); });")}, in, {},
                                   [] { return false; });
    ASSERT_EQ(out.tests.size(), 1U);
    EXPECT_TRUE(out.tests[0].passed);
}

TEST(Crypto, ScriptApi) {
    const auto out = runT(R"JS(
test('hashes', () => {
  expect(crypto.md5('abc')).toBe('900150983cd24fb0d6963f7d28e17f72');
  expect(crypto.sha1('abc')).toBe('a9993e364706816aba3e25717850c26c9cd0d89d');
  expect(crypto.sha256('')).toBe('e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855');
  expect(crypto.sha256('é')).toBe(crypto.sha256('\u00e9'));
  expect(crypto.hmac('SHA256', 'Jefe', 'what do ya want for nothing?'))
    .toBe('5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843');
});
test('unknown algorithm', () => { crypto.hmac('sha3', 'k', 'd'); });
test('base64', () => {
  expect(base64.encode('héllo')).toBe('aMOpbGxv');
  expect(base64.decode('aMOpbGxv')).toBe('héllo');
  expect(base64.decode('/w==')).toBe('\uFFFD');
});
test('bad base64', () => { base64.decode('@@@'); });
)JS");
    ASSERT_EQ(out.results.size(), 4U);
    EXPECT_TRUE(out.results[0].passed) << out.results[0].message;
    EXPECT_EQ(out.results[1].message, "TypeError: unknown algorithm");
    EXPECT_TRUE(out.results[2].passed) << out.results[2].message;
    EXPECT_EQ(out.results[3].message, "Error: invalid base64");
}

TEST(Crypto, UuidShape) {
    const auto out = runT(R"JS(
test('uuid', () => {
  const a = crypto.randomUUID(), b = crypto.randomUUID();
  expect(a).toMatch(/^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/);
  expect(a).not.toBe(b);
});
)JS");
    ASSERT_EQ(out.results.size(), 1U);
    EXPECT_TRUE(out.results[0].passed) << out.results[0].message;
}

TEST(Expect, ToEqualTable) {
    const Case cases[] = {
        {"new Map([[1,{a:1}]])", "new Map([[1,{a:2}]])"},
        {"new Map([[1,2]])", "new Map()"},
        {"new Set([1,2])", "new Set([1,3])"},
        {"new Number(1)", "new Number(2)"},
        {"new String('a')", "new String('b')"},
        {"new Error('a')", "new Error('b')"},
        {"new Date(5)", "new Date(6)"},
        {"/a/g", "/a/i"},
        {"[1,[2]]", "[1,[3]]"},
        {"[1,2]", "{0:1,1:2}"},
        {"{a:1,[Symbol.for('k')]:1}", "{a:1}"},
        {"NaN", "0"},
        {"new Uint8Array([1,2])", "new Uint8Array([1,3])"},
        {"{a:1}", "Object.create(null)"},
    };
    for (const auto& c : cases) {
        // pass: each side is compared with a fresh equal copy of itself.
        const std::string good = std::string("expect(") + c.pass + ").toEqual(" + c.pass + ")";
        const std::string bad = std::string("expect(") + c.pass + ").toEqual(" + c.fail + ")";
        EXPECT_TRUE(one(good).passed) << good;
        EXPECT_FALSE(one(bad).passed) << bad;
    }
    EXPECT_TRUE(
        one("const a = {}; a.self = a; const b = {}; b.self = b; expect(a).toEqual(b);").passed);
    EXPECT_TRUE(one("expect(new Map([[NaN,1]])).toEqual(new Map([[NaN,1]]))").passed);
}

TEST(Expect, ToEqualComparesDataViewSetAndMapContents) {
    const Case cases[] = {
        {"new DataView(new Uint8Array([1,2,3]).buffer)",
         "new DataView(new Uint8Array([1,2,4]).buffer)"},
        {"new DataView(new Uint8Array([1,2,3]).buffer, 1)",
         "new DataView(new Uint8Array([1,2,3]).buffer, 0, 2)"},
        {"new Uint8Array([7,8]).buffer", "new Uint8Array([7,9]).buffer"},
        {"new Set([{a:1},[2]])", "new Set([{a:1},[3]])"},
        {"new Set([{a:1},{a:1}])", "new Set([{a:1},{a:2}])"},
        {"new Map([[{k:1},{v:1}]])", "new Map([[{k:1},{v:2}]])"},
        {"new Map([[{k:1},1]])", "new Map([[{k:2},1]])"},
    };
    for (const auto& c : cases) {
        const std::string good = std::string("expect(") + c.pass + ").toEqual(" + c.pass + ")";
        const std::string bad = std::string("expect(") + c.pass + ").toEqual(" + c.fail + ")";
        EXPECT_TRUE(one(good).passed) << good;
        EXPECT_FALSE(one(bad).passed) << bad;
    }
    // Each member is matched once: two equal members do not both match the same one.
    EXPECT_FALSE(one("expect(new Set([{a:1},{a:1}])).toEqual(new Set([{a:1},{a:2}]))").passed);
    EXPECT_TRUE(one("expect(new Set([1,{a:1}])).toEqual(new Set([{a:1},1]))").passed);
}

TEST(Expect, WrongTypedActualThrowsTypeError) {
    for (const char* body : {"expect('a').not.toBeGreaterThan(1)", "expect(5).not.toContain(1)",
                             "expect(5).not.toMatch('x')", "expect(5).not.toHaveLength(1)",
                             "expect(null).not.toHaveProperty('a')"}) {
        const auto r = one(body);
        EXPECT_FALSE(r.passed) << body;
        EXPECT_TRUE(r.message.starts_with("TypeError: ")) << body << ": " << r.message;
    }
}

TEST(Expect, TestCapAndUtf8Cut) {
    const auto out = runT("for (let i = 0; i < 10001; i++) test('t' + i, () => {});");
    EXPECT_EQ(out.results.size(), 10001U); // 10000 tests plus the Script error entry
    EXPECT_EQ(out.results.back().name, "Script error");
    EXPECT_NE(out.results.back().message.find("too many tests"), std::string::npos);
    // 600 two-byte characters in a test name: cut at a character boundary, no U+FFFD.
    const auto named = runT("test('\u00e9'.repeat(600), () => {});");
    ASSERT_EQ(named.results.size(), 1U);
    EXPECT_EQ(named.results[0].name.size(), 1000U);
    EXPECT_EQ(named.results[0].name.find("\xEF\xBF\xBD"), std::string::npos);
    const auto odd = runT("test('a' + '\u00e9'.repeat(600), () => {});");
    EXPECT_EQ(odd.results[0].name.size(), 999U);
}

TEST(Crypto, RequiresStrings) {
    const auto out = runT("test('a', () => crypto.sha256(undefined));"
                          "test('b', () => base64.encode(5));"
                          "test('c', () => crypto.hmac('md5', 1, 'x'));");
    ASSERT_EQ(out.results.size(), 3U);
    for (const auto& r : out.results) {
        EXPECT_TRUE(r.message.starts_with("TypeError: ")) << r.message;
    }
}
