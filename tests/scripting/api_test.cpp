#include "mr/core/variables.h"
#include "mr/scripting/api.h"
#include "script_detail.h"

#include <gtest/gtest.h>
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
    in.stored.collection = {{"base", "http://stored"}};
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
    return in;
}

} // namespace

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
    const std::vector<core::VariableEdit> expected{
        {EditScope::Environment, "token", "new"},        {EditScope::Environment, "n", "5"},
        {EditScope::Environment, "token", std::nullopt}, {EditScope::Collection, "base", "b2"},
        {EditScope::Collection, "base", std::nullopt},   {EditScope::Globals, "g", "x"},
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
    ASSERT_EQ(out.edits.size(), 2U);
    EXPECT_EQ(out.edits[0].value, "s3");
    EXPECT_EQ(out.edits[1].value, std::nullopt);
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
