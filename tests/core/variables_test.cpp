#include <gtest/gtest.h>
#include <mr/core/model.h>
#include <mr/core/variables.h>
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
