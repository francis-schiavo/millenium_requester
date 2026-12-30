#include <chrono>
#include <cstdint>
#include <gtest/gtest.h>
#include <memory>
#include <mr/core/functions.h>
#include <mr/core/model.h>
#include <mr/core/variables.h>
#include <regex>
#include <string>
#include <vector>

using namespace mr::core;

TEST(Variables, SubstitutesFromScope) {
    VariableScopes s;
    s.push({{"baseUrl", "http://localhost:8080"}});
    auto r = resolveVariables("{{baseUrl}}/pets", s);
    EXPECT_EQ(r.text, "http://localhost:8080/pets");
    EXPECT_TRUE(r.unresolved.empty());
}

TEST(Variables, LaterScopeWins) {
    VariableScopes s;
    s.push({{"a", "global"}});
    s.push({{"a", "env"}});
    EXPECT_EQ(resolveVariables("{{a}}", s).text, "env");
}

TEST(Variables, TrimsSpacesInName) {
    VariableScopes s;
    s.push({{"id", "7"}});
    EXPECT_EQ(resolveVariables("/pets/{{ id }}", s).text, "/pets/7");
}

TEST(Variables, KeepsUnresolvedVerbatimAndReportsIt) {
    auto r = resolveVariables("{{baseUrl}}/pets", VariableScopes{});
    EXPECT_EQ(r.text, "{{baseUrl}}/pets");
    EXPECT_EQ(r.unresolved, std::vector<std::string>{"baseUrl"});
}

TEST(Variables, DoesNotRescanSubstitutedValues) {
    VariableScopes s;
    s.push({{"a", "{{b}}"}, {"b", "x"}});
    EXPECT_EQ(resolveVariables("{{a}}", s).text, "{{b}}");
}

TEST(Variables, UnterminatedBraceIsLiteral) {
    EXPECT_EQ(resolveVariables("a {{b", VariableScopes{}).text, "a {{b");
}

TEST(Variables, ResolveRequestCoversUrlHeadersBodyWithoutDuplicates) {
    Request req{.method = "POST",
                .url = "{{host}}/x",
                .headers = {{.name = "Authorization", .value = "Bearer {{token}}"}},
                .body = {.kind = BodyKind::Json,
                         .text = R"({"t":"{{token}}"})",
                         .contentType = "",
                         .fields = {},
                         .filePath = ""},
                .auth = {},
                .options = {}};
    VariableScopes s;
    s.push({{"host", "http://h"}});
    std::vector<std::string> missing;
    auto out = resolveRequest(req, s, missing);
    EXPECT_EQ(out.url, "http://h/x");
    EXPECT_EQ(missing, std::vector<std::string>{"token"});
}

TEST(Variables, ResolveRequestSubstitutesEnabledHeaderAndBody) {
    Request req{.method = "POST",
                .url = "http://h/x",
                .headers = {{.name = "Authorization", .value = "Bearer {{token}}"}},
                .body = {.kind = BodyKind::Json,
                         .text = R"({"t":"{{token}}"})",
                         .contentType = "",
                         .fields = {},
                         .filePath = ""},
                .auth = {},
                .options = {}};
    VariableScopes s;
    s.push({{"token", "abc"}});
    std::vector<std::string> missing;
    auto out = resolveRequest(req, s, missing);
    EXPECT_TRUE(missing.empty());
    EXPECT_EQ(out.headers[0].value, "Bearer abc");
    EXPECT_EQ(out.body.text, R"({"t":"abc"})");
}

TEST(Variables, ResolveRequestIgnoresDisabledHeadersAndUnusedBody) {
    Request req{
        .method = "GET",
        .url = "http://h/x",
        .headers = {{.name = "Authorization", .value = "Bearer {{token}}", .enabled = false}},
        .body = {.kind = BodyKind::None,
                 .text = "{{ghost}}",
                 .contentType = "",
                 .fields = {},
                 .filePath = ""},
        .auth = {},
        .options = {}};
    VariableScopes s;
    std::vector<std::string> missing;
    auto out = resolveRequest(req, s, missing);
    EXPECT_TRUE(missing.empty());
    EXPECT_EQ(out.headers[0].value, "Bearer {{token}}");
    EXPECT_EQ(out.body.text, "{{ghost}}");
}

TEST(Variables, EmptyNameIsUnresolved) {
    VariableScopes s;
    s.push({{"x", "1"}});
    auto r = resolveVariables("a{{}}b", s);
    EXPECT_EQ(r.text, "a{{}}b");
    EXPECT_EQ(r.unresolved, std::vector<std::string>{""});
}

TEST(Variables, TripleBracesKeepOuterBraces) {
    VariableScopes s;
    s.push({{"x", "v"}});
    auto r = resolveVariables("{{{x}}}", s);
    EXPECT_EQ(r.text, "{v}");
    EXPECT_TRUE(r.unresolved.empty());
}

TEST(Variables, SpacesInsideBracesAreTrimmed) {
    VariableScopes s;
    s.push({{"x", "v"}});
    auto r = resolveVariables("{{ x }}", s);
    EXPECT_EQ(r.text, "v");
    EXPECT_TRUE(r.unresolved.empty());
}

TEST(Variables, UnusedAuthFieldsAreNotResolved) {
    VariableScopes s;
    s.push({{"user", "u"}, {"pw", "p"}});
    Auth auth;
    auth.kind = AuthKind::Basic;
    auth.username = "{{user}}";
    auth.password = "{{pw}}";
    auth.token = "{{old}}"; // left over from an earlier kind
    auth.keyValue = "{{older}}";
    std::vector<std::string> unresolved;
    const Auth out = resolveAuth(auth, s, unresolved);
    EXPECT_TRUE(unresolved.empty());
    EXPECT_EQ(out.username, "u");
    EXPECT_EQ(out.password, "p");
    EXPECT_EQ(out.token, "{{old}}");

    Request request;
    request.auth = auth;
    std::vector<std::string> fromRequest;
    resolveRequest(request, s, fromRequest);
    EXPECT_TRUE(fromRequest.empty());
}

TEST(Variables, ProxyUrlResolvedOnlyForManual) {
    VariableScopes s;
    s.push({{"p", "proxy.test"}});
    Request request;
    request.options.proxyUrl = "http://{{p}}:{{port}}";
    request.options.proxy = ProxyMode::System;
    std::vector<std::string> unresolved;
    Request out = resolveRequest(request, s, unresolved);
    EXPECT_TRUE(unresolved.empty());
    EXPECT_EQ(out.options.proxyUrl, "http://{{p}}:{{port}}");

    request.options.proxy = ProxyMode::Manual;
    out = resolveRequest(request, s, unresolved);
    EXPECT_EQ(unresolved, std::vector<std::string>{"port"});
    EXPECT_EQ(out.options.proxyUrl, "http://proxy.test:{{port}}");
}

TEST(Variables, NameRule) {
    for (const char* ok : {"a", "base_url", "api_key_2", "x9"}) {
        EXPECT_TRUE(isValidVariableName(ok)) << ok;
    }
    for (const char* bad : {"", "Base", "baseUrl", "_x", "9a", "a-b", "a.b", "a b", "\xc3\xa9"}) {
        EXPECT_FALSE(isValidVariableName(bad)) << bad;
    }
}

TEST(Variables, NamespacedNames) {
    for (const char* ok : {"categories:last_id", "a:b", "a1_x:y2"}) {
        EXPECT_TRUE(isValidVariableName(ok)) << ok;
    }
    for (const char* bad : {":x", "x:", "a:b:c", "A:b", "a:B", "a::b", "1a:b", "a:1b", "a :b"}) {
        EXPECT_FALSE(isValidVariableName(bad)) << bad;
    }
    VariableScopes scopes;
    scopes.push({{"categories:last_id", "7"}});
    EXPECT_EQ(resolveVariables("/c/{{categories:last_id}}", scopes).text, "/c/7");
}

TEST(Variables, ResolveAuthCoversOAuth2) {
    VariableScopes s;
    s.push({{"x", "v"}});
    Auth auth;
    auth.kind = AuthKind::OAuth2;
    auth.oauth2.grant = OAuth2Grant::AuthorizationCode;
    auth.oauth2.authUrl = "https://{{x}}/a";
    auth.oauth2.tokenUrl = "https://{{x}}/t";
    auth.oauth2.clientId = "id-{{x}}";
    auth.oauth2.clientSecret = "{{x}}{{missing}}";
    auth.oauth2.scope = "{{x}} {{missing}}";
    auth.oauth2.callbackUrl = "http://127.0.0.1/{{x}}";
    auth.oauth2.clientAuth = OAuth2ClientAuth::Body;
    std::vector<std::string> unresolved;
    const Auth out = resolveAuth(auth, s, unresolved);
    EXPECT_EQ(out.oauth2.authUrl, "https://v/a");
    EXPECT_EQ(out.oauth2.tokenUrl, "https://v/t");
    EXPECT_EQ(out.oauth2.clientId, "id-v");
    EXPECT_EQ(out.oauth2.clientSecret, "v{{missing}}");
    EXPECT_EQ(out.oauth2.scope, "v {{missing}}");
    EXPECT_EQ(out.oauth2.callbackUrl, "http://127.0.0.1/v");
    EXPECT_EQ(out.oauth2.grant, OAuth2Grant::AuthorizationCode);
    EXPECT_EQ(out.oauth2.clientAuth, OAuth2ClientAuth::Body);
    EXPECT_EQ(unresolved, std::vector<std::string>{"missing"});
}

namespace {

FunctionContext fixedFunctionContext() {
    FunctionContext context;
    context.folderNames = {"Pets", "Petstore"};
    context.now = std::chrono::system_clock::time_point(std::chrono::milliseconds(1798124645123));
    auto counter = std::make_shared<std::uint64_t>(0);
    context.random = [counter] { return ++*counter * 0x9E3779B97F4A7C15ULL; };
    return context;
}

const std::regex
    kUuidPattern("[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}");

} // namespace

TEST(Variables, FunctionsResolveWithContext) {
    const FunctionContext context = fixedFunctionContext();
    VariableScopes s;
    const auto uuids = resolveVariables("{{Uuidv4}}/{{Uuidv4}}", s, &context);
    ASSERT_EQ(uuids.text.size(), 73U);
    const std::string first = uuids.text.substr(0, 36);
    const std::string second = uuids.text.substr(37);
    EXPECT_TRUE(std::regex_match(first, kUuidPattern)) << first;
    EXPECT_TRUE(std::regex_match(second, kUuidPattern)) << second;
    EXPECT_NE(first, second);
    EXPECT_TRUE(uuids.functionErrors.empty());

    EXPECT_EQ(resolveVariables("{{ Timestamp(\"date\") }}", s, &context).text, "2026-12-24");

    const auto unknown = resolveVariables("{{Foo}}/{{Foo}}", s, &context);
    EXPECT_EQ(unknown.text, "{{Foo}}/{{Foo}}");
    ASSERT_EQ(unknown.functionErrors.size(), 1U);
    EXPECT_EQ(unknown.functionErrors[0].text, "Foo");
    EXPECT_EQ(unknown.functionErrors[0].reason, "Unknown function Foo");
    EXPECT_TRUE(unknown.unresolved.empty());
}

TEST(Variables, FunctionsStayWithoutContext) {
    VariableScopes s;
    s.push({{"id", "7"}});
    for (const char* text : {"{{Uuidv4}}/{{Uuidv4}}", "{{ Timestamp(\"date\") }}", "{{Foo}}"}) {
        const auto withNull = resolveVariables(text, s, nullptr);
        EXPECT_EQ(withNull.text, text);
        EXPECT_TRUE(withNull.functionErrors.empty());
        EXPECT_TRUE(withNull.unresolved.empty());
        const auto twoArgs = resolveVariables(text, s);
        EXPECT_EQ(twoArgs.text, text);
        EXPECT_TRUE(twoArgs.functionErrors.empty());
        EXPECT_TRUE(twoArgs.unresolved.empty());
    }
    const auto mixed = resolveVariables("/{{id}}/{{Foo}}/{{missing}}", s, nullptr);
    EXPECT_EQ(mixed.text, "/7/{{Foo}}/{{missing}}");
    EXPECT_EQ(mixed.unresolved, std::vector<std::string>{"missing"});
}

TEST(Variables, ResolveRequestFunctions) {
    FunctionContext context = fixedFunctionContext();
    context.now = std::chrono::system_clock::now();
    VariableScopes s;
    s.push({{"host", "h"}});
    Request request;
    request.url = "http://{{host}}/{{ParentDir(0)}}?t={{Timestamp(\"iso_ms\")}}";
    request.headers = {{"X-Id", "{{Uuidv4}}", true}, {"X-Bad", "{{Nope(1)}}", true}};
    request.body.kind = BodyKind::Raw;
    request.body.text = "{{Timestamp(\"iso_ms\")}}";
    std::vector<std::string> unresolved;
    std::vector<FunctionError> errors;
    const Request out = resolveRequest(request, s, unresolved, &context, &errors);
    const std::string prefix = "http://h/Pets?t=";
    ASSERT_EQ(out.url.substr(0, prefix.size()), prefix);
    EXPECT_EQ(out.url.substr(prefix.size()), out.body.text);
    EXPECT_NE(out.body.text, request.body.text);
    EXPECT_TRUE(std::regex_match(out.headers[0].value, kUuidPattern)) << out.headers[0].value;
    EXPECT_EQ(out.headers[1].value, "{{Nope(1)}}");
    ASSERT_EQ(errors.size(), 1U);
    EXPECT_EQ(errors[0].text, "Nope(1)");
    EXPECT_EQ(errors[0].reason, "Unknown function Nope");
    EXPECT_TRUE(unresolved.empty());

    std::vector<std::string> unresolvedAsTyped;
    const Request typed = resolveRequest(request, s, unresolvedAsTyped);
    EXPECT_EQ(typed.url, "http://h/{{ParentDir(0)}}?t={{Timestamp(\"iso_ms\")}}");
    EXPECT_EQ(typed.body.text, request.body.text);
    EXPECT_TRUE(unresolvedAsTyped.empty());
}
