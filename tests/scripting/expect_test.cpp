#include "mr/scripting/api.h"

#include <gtest/gtest.h>
#include <string>
#include <vector>

using namespace mr::scripting;

namespace {

ScriptSource src(const std::string& code) { return {"Request tests", "t.js", code}; }

TestsOutput runT(const std::string& code) {
    TestsInput in;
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
    EXPECT_LT(longMsg.size(), 300U);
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
