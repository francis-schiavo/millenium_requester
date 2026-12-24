#include "import_internal.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <mr/core/collection.h>
#include <mr/core/environment.h>
#include <mr/core/variables.h>
#include <mr/openapi/import.h>
#include <string>
#include <vector>

namespace {

using mr::core::AuthKind;
using mr::core::BodyKind;
using mr::openapi::ImportResult;
using mr::openapi::Json;
using mr::openapi::Spec;

/// A fresh temp directory removed on scope exit.
struct TempDir {
    std::filesystem::path path;
    TempDir() {
        static int counter = 0;
        path = std::filesystem::temp_directory_path() /
               ("mr_import_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
                std::to_string(counter++));
        std::filesystem::create_directories(path);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

Spec specWith(const Json& root) {
    Spec spec;
    spec.mainFile = "main.json";
    spec.files["main.json"] = root;
    spec.version = "3.1.0";
    return spec;
}

ImportResult importJson(const std::string& text) {
    return mr::openapi::importSpec(specWith(Json::parse(text)));
}

const mr::core::Variable* findVar(const mr::core::Collection& c, const std::string& name) {
    for (const auto& v : c.variables) {
        if (v.name == name) {
            return &v;
        }
    }
    return nullptr;
}

TEST(Import, PetstoreMapsToFoldersAndRequests) {
    const auto loaded =
        mr::openapi::loadSpec(std::filesystem::path(MR_OPENAPI_FIXTURES) / "petstore-30.yaml");
    ASSERT_TRUE(loaded.spec) << loaded.error;
    const auto r = mr::openapi::importSpec(*loaded.spec);
    const auto& c = r.collection;
    EXPECT_EQ(c.name, "Pet Store");
    EXPECT_EQ(r.operations, 2U);
    ASSERT_EQ(c.root.folders.size(), 1U);
    EXPECT_EQ(c.root.folders[0].name, "pets");
    EXPECT_EQ(c.root.folders[0].slug, "pets");
    EXPECT_TRUE(c.root.requests.empty());
    ASSERT_EQ(c.root.folders[0].requests.size(), 2U);
    const auto& list = c.root.folders[0].requests[0];
    EXPECT_EQ(list.name, "List pets");
    EXPECT_EQ(list.request.method, "GET");
    EXPECT_EQ(list.request.url, "{{base_url}}/pets");
    EXPECT_EQ(list.request.body.kind, BodyKind::None);
    EXPECT_TRUE(list.request.headers.empty());
    const auto& create = c.root.folders[0].requests[1];
    EXPECT_EQ(create.name, "Create a pet");
    EXPECT_EQ(create.request.method, "POST");
    EXPECT_EQ(create.request.body.kind, BodyKind::Json);
    EXPECT_EQ(create.request.body.text, "{\n  \"name\": \"string\",\n  \"tag\": \"string\"\n}");
    EXPECT_TRUE(create.preRequestScript.empty());
    EXPECT_TRUE(create.testScript.empty());
    ASSERT_NE(findVar(c, "base_url"), nullptr);
    EXPECT_EQ(findVar(c, "base_url")->value, "https://pets.example.com/v1");
    ASSERT_EQ(c.environments.size(), 1U);
    EXPECT_EQ(c.environments[0].name, "https://pets.example.com/v1");
}

TEST(Import, ParamsBecomePlaceholdersAndVariables) {
    const auto r = importJson(R"({
      "openapi":"3.1.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "paths":{"/pets/{id}":{"get":{"summary":"Get","parameters":[
        {"name":"id","in":"path","required":true,"schema":{"type":"integer","example":7}},
        {"name":"q","in":"query","required":true,"schema":{"type":"string","default":"cat"}},
        {"name":"limit","in":"query","schema":{"type":"integer","example":10}},
        {"name":"skip","in":"query","schema":{"type":"integer"}},
        {"name":"X-Trace","in":"header","required":true,"example":"abc"},
        {"name":"X-Opt","in":"header","example":"o"},
        {"name":"Accept","in":"header","required":true},
        {"name":"sid","in":"cookie"}
      ]}}}})");
    const auto& req = r.collection.root.requests.at(0).request;
    EXPECT_EQ(req.url, "{{base_url}}/pets/{{id}}?q={{q}}&limit=10");
    ASSERT_EQ(req.headers.size(), 2U);
    EXPECT_EQ(req.headers[0].name, "X-Trace");
    EXPECT_EQ(req.headers[0].value, "{{x_trace}}");
    EXPECT_TRUE(req.headers[0].enabled);
    EXPECT_EQ(req.headers[1].name, "X-Opt");
    EXPECT_EQ(req.headers[1].value, "o");
    EXPECT_FALSE(req.headers[1].enabled);
    EXPECT_EQ(findVar(r.collection, "id")->value, "7");
    EXPECT_EQ(findVar(r.collection, "q")->value, "cat");
    EXPECT_EQ(findVar(r.collection, "x_trace")->value, "abc");
    EXPECT_EQ(findVar(r.collection, "limit"), nullptr);
    ASSERT_EQ(r.warnings.size(), 1U);
    EXPECT_EQ(r.warnings[0].message, "Cookie parameter \"sid\" is not imported");
}

TEST(Import, OptionalQueryParamsNeverUnresolved) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "paths":{"/a":{"get":{"parameters":[
        {"name":"opt","in":"query","schema":{"type":"string"}}]}}}})");
    EXPECT_EQ(r.collection.root.requests.at(0).request.url, "{{base_url}}/a");
}

void collectRequests(const mr::core::Folder& folder,
                     std::vector<const mr::core::RequestItem*>& out) {
    for (const auto& r : folder.requests) {
        out.push_back(&r);
    }
    for (const auto& f : folder.folders) {
        collectRequests(f, out);
    }
}

void expectNoUnresolved(const ImportResult& r, const std::string& label) {
    const std::string env =
        r.collection.environments.empty() ? std::string() : r.collection.environments.at(0).slug;
    mr::core::LocalState local;
    for (const auto& v : r.collection.variables) {
        if (v.secret) {
            local.collection[v.name] = "secret-value";
        }
    }
    const auto scopes = mr::core::buildScopes(
        r.collection, r.collection.environments.empty() ? nullptr : &env, local, {});
    std::vector<const mr::core::RequestItem*> all;
    collectRequests(r.collection.root, all);
    EXPECT_FALSE(all.empty()) << label;
    for (const auto* item : all) {
        std::vector<std::string> unresolved;
        (void)mr::core::resolveRequest(item->request, scopes, unresolved);
        (void)mr::core::resolveAuth(item->request.auth, scopes, unresolved);
        EXPECT_TRUE(unresolved.empty()) << label << ": " << item->name;
    }
    std::vector<std::string> unresolved;
    (void)mr::core::resolveAuth(r.collection.auth, scopes, unresolved);
    EXPECT_TRUE(unresolved.empty()) << label;
}

ImportResult importFixture(const std::string& relative) {
    const auto loaded =
        mr::openapi::loadSpec(std::filesystem::path(MR_OPENAPI_FIXTURES) / relative);
    EXPECT_TRUE(loaded.spec) << loaded.error;
    return loaded.spec ? mr::openapi::importSpec(*loaded.spec) : ImportResult{};
}

TEST(Import, ImportedRequestsHaveNoUnresolvedPlaceholders) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},
      "servers":[{"url":"https://{host}/v1","variables":{"host":{"default":"h.example"}}}],
      "security":[{"b":[]}],
      "components":{"securitySchemes":{"b":{"type":"http","scheme":"bearer"},
        "k":{"type":"apiKey","in":"query","name":"key"}}},
      "paths":{"/a/{id}":{"parameters":[{"name":"id","in":"path","required":true,
          "schema":{"type":"string"}}],
        "get":{"tags":["t"],"parameters":[{"name":"q","in":"query","required":true,"schema":{"type":"integer"}},
          {"name":"o","in":"query","schema":{"type":"string"}}],"security":[{"k":[]}]},
        "post":{"requestBody":{"content":{"application/json":{"schema":{"type":"object",
          "properties":{"a":{"type":"string"}}}}}}}}}})");
    expectNoUnresolved(r, "inline");
    EXPECT_EQ(findVar(r.collection, "base_url")->value, "https://h.example/v1");
    expectNoUnresolved(importFixture("petstore-30.yaml"), "petstore-30");
    expectNoUnresolved(importFixture("petstore-31.json"), "petstore-31");
    expectNoUnresolved(importFixture("braces-30.yaml"), "braces");
    expectNoUnresolved(importFixture("split-paths/main.yaml"), "split-paths");
}

TEST(Import, ServersBecomeEnvironments) {
    auto r = importJson(R"({
      "openapi":"3.1.0","info":{"title":"T"},"servers":[
        {"url":"https://prod.example","description":"Production"},
        {"url":"https://stage.example","description":"Production"},
        {"url":"https://dev.example"}],"paths":{}})");
    const auto& c = r.collection;
    EXPECT_EQ(findVar(c, "base_url")->value, "https://prod.example");
    ASSERT_EQ(c.environments.size(), 3U);
    EXPECT_EQ(c.environments[0].name, "Production");
    EXPECT_EQ(c.environments[0].slug, "production");
    EXPECT_EQ(c.environments[1].slug, "production-2");
    EXPECT_EQ(c.environments[2].name, "https://dev.example");
    EXPECT_EQ(c.environments[2].variables.at(0).value, "https://dev.example");
    EXPECT_TRUE(r.warnings.empty());

    r = importJson(R"({"openapi":"3.1.0","info":{"title":"T"},"paths":{}})");
    EXPECT_EQ(findVar(r.collection, "base_url")->value, "");
    EXPECT_TRUE(r.collection.environments.empty());
    ASSERT_EQ(r.warnings.size(), 1U);
    EXPECT_EQ(r.warnings[0].message, "No servers; set base_url");
}

TEST(Import, SecuritySchemesMapToAuth) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "security":[{"bearer":[]}],
      "components":{"securitySchemes":{
        "bearer":{"type":"http","scheme":"bearer"},
        "basic":{"type":"http","scheme":"basic"},
        "hk":{"type":"apiKey","in":"header","name":"X-Key"},
        "qk":{"type":"apiKey","in":"query","name":"k"},
        "ck":{"type":"apiKey","in":"cookie","name":"c"},
        "oa":{"type":"oauth2","flows":{}}}},
      "paths":{"/a":{
        "get":{"summary":"inherit"},
        "put":{"summary":"same","security":[{"bearer":[]}]},
        "post":{"summary":"none","security":[]},
        "delete":{"summary":"basic","security":[{"basic":[]}]},
        "options":{"summary":"hk","security":[{"hk":[]}]},
        "head":{"summary":"qk","security":[{"qk":[]}]},
        "patch":{"summary":"ck","security":[{"ck":[]}]},
        "trace":{"summary":"oa","security":[{"oa":[]}]}}}})");
    const auto& c = r.collection;
    EXPECT_EQ(c.auth.kind, AuthKind::Bearer);
    EXPECT_EQ(c.auth.token, "{{bearer_token}}");
    const auto at = [&](std::size_t i) -> const mr::core::Auth& {
        return c.root.requests.at(i).request.auth;
    };
    EXPECT_EQ(at(0).kind, AuthKind::Inherit);
    EXPECT_EQ(at(1).kind, AuthKind::Inherit);
    EXPECT_EQ(at(2).kind, AuthKind::None);
    EXPECT_EQ(at(3).kind, AuthKind::Basic);
    EXPECT_EQ(at(3).username, "{{username}}");
    EXPECT_EQ(at(3).password, "{{password}}");
    EXPECT_EQ(at(4).kind, AuthKind::ApiKey);
    EXPECT_EQ(at(4).keyName, "X-Key");
    EXPECT_EQ(at(4).keyValue, "{{api_key}}");
    EXPECT_EQ(at(4).in, mr::core::ApiKeyIn::Header);
    EXPECT_EQ(at(5).keyValue, "{{api_key_2}}");
    EXPECT_EQ(at(5).in, mr::core::ApiKeyIn::Query);
    EXPECT_EQ(at(6).kind, AuthKind::None);
    EXPECT_EQ(at(7).kind, AuthKind::None);
    for (const char* name : {"bearer_token", "password", "api_key", "api_key_2"}) {
        ASSERT_NE(findVar(c, name), nullptr) << name;
        EXPECT_TRUE(findVar(c, name)->secret) << name;
        EXPECT_TRUE(findVar(c, name)->value.empty()) << name;
    }
    ASSERT_NE(findVar(c, "username"), nullptr);
    EXPECT_FALSE(findVar(c, "username")->secret);
    ASSERT_EQ(r.warnings.size(), 2U);
    EXPECT_EQ(r.warnings[0].message,
              "Security scheme \"ck\" (apiKey) is not supported; set the auth by hand");
    EXPECT_EQ(r.warnings[1].message,
              "Security scheme \"oa\" (oauth2) is not supported; set the auth by hand");
}

TEST(Import, DuplicateAndUnsafeNamesGetUniqueSlugs) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "paths":{
        "/a":{"get":{"summary":"List pets","tags":["environments"]}},
        "/b":{"get":{"summary":"List pets","tags":["environments"]}},
        "/c":{"get":{"summary":"List pets","tags":["../x"]}},
        "/pets/{id}":{"get":{}},
        "/d":{"get":{"summary":"Zażółć gęślą"}},
        "/e":{"get":{"summary":"Environments"}}}})");
    const auto& root = r.collection.root;
    ASSERT_EQ(root.folders.size(), 2U);
    EXPECT_EQ(root.folders[0].name, "environments");
    EXPECT_EQ(root.folders[0].slug, "environments-2");
    EXPECT_EQ(root.folders[1].name, "../x");
    EXPECT_EQ(root.folders[1].slug, "x");
    ASSERT_EQ(root.folders[0].requests.size(), 2U);
    EXPECT_EQ(root.folders[0].requests[0].slug, "list-pets");
    EXPECT_EQ(root.folders[0].requests[1].slug, "list-pets-2");
    EXPECT_EQ(root.folders[0].requests[1].name, "List pets");
    ASSERT_EQ(root.requests.size(), 3U);
    EXPECT_EQ(root.requests[2].name, "Environments");
    EXPECT_EQ(root.requests[2].slug, "environments-2-2");
    EXPECT_EQ(root.requests[0].name, "GET /pets/{id}");
    EXPECT_EQ(root.requests[0].slug, "get-pets-id");
    EXPECT_EQ(root.requests[1].name, "Zażółć gęślą");
}

TEST(Import, PathLevelParamsMerge) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "paths":{"/p/{id}":{
        "parameters":[{"name":"id","in":"path","schema":{"type":"string","example":"a"}},
                      {"name":"v","in":"query","required":true,"schema":{"type":"string","example":"1"}}],
        "get":{"parameters":[{"name":"v","in":"query","required":false,"schema":{"type":"string","example":"2"}}]},
        "post":{}}}})");
    EXPECT_EQ(r.collection.root.requests.at(0).request.url, "{{base_url}}/p/{{id}}?v=2");
    EXPECT_EQ(r.collection.root.requests.at(1).request.url, "{{base_url}}/p/{{id}}?v={{v}}");
    EXPECT_EQ(findVar(r.collection, "id")->value, "a");
}

TEST(Import, BodiesByContentType) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "paths":{
        "/form":{"post":{"summary":"form","requestBody":{"content":{
          "text/plain":{"example":"hi"},
          "application/x-www-form-urlencoded":{"example":{"a":1,"b":"x"}}}}}},
        "/multi":{"post":{"summary":"multi","requestBody":{"content":{"multipart/form-data":{
          "schema":{"type":"object","properties":{"file":{"type":"string","format":"binary"},
            "n":{"type":"string","example":"v"}}}}}}}},
        "/raw":{"post":{"summary":"raw","requestBody":{"content":{"text/plain":{"example":"hi"}}}}},
        "/vnd":{"post":{"summary":"vnd","requestBody":{"content":{"application/vnd.a+json":{"example":{"k":1}}}}}}}})");
    const auto& rs = r.collection.root.requests;
    ASSERT_EQ(rs.size(), 4U);
    EXPECT_EQ(rs[0].request.body.kind, BodyKind::Form);
    ASSERT_EQ(rs[0].request.body.fields.size(), 2U);
    EXPECT_EQ(rs[0].request.body.fields[0].value, "1");
    EXPECT_EQ(rs[1].request.body.kind, BodyKind::Multipart);
    ASSERT_EQ(rs[1].request.body.fields.size(), 2U);
    EXPECT_TRUE(rs[1].request.body.fields[0].isFile);
    EXPECT_FALSE(rs[1].request.body.fields[0].enabled);
    EXPECT_EQ(rs[1].request.body.fields[1].value, "v");
    EXPECT_EQ(rs[2].request.body.kind, BodyKind::Raw);
    EXPECT_EQ(rs[2].request.body.contentType, "text/plain");
    EXPECT_EQ(rs[2].request.body.text, "hi");
    EXPECT_EQ(rs[3].request.body.kind, BodyKind::Json);
    EXPECT_EQ(rs[3].request.body.contentType, "application/vnd.a+json");
}

TEST(Import, FolderOrderFollowsTagsThenAppearance) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"tags":[{"name":"b"},{"name":"a"}],
      "paths":{"/1":{"get":{"tags":["c"]}},"/2":{"get":{"tags":["a"]}},"/3":{"get":{"tags":["b"]}}}})");
    const auto& f = r.collection.root.folders;
    ASSERT_EQ(f.size(), 3U);
    EXPECT_EQ(f[0].name, "b");
    EXPECT_EQ(f[1].name, "a");
    EXPECT_EQ(f[2].name, "c");
}

TEST(Import, ThousandOperationsImportQuickly) {
    Json paths = Json::object();
    for (int i = 0; i < 1000; ++i) {
        paths["/r" + std::to_string(i) + "/{id}"] = {{"get",
                                                      {{"summary", "Op " + std::to_string(i)},
                                                       {"tags", {"tag" + std::to_string(i % 50)}},
                                                       {"parameters",
                                                        {{{"name", "id"},
                                                          {"in", "path"},
                                                          {"required", true},
                                                          {"schema", {{"type", "string"}}}}}}}}};
    }
    const Json doc = {{"openapi", "3.0.0"},
                      {"info", {{"title", "Big"}}},
                      {"servers", {{{"url", "https://x"}}}},
                      {"paths", paths}};
    const TempDir tmp;
    const auto file = tmp.path / "big.json";
    {
        std::ofstream out(file, std::ios::binary);
        out << doc.dump();
    }
    const auto start = std::chrono::steady_clock::now();
    const auto loaded = mr::openapi::loadSpec(file);
    ASSERT_TRUE(loaded.spec) << loaded.error;
    const auto r = mr::openapi::importSpec(*loaded.spec);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_EQ(r.operations, 1000U);
    EXPECT_EQ(r.collection.root.folders.size(), 50U);
    EXPECT_LT(elapsed, std::chrono::seconds(5));
}

TEST(Import, SplitPathItemResolvesRefsInItsOwnFile) {
    const auto r = importFixture("split-paths/main.yaml");
    EXPECT_TRUE(r.warnings.empty()) << (r.warnings.empty() ? "" : r.warnings[0].message);
    ASSERT_EQ(r.collection.root.requests.size(), 1U);
    const auto& req = r.collection.root.requests[0].request;
    EXPECT_EQ(req.url, "{{base_url}}/pets/{{id}}?q={{q}}");
    EXPECT_EQ(req.body.kind, BodyKind::Json);
    EXPECT_EQ(req.body.text, "{\n  \"name\": \"Rex\"\n}");
    EXPECT_EQ(findVar(r.collection, "id")->value, "7");
}

TEST(Import, SharedHugeParamExampleIsNotCopied) {
    Json paths = Json::object();
    for (int i = 0; i < 1000; ++i) {
        paths["/p" + std::to_string(i)] = {
            {"get", {{"parameters", {{{"$ref", "#/components/parameters/Big"}}}}}}};
    }
    const Json doc = {
        {"openapi", "3.0.0"},
        {"info", {{"title", "T"}}},
        {"servers", {{{"url", "https://x"}}}},
        {"paths", paths},
        {"components",
         {{"parameters",
           {{"Big",
             {{"name", "q"}, {"in", "query"}, {"example", std::string(1024 * 1024, 'a')}}}}}}}};
    const auto start = std::chrono::steady_clock::now();
    const auto r = mr::openapi::importSpec(specWith(doc));
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_LT(elapsed, std::chrono::seconds(5));
    EXPECT_EQ(r.operations, 1000U);
    for (const auto& item : r.collection.root.requests) {
        EXPECT_EQ(item.request.url.rfind("{{base_url}}/p", 0), 0U);
        EXPECT_EQ(item.request.url.find('?'), std::string::npos);
        EXPECT_LT(item.request.url.size(), 4096U);
    }
    ASSERT_FALSE(r.warnings.empty());
    EXPECT_EQ(r.warnings[0].message, "Example of parameter \"q\" is longer than 4 KB; not used");
}

Json bodyDoc(std::size_t chars, int ops) {
    Json paths = Json::object();
    for (int i = 0; i < ops; ++i) {
        paths["/b" + std::to_string(i)] = {
            {"post",
             {{"summary", "B" + std::to_string(i)},
              {"requestBody", {{"$ref", "#/components/requestBodies/Big"}}}}}};
    }
    return {
        {"openapi", "3.0.0"},
        {"info", {{"title", "T"}}},
        {"servers", {{{"url", "https://x"}}}},
        {"paths", paths},
        {"components",
         {{"requestBodies",
           {{"Big",
             {{"content", {{"application/json", {{"example", std::string(chars, 'a')}}}}}}}}}}}};
}

TEST(Import, HugeBodyExampleIsRefused) {
    const auto start = std::chrono::steady_clock::now();
    const auto r = mr::openapi::importSpec(specWith(bodyDoc(1'100'000, 200)));
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));
    for (const auto& item : r.collection.root.requests) {
        EXPECT_EQ(item.request.body.kind, BodyKind::Json);
        EXPECT_TRUE(item.request.body.text.empty());
    }
    ASSERT_FALSE(r.warnings.empty());
    EXPECT_EQ(r.warnings[0].message, "Example body of \"B0\" is larger than 1 MB; not used");
}

TEST(Import, ImportWideTextBudgetCutsExamples) {
    const auto start = std::chrono::steady_clock::now();
    const auto r = mr::openapi::importSpec(specWith(bodyDoc(1'000'000, 200)));
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));
    std::size_t total = 0;
    std::size_t filled = 0;
    for (const auto& item : r.collection.root.requests) {
        total += item.request.body.text.size();
        filled += item.request.body.text.empty() ? 0 : 1;
    }
    EXPECT_LE(total, 128U * 1024 * 1024);
    EXPECT_GT(filled, 100U);
    EXPECT_LT(filled, 200U);
    std::size_t cuts = 0;
    for (const auto& w : r.warnings) {
        cuts += w.message == "Import examples cut at 128 MB" ? 1 : 0;
    }
    EXPECT_EQ(cuts, 1U);
}

TEST(Import, DoubleBracesInExamplesNeverBecomePlaceholders) {
    const auto r = importFixture("braces-30.yaml");
    const auto& c = r.collection;
    const auto& search = c.root.requests.at(0).request;
    EXPECT_EQ(search.url, "{{base_url}}/search");
    ASSERT_EQ(search.headers.size(), 1U);
    EXPECT_EQ(search.headers[0].value, "");
    const auto& post = c.root.requests.at(1).request;
    EXPECT_NE(post.body.text.find("{\\u007b"), std::string::npos);
    EXPECT_EQ(post.body.text.find("{{"), std::string::npos);
    const Json parsed = Json::parse(post.body.text);
    EXPECT_EQ(parsed["t"], "{{nope}}");
    EXPECT_EQ(parsed["{{key}}"], "{{{x}}}");
    EXPECT_EQ(c.root.requests.at(2).request.body.fields.at(0).value, "");
    EXPECT_EQ(c.root.requests.at(3).request.body.text, "");
    bool warned = false;
    for (const auto& w : r.warnings) {
        warned = warned || w.message == "Example of \"a\" contains \"{{\"; not used";
    }
    EXPECT_TRUE(warned);
}

TEST(Import, HeaderParametersAreChecked) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "paths":{"/a":{"get":{"parameters":[
        {"name":"Bad Header: evil\r\nX-Inj","in":"header","required":true},
        {"name":"X-Ok","in":"header","required":true,"example":"a\r\nX-Evil: 1"},
        {"name":"X-Opt","in":"header","example":"b\nc"}]}}}})");
    const auto& req = r.collection.root.requests.at(0).request;
    ASSERT_EQ(req.headers.size(), 2U);
    EXPECT_EQ(req.headers[0].name, "X-Ok");
    EXPECT_EQ(findVar(r.collection, "x_ok")->value, "");
    EXPECT_EQ(req.headers[1].value, "");
    ASSERT_GE(r.warnings.size(), 1U);
    EXPECT_EQ(r.warnings[0].message,
              "Header parameter \"Bad Header: evil\r\nX-Inj\" is not a valid header name; skipped");
}

TEST(Import, ParameterNamesNeverShadowReservedVariables) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "security":[{"b":[]}],
      "components":{"securitySchemes":{"b":{"type":"http","scheme":"bearer"}}},
      "paths":{"/a/{baseUrl}/{bearerToken}":{"get":{"parameters":[
        {"name":" pad ","in":"query","required":true,"example":"v"},
        {"name":"a b","in":"query","required":true,"example":"v"}]}}}})");
    const auto& c = r.collection;
    EXPECT_EQ(
        c.root.requests.at(0).request.url,
        "{{base_url}}/a/{{param_base_url}}/{{param_bearer_token}}?%20pad%20={{pad}}&a%20b={{a_b}}");
    EXPECT_TRUE(findVar(c, "bearer_token")->secret);
    EXPECT_TRUE(findVar(c, "bearer_token")->value.empty());
    EXPECT_NE(findVar(c, "param_bearer_token"), nullptr);
    EXPECT_FALSE(findVar(c, "param_bearer_token")->secret);
    EXPECT_EQ(findVar(c, "base_url")->value, "https://x");
}

TEST(Import, WarnsForRelativeServerUndeclaredPathParamAndAndSchemes) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"/v1"}],
      "security":[{"b":[],"k":[]}],
      "components":{"securitySchemes":{"b":{"type":"http","scheme":"bearer"},
        "k":{"type":"apiKey","in":"header","name":"X-K"}}},
      "paths":{"/a/{x}":{"get":{}}}})");
    std::vector<std::string> messages;
    for (const auto& w : r.warnings) {
        messages.push_back(w.message);
    }
    const auto has = [&](const std::string& m) {
        return std::ranges::find(messages, m) != messages.end();
    };
    EXPECT_TRUE(has("Server URL \"/v1\" is relative; set base_url"));
    EXPECT_TRUE(has("Path parameter \"x\" is not declared"));
    EXPECT_TRUE(has("Security requirement combines several schemes; only \"b\" is used"));
}

TEST(Import, SharedOversizedBodyIsBuiltOnceAndWarnsOnce) {
    const auto start = std::chrono::steady_clock::now();
    const auto r = mr::openapi::importSpec(specWith(bodyDoc(8'000'000, 1000)));
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));
    EXPECT_EQ(r.operations, 1000U);
    for (const auto& item : r.collection.root.requests) {
        EXPECT_EQ(item.request.body.kind, BodyKind::Json);
        EXPECT_TRUE(item.request.body.text.empty());
    }
    EXPECT_LE(r.warnings.size(), 2U);
}

TEST(Import, SharedBodyIsChargedPerUse) {
    const auto r = mr::openapi::importSpec(specWith(bodyDoc(1'000'000, 200)));
    std::size_t same = 0;
    for (const auto& item : r.collection.root.requests) {
        same += item.request.body.text.size() == 1'000'000U + 2U ? 1 : 0;
    }
    EXPECT_GT(same, 100U);
    EXPECT_LT(same, 200U);
}

std::vector<std::string> messagesOf(const ImportResult& r) {
    std::vector<std::string> out;
    for (const auto& w : r.warnings) {
        out.push_back(w.message);
    }
    return out;
}

bool contains(const std::vector<std::string>& v, const std::string& m) {
    return std::ranges::find(v, m) != v.end();
}

TEST(Import, NamesWithDoubleBracesAreSkipped) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "components":{"securitySchemes":{"k":{"type":"apiKey","in":"query","name":"{{kq}}"}}},
      "paths":{
        "/form":{"post":{"requestBody":{"content":{"application/x-www-form-urlencoded":{
          "example":{"{{fname}}":"a","ok":"b"}}}}}},
        "/multi":{"post":{"requestBody":{"content":{"multipart/form-data":{"schema":{
          "type":"object","properties":{"{{mname}}":{"type":"string"},"fine":{"type":"string"}}}}}}}},
        "/key":{"get":{"security":[{"k":[]}],"parameters":[
          {"name":"{{qn}}","in":"query","required":true,"example":"1"},
          {"name":"{{hn}}","in":"header","required":true,"example":"1"},
          {"name":"ok","in":"query","example":"{{lit}}"}]}},
        "/p/{{pn}}":{"get":{}}}})");
    const auto m = messagesOf(r);
    EXPECT_TRUE(contains(m, "Name \"{{fname}}\" contains \"{{\"; skipped"));
    EXPECT_TRUE(contains(m, "Name \"{{mname}}\" contains \"{{\"; skipped"));
    EXPECT_TRUE(contains(m, "Name \"{{kq}}\" contains \"{{\"; skipped"));
    EXPECT_TRUE(contains(m, "Name \"{{qn}}\" contains \"{{\"; skipped"));
    EXPECT_TRUE(contains(m, "Name \"{{hn}}\" contains \"{{\"; skipped"));
    EXPECT_TRUE(contains(m, "Example of \"ok\" contains \"{{\"; not used"));
    const auto& rs = r.collection.root.requests;
    ASSERT_EQ(rs.size(), 4U);
    ASSERT_EQ(rs[0].request.body.fields.size(), 1U);
    EXPECT_EQ(rs[0].request.body.fields[0].name, "ok");
    ASSERT_EQ(rs[1].request.body.fields.size(), 1U);
    EXPECT_EQ(rs[1].request.body.fields[0].name, "fine");
    EXPECT_EQ(rs[2].request.auth.kind, AuthKind::Inherit);
    EXPECT_EQ(rs[2].request.url, "{{base_url}}/key");
    EXPECT_TRUE(rs[2].request.headers.empty());
    expectNoUnresolved(r, "names");
}

TEST(Import, LineBreakInSharedValueNeverReachesAHeader) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "paths":{
        "/a":{"get":{"parameters":[
          {"name":"X-Ok","in":"query","required":true,"example":"a\r\nX-Evil: 1"}]}},
        "/b":{"get":{"parameters":[{"name":"X-Ok","in":"header","required":true}]}},
        "/p/{X-P}":{"get":{"parameters":[
          {"name":"X-P","in":"path","example":"p\r\nX-Evil2: 2"},
          {"name":"X-P","in":"header","required":true}]}}}})");
    EXPECT_TRUE(contains(messagesOf(r), "Example of \"x_ok\" contains a line break; not used"));
    for (const auto& v : r.collection.variables) {
        EXPECT_EQ(v.value.find_first_of("\r\n"), std::string::npos) << v.name;
    }
    EXPECT_EQ(findVar(r.collection, "x_ok")->value, "");
}

TEST(Import, OversizedExampleBehindSchemaRefIsChargedOnce) {
    Json paths = Json::object();
    for (int i = 0; i < 200; ++i) {
        paths["/r" + std::to_string(i)] = {
            {"post",
             {{"requestBody",
               {{"content",
                 {{"application/json", {{"schema", {{"$ref", "#/components/schemas/Big"}}}}}}}}}}}};
    }
    const Json doc = {
        {"openapi", "3.0.0"},
        {"info", {{"title", "T"}}},
        {"paths", paths},
        {"components",
         {{"schemas", {{"Big", {{"type", "string"}, {"example", std::string(8'000'000, 'a')}}}}}}}};
    const auto start = std::chrono::steady_clock::now();
    const auto r = mr::openapi::importSpec(specWith(doc));
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));
    EXPECT_EQ(r.operations, 200U);
    EXPECT_LE(r.warnings.size(), 2U);
    for (const auto& item : r.collection.root.requests) {
        EXPECT_TRUE(item.request.body.text.empty());
    }
}

TEST(Import, RefusedJsonExampleIsStillTriedAsRawText) {
    // 600,000 quotes: 1.2 MB as JSON text (refused), 0.6 MB as raw text (fits).
    const Json content = {{"schema", {{"$ref", "#/components/schemas/Quotes"}}}};
    const Json doc = {
        {"openapi", "3.0.0"},
        {"info", {{"title", "T"}}},
        {"paths",
         {{"/a",
           {{"post",
             {{"summary", "A"}, {"requestBody", {{"content", {{"application/json", content}}}}}}}}},
          {"/b",
           {{"post",
             {{"summary", "B"}, {"requestBody", {{"content", {{"text/plain", content}}}}}}}}}}},
        {"components",
         {{"schemas",
           {{"Quotes", {{"type", "string"}, {"example", std::string(600'000, '"')}}}}}}}};
    const auto r = mr::openapi::importSpec(specWith(doc));
    ASSERT_EQ(r.collection.root.requests.size(), 2U);
    for (const auto& item : r.collection.root.requests) {
        if (item.name == "A") {
            EXPECT_TRUE(item.request.body.text.empty());
        } else {
            EXPECT_EQ(item.request.body.text.size(), 600'000U);
        }
    }
    std::size_t refused = 0;
    for (const auto& w : r.warnings) {
        refused += w.message.find("larger than 1 MB") != std::string::npos ? 1 : 0;
    }
    EXPECT_EQ(refused, 1U);
}

TEST(Import, RefusedExampleChargedOnce) {
    // Two distinct 8 MB examples, each used by 100 operations through its own inline media type:
    // one through `examples` + `$ref`, one through a schema `$ref`.
    Json paths = Json::object();
    for (int i = 0; i < 100; ++i) {
        paths["/e" + std::to_string(i)] = {
            {"post",
             {{"requestBody",
               {{"content",
                 {{"application/json",
                   {{"examples", {{"big", {{"$ref", "#/components/examples/Big1"}}}}}}}}}}}}}};
        paths["/s" + std::to_string(i)] = {
            {"post",
             {{"requestBody",
               {{"content",
                 {{"application/json",
                   {{"schema", {{"$ref", "#/components/schemas/Big2"}}}}}}}}}}}};
    }
    paths["/z-small"] = {
        {"post",
         {{"summary", "Small"},
          {"requestBody", {{"content", {{"application/json", {{"example", {{"a", 1}}}}}}}}}}}};
    const Json doc = {
        {"openapi", "3.0.0"},
        {"info", {{"title", "T"}}},
        {"paths", paths},
        {"components",
         {{"examples", {{"Big1", {{"value", std::string(8'000'000, 'a')}}}}},
          {"schemas",
           {{"Big2", {{"type", "string"}, {"example", std::string(8'000'000, 'b')}}}}}}}};
    const auto start = std::chrono::steady_clock::now();
    const auto r = mr::openapi::importSpec(specWith(doc));
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));
    EXPECT_EQ(r.operations, 201U);
    EXPECT_LE(r.warnings.size(), 4U);
    for (const auto& w : r.warnings) {
        EXPECT_NE(w.message, "Import examples cut at 128 MB");
    }
    std::size_t filled = 0;
    for (const auto& item : r.collection.root.requests) {
        filled += item.request.body.text.empty() ? 0 : 1;
    }
    EXPECT_EQ(filled, 1U); // the small example is still used: the budget was not spent
}

} // namespace
namespace {

TEST(Import, ToSnakeCase) {
    using mr::openapi::detail::toSnakeCase;
    EXPECT_EQ(toSnakeCase("petId"), "pet_id");
    EXPECT_EQ(toSnakeCase("HTTPCode"), "http_code");
    EXPECT_EQ(toSnakeCase("x-trace-id"), "x_trace_id");
    EXPECT_EQ(toSnakeCase("2fa"), "v_2fa");
    EXPECT_EQ(toSnakeCase("__a__b"), "a_b");
    EXPECT_EQ(toSnakeCase(""), "v");
    EXPECT_EQ(toSnakeCase("X-Trace"), "x_trace");
    EXPECT_EQ(toSnakeCase("baseUrl"), "base_url");
    EXPECT_EQ(toSnakeCase("v2Name"), "v2_name");
    EXPECT_EQ(toSnakeCase(" a b "), "a_b");
    EXPECT_EQ(toSnakeCase("{x}"), "x");
    EXPECT_EQ(toSnakeCase("caf\xc3\xa9"), "caf");
    EXPECT_EQ(toSnakeCase("--"), "v");
}

TEST(Import, SnakeCaseNames) {
    const auto loaded =
        mr::openapi::loadSpec(std::filesystem::path(MR_OPENAPI_FIXTURES) / "petstore-30.yaml");
    ASSERT_TRUE(loaded.spec) << loaded.error;
    const auto pets = mr::openapi::importSpec(*loaded.spec);
    EXPECT_EQ(pets.collection.root.folders.at(0).requests.at(0).request.url, "{{base_url}}/pets");
    ASSERT_NE(findVar(pets.collection, "base_url"), nullptr);
    ASSERT_EQ(pets.collection.environments.size(), 1U);
    EXPECT_EQ(pets.collection.environments[0].variables.at(0).name, "base_url");

    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "security":[{"bearer":[]}],
      "components":{"securitySchemes":{
        "bearer":{"type":"http","scheme":"bearer"},
        "basic":{"type":"http","scheme":"basic"},
        "hk":{"type":"apiKey","in":"header","name":"X-Key"},
        "qk":{"type":"apiKey","in":"query","name":"k"}}},
      "paths":{"/pets/{petId}":{
        "get":{"summary":"get","parameters":[
          {"name":"petId","in":"path","required":true,"example":7},
          {"name":"HTTPCode","in":"query","required":true,"example":1},
          {"name":"X-Trace-Id","in":"header","required":true,"example":"t"}]},
        "put":{"summary":"hk","security":[{"hk":[]}]},
        "post":{"summary":"qk","security":[{"qk":[]}]},
        "delete":{"summary":"basic","security":[{"basic":[]}]}}}})");
    const auto& c = r.collection;
    const auto at = [&](std::size_t i) -> const mr::core::Request& {
        return c.root.requests.at(i).request;
    };
    EXPECT_EQ(at(0).url, "{{base_url}}/pets/{{pet_id}}?HTTPCode={{http_code}}");
    EXPECT_EQ(at(0).headers.at(0).value, "{{x_trace_id}}");
    EXPECT_EQ(findVar(c, "pet_id")->value, "7");
    EXPECT_EQ(c.auth.token, "{{bearer_token}}");
    EXPECT_EQ(at(1).auth.keyValue, "{{api_key}}");
    EXPECT_EQ(at(2).auth.keyValue, "{{api_key_2}}");
    EXPECT_EQ(at(3).auth.username, "{{username}}");
    EXPECT_EQ(at(3).auth.password, "{{password}}");
    for (const char* name : {"bearer_token", "api_key", "api_key_2", "password"}) {
        ASSERT_NE(findVar(c, name), nullptr) << name;
        EXPECT_TRUE(findVar(c, name)->secret) << name;
    }
    for (const auto* result : {&pets, &r}) {
        for (const auto& v : result->collection.variables) {
            EXPECT_TRUE(mr::core::isValidVariableName(v.name)) << v.name;
        }
        for (const auto& e : result->collection.environments) {
            for (const auto& v : e.variables) {
                EXPECT_TRUE(mr::core::isValidVariableName(v.name)) << v.name;
            }
        }
    }
}

TEST(Import, SnakeCaseClash) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "paths":{"/a/{petId}/{pet_id}":{"get":{"parameters":[
        {"name":"petId","in":"path","required":true,"example":"1"},
        {"name":"pet_id","in":"path","required":true,"example":"2"}]}},
        "/b/{pet_id}/{petId}":{"get":{}}}})");
    const auto& c = r.collection;
    EXPECT_EQ(c.root.requests.at(0).request.url, "{{base_url}}/a/{{pet_id}}/{{pet_id_2}}");
    EXPECT_EQ(c.root.requests.at(1).request.url, "{{base_url}}/b/{{pet_id_2}}/{{pet_id}}");
    EXPECT_EQ(findVar(c, "pet_id")->value, "1");
    EXPECT_EQ(findVar(c, "pet_id_2")->value, "2");
}

TEST(Import, OAuth2AuthorizationCode) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://api.example.com/v1"}],
      "security":[{"oauth":["read:pets"]}],
      "components":{"securitySchemes":{"oauth":{"type":"oauth2","flows":{
        "clientCredentials":{"tokenUrl":"https://auth.example.com/cc","scopes":{}},
        "authorizationCode":{"authorizationUrl":"https://auth.example.com/authorize",
          "tokenUrl":"https://auth.example.com/token",
          "scopes":{"read:pets":"","write:pets":""}}}}}},
      "paths":{"/pets":{
        "get":{"summary":"list"},
        "post":{"summary":"add","security":[{"oauth":["write:pets","read:pets"]}]}}}})");
    const auto& c = r.collection;
    ASSERT_EQ(c.auth.kind, AuthKind::OAuth2);
    const auto& o = c.auth.oauth2;
    EXPECT_EQ(o.grant, mr::core::OAuth2Grant::AuthorizationCode);
    EXPECT_EQ(o.authUrl, "https://auth.example.com/authorize");
    EXPECT_EQ(o.tokenUrl, "https://auth.example.com/token");
    EXPECT_EQ(o.scope, "read:pets write:pets");
    EXPECT_EQ(o.clientId, "{{client_id}}");
    EXPECT_TRUE(o.clientSecret.empty());
    EXPECT_TRUE(o.callbackUrl.empty());
    ASSERT_EQ(c.root.requests.size(), 2U);
    EXPECT_EQ(c.root.requests[0].request.auth.kind, AuthKind::Inherit);
    EXPECT_EQ(c.root.requests[1].request.auth.kind, AuthKind::Inherit);
    ASSERT_NE(findVar(c, "client_id"), nullptr);
    EXPECT_FALSE(findVar(c, "client_id")->secret);
    EXPECT_TRUE(findVar(c, "client_id")->value.empty());
    EXPECT_EQ(findVar(c, "client_secret"), nullptr);
    EXPECT_TRUE(r.warnings.empty()) << r.warnings[0].message;
}

TEST(Import, OAuth2ClientCredentials) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://api.example.com"}],
      "components":{"securitySchemes":{
        "cc":{"type":"oauth2","flows":{
          "clientCredentials":{"tokenUrl":"https://auth.example.com/token",
            "scopes":{"a":"","b":""}}}},
        "bearer":{"type":"http","scheme":"bearer"}}},
      "paths":{"/x/{client_id}":{
        "parameters":[{"name":"client_id","in":"path","required":true,
          "schema":{"type":"string"}}],
        "get":{"summary":"g","security":[{"cc":["a"]}]},
        "put":{"summary":"p","security":[{"cc":["b","a"]}]},
        "post":{"summary":"public"},
        "delete":{"summary":"empty","security":[]},
        "patch":{"summary":"other","security":[{"bearer":[]}]}}}})");
    const auto& c = r.collection;
    ASSERT_EQ(c.auth.kind, AuthKind::OAuth2);
    const auto& o = c.auth.oauth2;
    EXPECT_EQ(o.grant, mr::core::OAuth2Grant::ClientCredentials);
    EXPECT_TRUE(o.authUrl.empty());
    EXPECT_EQ(o.tokenUrl, "https://auth.example.com/token");
    EXPECT_EQ(o.scope, "a b");
    EXPECT_EQ(o.clientId, "{{client_id}}");
    EXPECT_EQ(o.clientSecret, "{{client_secret}}");
    const auto auth = [&](const std::string& name) {
        const auto it = std::ranges::find_if(c.root.requests,
                                             [&](const auto& item) { return item.name == name; });
        EXPECT_NE(it, c.root.requests.end()) << name;
        return it == c.root.requests.end() ? mr::core::Auth{} : it->request.auth;
    };
    EXPECT_EQ(auth("g").kind, AuthKind::Inherit);
    EXPECT_EQ(auth("p").kind, AuthKind::Inherit);
    EXPECT_EQ(auth("public").kind, AuthKind::None);
    EXPECT_EQ(auth("empty").kind, AuthKind::None);
    EXPECT_EQ(auth("other").kind, AuthKind::Bearer);
    ASSERT_NE(findVar(c, "client_secret"), nullptr);
    EXPECT_TRUE(findVar(c, "client_secret")->secret);
    EXPECT_TRUE(findVar(c, "client_secret")->value.empty());
    ASSERT_NE(findVar(c, "client_id"), nullptr);
    EXPECT_FALSE(findVar(c, "client_id")->secret);
    EXPECT_NE(findVar(c, "param_client_id"), nullptr); // the path parameter never takes it
}

TEST(Import, OAuth2PublicOperationGetsNone) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://api.example.com"}],
      "components":{"securitySchemes":{"o":{"type":"oauth2","flows":{
        "authorizationCode":{"authorizationUrl":"https://a/auth","tokenUrl":"https://a/token",
          "scopes":{}}}}}},
      "paths":{"/open":{"get":{"summary":"open"}},
               "/closed":{"get":{"summary":"closed","security":[{"o":["s"]}]}}}})");
    const auto& c = r.collection;
    ASSERT_EQ(c.auth.kind, AuthKind::OAuth2);
    EXPECT_EQ(c.auth.oauth2.scope, "s");
    ASSERT_EQ(c.root.requests.size(), 2U);
    EXPECT_EQ(c.root.requests[0].name, "open");
    EXPECT_EQ(c.root.requests[0].request.auth.kind, AuthKind::None);
    EXPECT_EQ(c.root.requests[1].request.auth.kind, AuthKind::Inherit);
}

TEST(Import, OAuth2RelativeUrlWithoutAbsoluteServerWarns) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"/v1"}],
      "security":[{"o":[]}],
      "components":{"securitySchemes":{"o":{"type":"oauth2","flows":{
        "clientCredentials":{"tokenUrl":"/oauth/token","scopes":{}}}}}},
      "paths":{}})");
    ASSERT_EQ(r.collection.auth.kind, AuthKind::OAuth2);
    EXPECT_EQ(r.collection.auth.oauth2.tokenUrl, "/oauth/token");
    const auto messages = messagesOf(r);
    EXPECT_NE(std::ranges::find(messages, "Security scheme \"o\" has a relative Token URL and no "
                                          "absolute server; set it by hand"),
              messages.end());
}

TEST(Import, OAuth2SecondSchemeGetsOwnVariables) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://api.example.com"}],
      "components":{"securitySchemes":{
        "one":{"type":"oauth2","flows":{"clientCredentials":{"tokenUrl":"https://a/t","scopes":{}}}},
        "two":{"type":"oauth2","flows":{"clientCredentials":{"tokenUrl":"https://b/t","scopes":{}}}}}},
      "paths":{"/x":{"get":{"security":[{"one":[]}]},"put":{"security":[{"two":[]}]}}}})");
    const auto& c = r.collection;
    ASSERT_EQ(c.root.requests.size(), 2U);
    // The first scheme goes on the collection; the other keeps its own auth.
    EXPECT_EQ(c.auth.oauth2.clientId, "{{client_id}}");
    EXPECT_EQ(c.auth.oauth2.tokenUrl, "https://a/t");
    EXPECT_EQ(c.root.requests[0].request.auth.kind, AuthKind::Inherit);
    ASSERT_EQ(c.root.requests[1].request.auth.kind, AuthKind::OAuth2);
    EXPECT_EQ(c.root.requests[1].request.auth.oauth2.clientId, "{{client_id_2}}");
    EXPECT_EQ(c.root.requests[1].request.auth.oauth2.clientSecret, "{{client_secret_2}}");
    ASSERT_NE(findVar(c, "client_secret_2"), nullptr);
    EXPECT_TRUE(findVar(c, "client_secret_2")->secret);
}

TEST(Import, OAuth2RelativeTokenUrl) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://api.example.com/v1"}],
      "security":[{"o":[]}],
      "components":{"securitySchemes":{"o":{"type":"oauth2","flows":{
        "authorizationCode":{"authorizationUrl":"authorize?x=1","tokenUrl":"/oauth/token",
          "scopes":{}}}}}},
      "paths":{}})");
    ASSERT_EQ(r.collection.auth.kind, AuthKind::OAuth2);
    EXPECT_EQ(r.collection.auth.oauth2.tokenUrl, "https://api.example.com/oauth/token");
    EXPECT_EQ(r.collection.auth.oauth2.authUrl, "https://api.example.com/authorize?x=1");
    EXPECT_TRUE(r.collection.auth.oauth2.scope.empty());
}

TEST(Import, ResolveUrlReference) {
    using mr::openapi::detail::resolveReference;
    const std::string base = "http://a/b/c/d;p?q";
    // RFC 3986 section 5.4.
    EXPECT_EQ(resolveReference(base, "g"), "http://a/b/c/g");
    EXPECT_EQ(resolveReference(base, "./g"), "http://a/b/c/g");
    EXPECT_EQ(resolveReference(base, "g/"), "http://a/b/c/g/");
    EXPECT_EQ(resolveReference(base, "/g"), "http://a/g");
    EXPECT_EQ(resolveReference(base, "//g"), "http://g");
    EXPECT_EQ(resolveReference(base, "?y"), "http://a/b/c/d;p?y");
    EXPECT_EQ(resolveReference(base, "g?y"), "http://a/b/c/g?y");
    EXPECT_EQ(resolveReference(base, "#s"), "http://a/b/c/d;p?q#s");
    EXPECT_EQ(resolveReference(base, ""), "http://a/b/c/d;p?q");
    EXPECT_EQ(resolveReference(base, ".."), "http://a/b/");
    EXPECT_EQ(resolveReference(base, "../g"), "http://a/b/g");
    EXPECT_EQ(resolveReference(base, "../../../g"), "http://a/g");
    EXPECT_EQ(resolveReference(base, "/./g"), "http://a/g");
    EXPECT_EQ(resolveReference(base, "g;x=1/../y"), "http://a/b/c/y");
    EXPECT_EQ(resolveReference(base, "https://other/t"), "https://other/t");
    EXPECT_EQ(resolveReference("https://h", "t"), "https://h/t");
}

TEST(Import, OAuth2ImplicitOnlyWarns) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "security":[{"imp":["a"]}],
      "components":{"securitySchemes":{"imp":{"type":"oauth2","flows":{
        "implicit":{"authorizationUrl":"https://x/auth","scopes":{"a":""}},
        "password":{"tokenUrl":"https://x/token","scopes":{"a":""}}}}}},
      "paths":{}})");
    EXPECT_EQ(r.collection.auth.kind, AuthKind::None);
    ASSERT_EQ(r.warnings.size(), 1U);
    EXPECT_EQ(r.warnings[0].message,
              "Security scheme \"imp\" (oauth2) is not supported; set the auth by hand");
    EXPECT_EQ(findVar(r.collection, "client_id"), nullptr);
}

TEST(Import, OAuth2UnusableUrlWarns) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://x"}],
      "security":[{"o":[]}],
      "components":{"securitySchemes":{"o":{"type":"oauth2","flows":{
        "clientCredentials":{"tokenUrl":"https://x/{{t}}","scopes":{}}}}}},
      "paths":{}})");
    ASSERT_EQ(r.collection.auth.kind, AuthKind::OAuth2);
    EXPECT_TRUE(r.collection.auth.oauth2.tokenUrl.empty());
    ASSERT_EQ(r.warnings.size(), 1U);
    EXPECT_EQ(r.warnings[0].message,
              "Security scheme \"o\" has a URL with \"{{\" or a line break; set it by hand");
}

} // namespace

TEST(Import, OAuth2NonHttpFlowUrlsAreNotUsed) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"https://api.example.com"}],
      "security":[{"o":[]}],
      "components":{"securitySchemes":{"o":{"type":"oauth2","flows":{
        "authorizationCode":{"authorizationUrl":"file:///C:/Windows/x.exe",
          "tokenUrl":"ftp://a/token","scopes":{}}}}}},
      "paths":{}})");
    ASSERT_EQ(r.collection.auth.kind, AuthKind::OAuth2);
    EXPECT_TRUE(r.collection.auth.oauth2.authUrl.empty());
    EXPECT_TRUE(r.collection.auth.oauth2.tokenUrl.empty());
    const auto messages = messagesOf(r);
    EXPECT_NE(std::ranges::find(messages, "Security scheme \"o\" has an Auth URL that is not http "
                                          "or https; set it by hand"),
              messages.end());
    EXPECT_NE(std::ranges::find(messages, "Security scheme \"o\" has a Token URL that is not http "
                                          "or https; set it by hand"),
              messages.end());
}

TEST(Import, OAuth2HttpFlowUrlsAnyCaseAreKept) {
    const auto r = importJson(R"({
      "openapi":"3.0.0","info":{"title":"T"},"servers":[{"url":"search-ms:query=x"}],
      "security":[{"o":[]}],
      "components":{"securitySchemes":{"o":{"type":"oauth2","flows":{
        "authorizationCode":{"authorizationUrl":"HTTPS://a/auth","tokenUrl":"/token",
          "scopes":{}}}}}},
      "paths":{}})");
    ASSERT_EQ(r.collection.auth.kind, AuthKind::OAuth2);
    EXPECT_EQ(r.collection.auth.oauth2.authUrl, "HTTPS://a/auth");
    // Resolved against a server that is not http(s): not used either.
    EXPECT_TRUE(r.collection.auth.oauth2.tokenUrl.empty());
    const auto messages = messagesOf(r);
    EXPECT_NE(std::ranges::find(messages, "Security scheme \"o\" has a Token URL that is not http "
                                          "or https; set it by hand"),
              messages.end());
}
