#include "host_guard.h"
#include "mr/core/variables.h"
#include "mr/scripting/api.h"
#include "script_detail.h"

#include <chrono>
#include <cstddef>
#include <gtest/gtest.h>
#include <new>
#include <quickjs.h>
#include <stdexcept>
#include <string>
#include <vector>

using namespace mr::scripting;
namespace core = mr::core;

namespace {

ScriptSource src(const std::string& code, const std::string& origin = "Request pre-request") {
    return {origin, "script.js", code};
}

core::Request sampleRequest() {
    core::Request r;
    r.method = "POST";
    r.url = "{{base}}/pets";
    r.headers = {{"Accept", "text/plain", true},
                 {"X-Old", "1", true},
                 {"x-old", "2", false},
                 {"X-Keep", "k", true}};
    r.body.kind = core::BodyKind::Json;
    r.body.text = R"({"a":1})";
    return r;
}

PreRequestInput preInput() {
    PreRequestInput in;
    in.request = sampleRequest();
    in.hasEnvironment = true;
    in.scopes.environment = core::VariableMap{{"token", "abc"}};
    in.scopes.collection = {{"base", "http://x"}};
    in.scopes.globals = {{"g", "1"}};
    in.stored = in.scopes;
    in.stored->collection = {{"base", "http://stored"}};
    return in;
}

TestsInput testsInput() {
    TestsInput in;
    in.sentRequest = sampleRequest();
    in.hasEnvironment = true;
    in.scopes.environment = core::VariableMap{};
    in.response.status = 201;
    in.response.reason = "Created";
    in.response.headers = {{"Set-Cookie", "a=1", true},
                           {"set-cookie", "b=2", true},
                           {"Content-Type", "application/json", true}};
    in.response.body = R"({"id":7,"name":"Rex"})";
    in.response.timings.total = std::chrono::microseconds(12500);
    in.response.timings.dns = std::chrono::microseconds(1500);
    in.stored = in.scopes;
    return in;
}

} // namespace

TEST(ScriptApi, MissingStoredSnapshotIsAnError) {
    PreRequestInput pre = preInput();
    pre.stored.reset();
    const auto preOut = runPreRequest({src("console.log('ran'); vars.unset('a');")}, pre, {}, {});
    ASSERT_TRUE(preOut.run.error);
    EXPECT_EQ(preOut.run.error->message, "Script input has no stored snapshot");
    EXPECT_TRUE(preOut.run.console.empty());

    TestsInput tests = testsInput();
    tests.stored.reset();
    const auto testsOut = runTests({src("console.log('ran'); vars.unset('a');")}, tests, {}, {});
    ASSERT_EQ(testsOut.errors.size(), 1U);
    EXPECT_EQ(testsOut.errors.front().message, "Script input has no stored snapshot");
    EXPECT_TRUE(testsOut.console.empty());

    // An engaged but empty snapshot is valid.
    pre.stored = core::ScopeValues{};
    EXPECT_FALSE(runPreRequest({src("console.log('ran');")}, pre, {}, {}).run.error.has_value());
}

TEST(Api, RefusedTestsRunShowsOneErrorRow) {
    TestsInput tests = testsInput();
    tests.stored.reset();
    const auto out = runTests({src("test('t', () => {});", "Request tests")}, tests, {}, {});
    ASSERT_EQ(out.results.size(), 1U);
    EXPECT_EQ(out.results[0].name, "Script error");
    EXPECT_FALSE(out.results[0].passed);
    EXPECT_EQ(out.results[0].message, "Script input has no stored snapshot");
    ASSERT_EQ(out.errors.size(), 1U);
    // The response comes back unread.
    EXPECT_EQ(out.response.body, R"({"id":7,"name":"Rex"})");
}

TEST(Api, TestsRunHandsTheResponseBack) {
    TestsInput tests = testsInput();
    tests.response.body.assign(std::size_t{1} << 20U, 'x');
    const char* buffer = tests.response.body.data();
    auto out = runTests({src("test('size', () => expect(res.body.length).toBe(1048576));")},
                        std::move(tests), {}, {});
    ASSERT_EQ(out.results.size(), 1U);
    EXPECT_TRUE(out.results[0].passed) << out.results[0].message;
    EXPECT_EQ(out.response.status, 201);
    EXPECT_EQ(out.response.body.data(), buffer); // moved through, not copied
}

TEST(Api, PreRequestCanEditRequest) {
    auto out = runPreRequest({src(R"(
        req.method = 'PUT';
        req.url = req.url + '/1';
        req.headers.set('x-old', 'new');
        req.headers.set('X-New', 'n');
        req.headers.remove('X-Keep');
        console.log(req.headers.get('ACCEPT'), req.headers.get('nope'), req.headers.all().length);
        console.log(req.body.get());
        req.body.set('{"b":2}');
    )")},
                             preInput(), {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    EXPECT_EQ(out.request.method, "PUT");
    EXPECT_EQ(out.request.url, "{{base}}/pets/1");
    ASSERT_EQ(out.request.headers.size(), 3U);
    EXPECT_EQ(out.request.headers[1].name, "x-old");
    EXPECT_EQ(out.request.headers[1].value, "new");
    EXPECT_TRUE(out.request.headers[1].enabled);
    EXPECT_EQ(out.request.headers[2].name, "X-New");
    EXPECT_EQ(out.request.body.kind, core::BodyKind::Json);
    EXPECT_EQ(out.request.body.text, R"({"b":2})");
    EXPECT_EQ(out.run.console.at(0).text, "text/plain undefined 3");
    EXPECT_EQ(out.run.console.at(1).text, R"({"a":1})");
}

TEST(Api, BodyOfOtherKinds) {
    auto in = preInput();
    in.request.body = {};
    in.request.body.kind = core::BodyKind::Form;
    in.request.body.fields = {{"a b", "c&d", true, false, ""},
                              {"off", "x", false, false, ""},
                              {"e", "é", true, false, ""}};
    auto out =
        runPreRequest({src("console.log(req.body.get()); req.body.set('x=1');")}, in, {}, {});
    ASSERT_FALSE(out.run.error);
    EXPECT_EQ(out.run.console.at(0).text, "a%20b=c%26d&e=%C3%A9");
    EXPECT_EQ(out.request.body.kind, core::BodyKind::Raw);
    EXPECT_EQ(out.request.body.contentType, "application/x-www-form-urlencoded");
    EXPECT_EQ(out.request.body.text, "x=1");

    in.request.body = {};
    out = runPreRequest({src("console.log(req.body.get()); req.body.set('hi');")}, in, {}, {});
    EXPECT_EQ(out.run.console.at(0).text, "null");
    EXPECT_EQ(out.request.body.kind, core::BodyKind::Raw);
    EXPECT_EQ(out.request.body.contentType, "text/plain");
}

TEST(Api, TestsSeeReadOnlyReq) {
    auto out = runTests({src(R"(
        console.log(req.method, req.url);
        for (const f of [() => { req.method = 'GET'; }, () => { req.url = 'x'; },
                         () => req.headers.set('a', 'b'), () => req.headers.remove('a'),
                         () => req.body.set('x')]) {
            try { f(); console.log('no throw'); } catch (e) { console.log(String(e)); }
        }
        console.log(typeof res);
    )",
                             "Request tests")},
                        testsInput(), {}, {});
    EXPECT_TRUE(out.errors.empty());
    ASSERT_EQ(out.console.size(), 7U);
    EXPECT_EQ(out.console[0].text, "POST {{base}}/pets");
    for (std::size_t i = 1; i <= 5; ++i) {
        EXPECT_EQ(out.console[i].text, "TypeError: req is read-only in tests");
    }
    EXPECT_EQ(out.console[6].text, "object");
}

TEST(Api, UrlIsAsTyped) {
    auto out = runPreRequest({src("console.log(req.url, typeof res);")}, preInput(), {}, {});
    EXPECT_EQ(out.run.console.at(0).text, "{{base}}/pets undefined");
}

TEST(Api, ResponseAccessors) {
    auto out = runTests({src(R"(
        console.log(res.status, res.statusText);
        console.log(res.headers.get('SET-COOKIE'), res.headers.get('x'), res.headers.all().length);
        console.log(res.json().name, res.body.length);
        console.log(res.time, JSON.stringify(res.timings));
    )",
                             "Request tests")},
                        testsInput(), {}, {});
    ASSERT_TRUE(out.errors.empty()) << out.errors[0].message;
    EXPECT_EQ(out.console.at(0).text, "201 Created");
    EXPECT_EQ(out.console.at(1).text, "a=1, b=2 undefined 3");
    EXPECT_EQ(out.console.at(2).text, "Rex 21");
    EXPECT_EQ(out.console.at(3).text,
              R"(12.5 {"dns":1.5,"connect":0,"tls":0,"firstByte":0,"total":12.5})");
}

TEST(Api, ResponseBodyEdgeCases) {
    auto in = testsInput();
    in.response.body = "ab\xFF\xFE"
                       "c";
    auto out = runTests({src("console.log(res.body.length, res.body.charCodeAt(2));")}, in, {}, {});
    EXPECT_EQ(out.console.at(0).text, "5 65533");

    in.response.body = "<html></html>";
    out = runTests({src("try { res.json(); } catch (e) { console.log(e.name); }")}, in, {}, {});
    EXPECT_EQ(out.console.at(0).text, "SyntaxError");
    EXPECT_TRUE(out.errors.empty());

    in.response.body = std::string(32U * 1024U * 1024U, 'x');
    ScriptLimits limits;
    limits.memoryBytes = 8U * 1024U * 1024U;
    out =
        runTests({src("try { res.body; } catch (e) { console.log(String(e)); }")}, in, limits, {});
    EXPECT_TRUE(out.errors.empty());
    EXPECT_EQ(out.console.at(0).text,
              "Error: response body is too large for the script memory limit");

    in.response.body = std::string(50U * 1024U * 1024U, '\x89');
    out = runTests({src("console.log(res.body.length);")}, in, {}, {});
    ASSERT_EQ(out.errors.size(), 1U);
    EXPECT_EQ(out.errors[0].message,
              "Error: response body is too large for the script memory limit");
}

TEST(Api, EnvSetRecordsEdits) {
    auto out = runPreRequest({src(R"(
        env.set('token', 'new'); env.set('n', 5); env.unset('token');
        collection.set('base', 'b2'); collection.unset('base');
        globals.set('g', 'x'); globals.unset('g');
        vars.set('v', 'local');
        console.log(env.get('token'), env.get('n'), collection.get('base'), globals.get('g'),
                    vars.get('v'), vars.get('none'));
    )")},
                             preInput(), {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    using core::EditScope;
    // Only the last edit per (scope, name) is kept, in the order of the last writes.
    const std::vector<core::VariableEdit> expected{{EditScope::Environment, "n", "5"},
                                                   {EditScope::Environment, "token", std::nullopt},
                                                   {EditScope::Collection, "base", std::nullopt},
                                                   {EditScope::Globals, "g", std::nullopt}};
    EXPECT_EQ(out.edits, expected);
    // unset falls back to the stored value (token abc, base http://stored, g 1)
    EXPECT_EQ(out.run.console.at(0).text, "abc 5 http://stored 1 local undefined");
    EXPECT_EQ(out.scopes.local.at("v"), "local");
    EXPECT_EQ(core::toScopes(out.scopes).lookup("v").value_or(""), "local");
}

TEST(Api, EditsCarryToLaterScripts) {
    auto out = runPreRequest({src("env.set('a', '1');"), src("console.log(env.get('a'));")},
                             preInput(), {}, {});
    EXPECT_EQ(out.run.console.at(0).text, "1");
}

TEST(Api, NamespacedSetAndGet) {
    auto out = runPreRequest({src("collection.set('categories:last_id', '7');"
                                  "console.log(collection.get('categories:last_id'));")},
                             preInput(), {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    EXPECT_EQ(out.run.console.at(0).text, "7");
    auto bad = runPreRequest({src("collection.set('a:b:c', '1');")}, preInput(), {}, {});
    ASSERT_TRUE(bad.run.error);
    EXPECT_NE(bad.run.error->message.find("Error: Variable name \"a:b:c\" is not snake_case"),
              std::string::npos)
        << bad.run.error->message;
}

TEST(Api, SetRejectsBadName) {
    for (const char* scope : {"env", "collection", "globals", "vars"}) {
        for (const char* fn : {"set", "unset"}) {
            const std::string code = std::string(scope) + "." + fn + "('baseUrl', 'x');";
            auto out = runPreRequest({src(code)}, preInput(), {}, {});
            ASSERT_TRUE(out.run.error) << code;
            EXPECT_NE(
                out.run.error->message.find("Error: Variable name \"baseUrl\" is not snake_case"),
                std::string::npos)
                << code << ": " << out.run.error->message;
            EXPECT_TRUE(out.edits.empty()) << code;
        }
    }
}

TEST(Api, GetOfBadNameIsUndefined) {
    auto out = runPreRequest({src("console.log(String(env.get('baseUrl')), "
                                  "String(vars.get('Bad-Name')), String(globals.get('')));")},
                             preInput(), {}, {});
    ASSERT_FALSE(out.run.error);
    EXPECT_EQ(out.run.console.at(0).text, "undefined undefined undefined");
}

TEST(Api, EnvSetWithoutEnvironmentThrows) {
    auto in = preInput();
    in.hasEnvironment = false;
    in.scopes.environment.reset();
    auto out = runPreRequest({src(R"(
        console.log(env.get('token'));
        try { env.set('a', 'b'); } catch (e) { console.log(String(e)); }
        try { env.unset('a'); } catch (e) { console.log(String(e)); }
    )")},
                             in, {}, {});
    ASSERT_FALSE(out.run.error);
    EXPECT_EQ(out.run.console.at(0).text, "undefined");
    EXPECT_EQ(out.run.console.at(1).text, "Error: no environment is active");
    EXPECT_EQ(out.run.console.at(2).text, "Error: no environment is active");
    EXPECT_TRUE(out.edits.empty());
}

TEST(Api, FirstPreRequestErrorStopsTheChain) {
    auto out = runPreRequest(
        {src("env.set('a', '1'); console.log('one'); null.x;"), src("console.log('two');")},
        preInput(), {}, {});
    ASSERT_TRUE(out.run.error);
    EXPECT_NE(out.run.error->message.find("TypeError"), std::string::npos);
    ASSERT_EQ(out.run.console.size(), 1U);
    ASSERT_EQ(out.edits.size(), 1U);
    EXPECT_EQ(out.edits[0].name, "a");
}

TEST(Api, TestScriptErrorBecomesFailedResult) {
    auto out = runTests({src("throw new Error('boom');", "Collection tests"),
                         src("console.log('second ran');", "Request tests")},
                        testsInput(), {}, {});
    ASSERT_EQ(out.results.size(), 1U);
    EXPECT_EQ(out.results[0].name, "Script error");
    EXPECT_FALSE(out.results[0].passed);
    EXPECT_EQ(out.results[0].message, "Error: boom");
    EXPECT_EQ(out.results[0].origin, "Collection tests");
    ASSERT_EQ(out.errors.size(), 1U);
    EXPECT_EQ(out.console.at(0).text, "second ran");
}

TEST(Api, VarsUnsetDoesNotPickUpOtherScopes) {
    auto in = preInput();
    in.scopes.environment = core::VariableMap{{"g", "envval"}};
    in.scopes.globals = {{"g", "1"}};
    in.stored = in.scopes;
    in.request.url = "{{g}}";
    auto out = runPreRequest(
        {src("vars.set('g', 'x'); vars.unset('g'); console.log(vars.get('g'));")}, in, {}, {});
    ASSERT_FALSE(out.run.error);
    EXPECT_EQ(out.run.console.at(0).text, "undefined");
    EXPECT_EQ(core::toScopes(out.scopes).lookup("g").value_or(""), "envval");
    EXPECT_TRUE(out.edits.empty());
}

TEST(Api, EnvSetOnSecretSetsCurrentValueAndUnsetWithoutStoredIsUndefined) {
    auto in = preInput(); // `secret` is declared secret: absent from both snapshots
    auto out = runPreRequest({src(R"(
        console.log(env.get('secret'));
        env.set('secret', 's3');
        console.log(env.get('secret'));
        env.unset('secret');
        console.log(env.get('secret'));
    )")},
                             in, {}, {});
    ASSERT_FALSE(out.run.error);
    EXPECT_EQ(out.run.console.at(0).text, "undefined");
    EXPECT_EQ(out.run.console.at(1).text, "s3");
    EXPECT_EQ(out.run.console.at(2).text, "undefined");
    ASSERT_EQ(out.edits.size(), 1U); // the unset replaces the set
    EXPECT_EQ(out.edits[0].value, std::nullopt);
}

TEST(Api, FailedApiSetupIsAClearError) {
    bool ran = false;
    auto run = detail::runScript({"o", "s.js", "console.log('x');"}, {}, {}, [&](JSContext*) {
        ran = true;
        return false;
    });
    EXPECT_TRUE(ran);
    ASSERT_TRUE(run.error);
    EXPECT_EQ(run.error->message, "Could not set up the script API");
    EXPECT_TRUE(run.console.empty());
}

namespace {

using namespace std::chrono_literals;

constexpr std::size_t kMiB = std::size_t{1024} * 1024;

ScriptLimits smallLimits(std::size_t mib = 16, std::chrono::milliseconds time = 20s) {
    return {time, mib * kMiB};
}

} // namespace

// Host-side state (variables, edits, the request, test results) counts against the memory limit:
// without it these loops grew the app by gigabytes.
TEST(Api, HostSideGrowthHitsMemoryLimit) {
    auto out = runPreRequest(
        {src("const v = 'x'.repeat(1e6); for (let i = 0;; i++) vars.set('k' + i, v);")}, preInput(),
        smallLimits(), {});
    ASSERT_TRUE(out.run.error);
    EXPECT_EQ(out.run.error->message, "Script ran out of memory (16 MB limit)");
    EXPECT_LT(out.scopes.local.size(), 16U);
}

TEST(Api, ManyEditsHitMemoryLimit) {
    auto out = runPreRequest(
        {src("const n = 'n'.repeat(1000); for (let i = 0;; i++) env.set(n + i, 'v');")}, preInput(),
        smallLimits(), {});
    ASSERT_TRUE(out.run.error);
    EXPECT_EQ(out.run.error->message, "Script ran out of memory (16 MB limit)");
    // Each edit holds its 1 KB name twice and the environment once more.
    EXPECT_LT(out.edits.size(), 16 * kMiB / 3000);
    EXPECT_GT(out.edits.size(), 1000U);
}

TEST(Api, RequestGrowthHitsMemoryLimit) {
    for (const char* code :
         {"const v = 'x'.repeat(1e6); for (let i = 0;; i++) req.headers.set('k' + i, v);",
          "let v = ''; for (;;) { v += 'x'.repeat(1e6); req.url = v; req.body.set(v); "
          "req.method = v; }"}) {
        auto out = runPreRequest({src(code)}, preInput(), smallLimits(), {});
        ASSERT_TRUE(out.run.error) << code;
        EXPECT_EQ(out.run.error->message, "Script ran out of memory (16 MB limit)") << code;
        EXPECT_LT(out.request.headers.size(), 20U);
        EXPECT_LT(out.request.url.size(), 16 * kMiB);
    }
}

TEST(Api, TestResultsCountAgainstMemoryLimit) {
    auto out = runTests({src("for (let i = 0;; i++) test('t'.repeat(1000) + i, () => {});")},
                        testsInput(), smallLimits(4), {});
    ASSERT_FALSE(out.errors.empty());
    EXPECT_EQ(out.errors.front().message, "Script ran out of memory (4 MB limit)");
    EXPECT_LT(out.results.size(), 4 * kMiB / 1000);
}

TEST(Api, CaughtHostOutOfMemoryStillEndsTheRun) {
    auto out = runPreRequest({src("const v = 'x'.repeat(1e6);"
                                  "try { for (let i = 0;; i++) vars.set('k' + i, v); } catch (e) {}"
                                  "console.log('after');")},
                             preInput(), smallLimits(), {});
    ASSERT_TRUE(out.run.error);
    EXPECT_EQ(out.run.error->message, "Script ran out of memory (16 MB limit)");
    EXPECT_TRUE(out.run.console.empty());
}

TEST(Api, HostBytesCarryToLaterScripts) {
    // The first script leaves 10 MB with the host; the second may then only use what is left.
    auto out =
        runPreRequest({src("vars.set('big', 'x'.repeat(10e6));"),
                       src("const a = []; for (let i = 0; i < 8; i++) a.push('y'.repeat(1e6) + i);"
                           "console.log('fits');")},
                      preInput(), smallLimits(), {});
    ASSERT_TRUE(out.run.error);
    EXPECT_EQ(out.run.error->message, "Script ran out of memory (16 MB limit)");
    EXPECT_TRUE(out.run.console.empty());
}

TEST(Api, RepeatedSetKeepsOneEdit) {
    const auto start = std::chrono::steady_clock::now();
    auto out =
        runPreRequest({src("for (;;) env.set('a', 'b');")}, preInput(), smallLimits(64, 200ms), {});
    EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
    ASSERT_TRUE(out.run.error);
    EXPECT_EQ(out.run.error->message,
              "Script stopped after 0.2 s (limit in Tools \xE2\x80\xBA Preferences)");
    ASSERT_EQ(out.edits.size(), 1U);
    EXPECT_EQ(out.edits[0], (core::VariableEdit{core::EditScope::Environment, "a", "b"}));
}

TEST(Api, EditsKeepTheOrderOfLastWrites) {
    auto out = runPreRequest({src("env.set('a', '1'); env.set('b', '2'); env.set('a', '3');"
                                  "globals.set('a', 'g');")},
                             preInput(), {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    using core::EditScope;
    const std::vector<core::VariableEdit> expected{{EditScope::Environment, "b", "2"},
                                                   {EditScope::Environment, "a", "3"},
                                                   {EditScope::Globals, "a", "g"}};
    EXPECT_EQ(out.edits, expected);
}

namespace {

JSValue throwsBadAlloc(JSContext* ctx, JSValueConst /*thisVal*/, int /*argc*/,
                       JSValueConst* /*argv*/) {
    return detail::guardHost(ctx, []() -> JSValue { throw std::bad_alloc(); });
}

JSValue throwsOther(JSContext* ctx, JSValueConst /*thisVal*/, int /*argc*/,
                    JSValueConst* /*argv*/) {
    return detail::guardHost(ctx, []() -> JSValue { throw std::runtime_error("boom"); });
}

ScriptRun runWithThrowingHost(const std::string& code) {
    return detail::runScript({"o", "s.js", code}, smallLimits(), {}, [](JSContext* ctx) {
        JSValue global = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, global, "badAlloc",
                          JS_NewCFunction(ctx, throwsBadAlloc, "badAlloc", 0));
        JS_SetPropertyStr(ctx, global, "other", JS_NewCFunction(ctx, throwsOther, "other", 0));
        JS_FreeValue(ctx, global);
        return true;
    });
}

} // namespace

TEST(Api, HostExceptionsNeverCrossTheEngine) {
    auto r = runWithThrowingHost("try { badAlloc(); } catch (e) {} console.log('after');");
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message, "Script ran out of memory (16 MB limit)");
    EXPECT_TRUE(r.console.empty());

    // QuickJS-ng makes an InternalError uncatchable: the run ends with it.
    r = runWithThrowingHost("try { other(); } catch (e) {} console.log('after');");
    ASSERT_TRUE(r.error);
    EXPECT_EQ(r.error->message, "InternalError: host function failed");
    EXPECT_TRUE(r.console.empty());
}

namespace {

core::FunctionContext fixedFunctions() {
    core::FunctionContext c;
    c.folderNames = {"Pets", "Shop"};
    c.now = std::chrono::system_clock::from_time_t(1798124645); // 2026-12-24T15:04:05Z
    return c;
}

} // namespace

TEST(Api, FunctionsInPreRequest) {
    PreRequestInput in = preInput();
    in.functions = fixedFunctions();
    const auto out = runPreRequest(
        {src(
            R"(req.url = Timestamp("date") + '|' + ParentDir(0) + '|' + ParentDir(1) + '|' + Timestamp();
                 vars.set('a', Uuidv4()); vars.set('b', Uuidv4());)")},
        in, {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    EXPECT_EQ(out.request.url, "2026-12-24|Pets|Shop|1798124645");
    const auto a = out.scopes.local.find("a");
    const auto b = out.scopes.local.find("b");
    ASSERT_TRUE(a != out.scopes.local.end() && b != out.scopes.local.end());
    EXPECT_NE(a->second, b->second);
    EXPECT_EQ(a->second.size(), 36U);
}

TEST(Api, FunctionsInTests) {
    TestsInput in = testsInput();
    in.functions = fixedFunctions();
    const auto out = runTests({src(R"(test('f', () => {
        expect(Timestamp('iso')).toBe('2026-12-24T15:04:05Z');
        expect(ParentDir(1)).toBe('Shop');
        expect(Uuidv4()).not.toBe(Uuidv4());
      });)",
                                   "Request tests")},
                              in, {}, {});
    ASSERT_EQ(out.results.size(), 1U);
    EXPECT_TRUE(out.results[0].passed) << out.results[0].message;
}

TEST(Api, FunctionErrorsThrow) {
    PreRequestInput in = preInput();
    in.functions = fixedFunctions();
    const auto out = runPreRequest(
        {src(R"(const t = (f) => { try { f(); return 'ok'; } catch (e) { return e.message; } };
                 req.url = [t(() => ParentDir(9)), t(() => Timestamp(5)), t(() => Uuidv4(1)),
                            t(() => ParentDir(1.5)), t(() => ParentDir(-1)), t(() => ParentDir({})),
                            t(() => Timestamp('x'))].join('\n');)")},
        in, {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    const std::string takes = "ParentDir takes one number, for example ParentDir(0)";
    EXPECT_EQ(out.request.url,
              "ParentDir(9) is above the collection\n"
              "Timestamp takes one format, for example Timestamp(\"iso\")\n"
              "Uuidv4 takes no arguments\n" +
                  takes + "\n" + takes + "\n" + takes + "\n" +
                  "Unknown Timestamp format \"x\"; use http_date, iso, iso_ms, iso_local, date, "
                  "unix or unix_ms");
}

TEST(Api, DefaultFunctionContextHasNoFoldersAndTheCurrentTime) {
    const auto out = runPreRequest({src(R"(let m; try { ParentDir(0) } catch (e) { m = e.message }
                 req.url = m + '|' + (Number(Timestamp()) > 1700000000);)")},
                                   preInput(), {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    EXPECT_EQ(out.request.url, "ParentDir needs a request in a collection|true");
}

namespace {

/// Runs @p code as a tests script with a cancel check that says "stop" from its @p k-th call on.
TestsOutput testsCancelledAt(const std::string& code, int k) {
    int calls = 0;
    const CancelCheck cancel = [&calls, k] { return ++calls >= k; };
    TestsInput in;
    in.stored = core::ScopeValues{};
    in.response.status = 200;
    return runTests({{"Request tests", "tests.js", code}}, std::move(in), {}, cancel);
}

/// Compiles code from the script itself in a loop: direct and indirect eval, the Function
/// constructors and a RegExp built from a string.
constexpr const char* kCompileLoop = R"js(test("t", () => {});
const AsyncFunction = Object.getPrototypeOf(async function () {}).constructor;
const GeneratorFunction = Object.getPrototypeOf(function* () {}).constructor;
const AsyncGeneratorFunction = Object.getPrototypeOf(async function* () {}).constructor;
for (let i = 0; ; ++i) {
    const local = i;
    eval("(function (a) { let s = local; for (const x of a) { s += x * 2; } return s; })([1, 2, 3])");
    (0, eval)("[1, 2, 3].map((x) => ({ x, y: `v${x}` })).length");
    new Function("a", "b", "switch (a) { case 1: return b; default: return [a, b]; }")(1, 2);
    AsyncFunction("x", "await null; return x + 1;")(1);
    GeneratorFunction("yield 1; yield* [2, 3];")().next();
    AsyncGeneratorFunction("yield 1;")().next();
    new RegExp("(a|b)+c" + (i % 7) + "[x-z]{2,}", "g").test("abc1xyz");
})js";

} // namespace

TEST(Api, CancelNoticedAtAnyPointEndsAsCancelled) {
    // Stop may land anywhere: engine start, API glue, compilation or the script itself.
    for (int k = 1; k <= 400; ++k) {
        const TestsOutput out = testsCancelledAt(R"(test("t", () => {}); while (true) {})", k);
        ASSERT_FALSE(out.results.empty()) << k;
        EXPECT_EQ(out.results.back().name, "Script error") << k;
        EXPECT_EQ(out.results.back().message, "Cancelled") << k;
    }
}

TEST(Api, CancelNoticedWhileScriptCodeCompilesEndsAsCancelled) {
    for (int k = 1; k <= 400; ++k) {
        const TestsOutput out = testsCancelledAt(kCompileLoop, k);
        ASSERT_FALSE(out.results.empty()) << k;
        EXPECT_EQ(out.results.back().name, "Script error") << k;
        EXPECT_EQ(out.results.back().message, "Cancelled") << k;
    }
}

TEST(Api, TimeoutWhileScriptCodeCompilesEndsAsTimedOut) {
    // The clock cannot be stepped, so the limit sweeps over the first milliseconds instead.
    for (int ms = 0; ms <= 40; ++ms) {
        TestsInput in;
        in.stored = core::ScopeValues{};
        in.response.status = 200;
        const TestsOutput out =
            runTests({{"Request tests", "tests.js", kCompileLoop}}, std::move(in),
                     {std::chrono::milliseconds(ms), std::size_t{64} * 1024 * 1024}, {});
        ASSERT_FALSE(out.results.empty()) << ms;
        EXPECT_EQ(out.results.back().name, "Script error") << ms;
        EXPECT_EQ(out.results.back().message.rfind("Script stopped after ", 0), 0U)
            << ms << ": " << out.results.back().message;
    }
}

TEST(Api, EvalAndFunctionConstructorsWork) {
    const TestsOutput out = testsCancelledAt(
        R"(const AsyncFunction = Object.getPrototypeOf(async function () {}).constructor;
           test("eval", () => {
               const local = 2;
               expect(eval("local * 3")).toBe(6);
               expect((0, eval)("typeof local")).toBe("undefined");
               expect(new Function("a", "return a + 1")(1)).toBe(2);
               expect(Function.prototype.constructor).toBe(Function);
               expect(AsyncFunction("return 1")() instanceof Promise).toBe(true);
           });)",
        1'000'000);
    ASSERT_EQ(out.results.size(), 1U);
    EXPECT_TRUE(out.results[0].passed) << out.results[0].message;
}

namespace {

/// preInput() with folders v1 (declares `id`, stored "0") › categories (holds local-only `seen`).
PreRequestInput folderInput() {
    PreRequestInput in = preInput();
    core::FolderScope outer;
    outer.path = {"v1"};
    outer.name = "v1";
    outer.values = {{"id", "0"}};
    outer.declared = {"id"};
    core::FolderScope inner;
    inner.path = {"v1", "categories"};
    inner.name = "Categories";
    inner.values = {{"seen", "yes"}};
    inner.localOnly = {"seen"};
    in.scopes.folders = {outer, inner};
    core::FolderScope storedOuter = outer;
    core::FolderScope storedInner = inner;
    storedInner.values.clear();
    in.stored->folders = {storedOuter, storedInner};
    return in;
}

} // namespace

TEST(Api, FolderGetNearest) {
    auto out = runPreRequest(
        {src("console.log(folder.get('id'), folder.get('seen'), folder.get('nope'));")},
        folderInput(), {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    EXPECT_EQ(out.run.console.at(0).text, "0 yes undefined");
}

TEST(Api, FolderSetDeclaredTarget) {
    auto out = runPreRequest({src("folder.set('id', '7');")}, folderInput(), {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    const std::vector<core::VariableEdit> expected{{core::EditScope::Folder, "id", "7", {"v1"}}};
    EXPECT_EQ(out.edits, expected);
}

TEST(Api, FolderSetLocalOnlyTarget) {
    // `seen` is local-only in the request's own folder; a parent holding it would win too.
    PreRequestInput in = folderInput();
    in.scopes.folders[0].values["shared"] = "1";
    in.scopes.folders[0].localOnly = {"shared"};
    auto out = runPreRequest({src("folder.set('shared', '2');")}, in, {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    ASSERT_EQ(out.edits.size(), 1U);
    EXPECT_EQ(out.edits[0].folder, (core::FolderPath{"v1"}));
}

TEST(Api, FolderSetFallsBackToOwnFolder) {
    auto out = runPreRequest({src("folder.set('fresh', 'x'); console.log(folder.get('fresh'));")},
                             folderInput(), {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    EXPECT_EQ(out.run.console.at(0).text, "x");
    const std::vector<core::VariableEdit> expected{
        {core::EditScope::Folder, "fresh", "x", {"v1", "categories"}}};
    EXPECT_EQ(out.edits, expected);
}

TEST(Api, FolderUnsetFallsBackToStored) {
    auto out = runPreRequest(
        {src("folder.set('id', '7'); folder.unset('id'); console.log(folder.get('id'));")},
        folderInput(), {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    EXPECT_EQ(out.run.console.at(0).text, "0");
}

TEST(Api, FolderUnsetNoHolderDoesNothing) {
    auto out = runPreRequest({src("folder.unset('nope');")}, folderInput(), {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    EXPECT_TRUE(out.edits.empty());
}

TEST(Api, FolderAtRootThrows) {
    for (const char* code : {"folder.set('a', '1');", "folder.unset('a');"}) {
        auto out = runPreRequest({src(code)}, preInput(), {}, {});
        ASSERT_TRUE(out.run.error) << code;
        EXPECT_NE(out.run.error->message.find("Error: no folder holds this request"),
                  std::string::npos)
            << out.run.error->message;
    }
    auto get = runPreRequest({src("console.log(folder.get('a'));")}, preInput(), {}, {});
    ASSERT_FALSE(get.run.error);
    EXPECT_EQ(get.run.console.at(0).text, "undefined");
}

TEST(Api, FolderSetVisibleToLaterScript) {
    auto out = runPreRequest({src("folder.set('id', '8');"), src("console.log(folder.get('id'));")},
                             folderInput(), {}, {});
    ASSERT_FALSE(out.run.error) << out.run.error->message;
    EXPECT_EQ(out.run.console.at(0).text, "8");
    EXPECT_EQ(core::toScopes(out.scopes).lookup("id").value_or(""), "8");
}
