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
