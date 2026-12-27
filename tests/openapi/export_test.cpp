#include "yaml_json.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <mr/core/collection.h>
#include <mr/core/environment.h>
#include <mr/openapi/export.h>
#include <mr/openapi/import.h>
#include <set>
#include <string>
#include <vector>

namespace {

using mr::core::AuthKind;
using mr::core::BodyKind;
using mr::openapi::Format;
using mr::openapi::Json;

/// A fresh temp directory removed on scope exit.
struct TempDir {
    std::filesystem::path path;
    TempDir() {
        static int counter = 0;
        path = std::filesystem::temp_directory_path() /
               ("mr_export_" +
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

/// Writes @p text as a spec file and loads it.
mr::openapi::LoadResult load(const std::string& text, Format format) {
    static TempDir dir;
    static int n = 0;
    const auto file =
        dir.path / ("spec" + std::to_string(n++) + (format == Format::Json ? ".json" : ".yaml"));
    std::ofstream(file, std::ios::binary) << text;
    return mr::openapi::loadSpec(file);
}

mr::openapi::ImportResult reimport(const std::string& text, Format format) {
    const auto loaded = load(text, format);
    EXPECT_TRUE(loaded.spec) << loaded.error << "\n" << text;
    return loaded.spec ? mr::openapi::importSpec(*loaded.spec) : mr::openapi::ImportResult{};
}

mr::openapi::ImportResult petstore() {
    const auto loaded =
        mr::openapi::loadSpec(std::filesystem::path(MR_OPENAPI_FIXTURES) / "petstore-30.yaml");
    EXPECT_TRUE(loaded.spec) << loaded.error;
    return mr::openapi::importSpec(*loaded.spec);
}

mr::core::Request req(std::string method, std::string url) {
    mr::core::Request r;
    r.method = std::move(method);
    r.url = std::move(url);
    return r;
}

const mr::core::RequestItem* byName(const mr::core::Folder& f, const std::string& name) {
    for (const auto& r : f.requests) {
        if (r.name == name) {
            return &r;
        }
    }
    return nullptr;
}

const mr::core::Folder* folderNamed(const mr::core::Folder& f, const std::string& name) {
    for (const auto& s : f.folders) {
        if (s.name == name) {
            return &s;
        }
    }
    return nullptr;
}

Json parsedJson(const std::string& text) { return Json::parse(text); }

TEST(Export, ExportsValid31Skeleton) {
    const auto imported = petstore();
    for (const auto format : {Format::Yaml, Format::Json}) {
        const auto out = mr::openapi::exportSpec(imported.collection, {}, format);
        const auto loaded = load(out.text, format);
        ASSERT_TRUE(loaded.spec) << loaded.error << "\n" << out.text;
        EXPECT_EQ(loaded.spec->version, "3.1.0");
        const Json& doc = loaded.spec->files.at(loaded.spec->mainFile);
        EXPECT_EQ(doc["info"]["title"], "Pet Store");
        EXPECT_EQ(doc["info"]["version"], "1.0.0");
        std::set<std::string> ids;
        std::size_t ops = 0;
        for (const auto& [path, item] : doc["paths"].items()) {
            for (const auto& [method, op] : item.items()) {
                ++ops;
                EXPECT_TRUE(op.contains("responses")) << path << method;
                ASSERT_TRUE(op.contains("operationId"));
                ids.insert(op["operationId"].get<std::string>());
            }
        }
        EXPECT_EQ(ops, 2U);
        EXPECT_EQ(ids.size(), 2U);
        ASSERT_EQ(doc["servers"].size(), 1U);
        EXPECT_EQ(doc["servers"][0]["url"], "https://pets.example.com/v1");
    }
    const auto json = mr::openapi::exportSpec(imported.collection, {}, Format::Json);
    EXPECT_EQ(json.text.substr(0, 4), "{\n  ");
}

TEST(Export, RoundTripKeepsStructure) {
    const auto imported = petstore();
    for (const auto format : {Format::Yaml, Format::Json}) {
        const auto out = mr::openapi::exportSpec(imported.collection, {}, format);
        const auto again = reimport(out.text, format);
        const auto& a = imported.collection;
        const auto& b = again.collection;
        ASSERT_EQ(b.root.folders.size(), a.root.folders.size());
        EXPECT_EQ(b.root.folders[0].name, "pets");
        ASSERT_EQ(b.root.folders[0].requests.size(), 2U);
        for (const auto& want : a.root.folders[0].requests) {
            const auto* got = byName(b.root.folders[0], want.name);
            ASSERT_NE(got, nullptr) << want.name;
            EXPECT_EQ(got->request.method, want.request.method);
            EXPECT_EQ(got->request.url, want.request.url);
            EXPECT_EQ(got->request.body.kind, want.request.body.kind);
            if (want.request.body.kind == BodyKind::Json) {
                EXPECT_EQ(Json::parse(got->request.body.text), Json::parse(want.request.body.text));
            }
            EXPECT_EQ(got->request.auth.kind, want.request.auth.kind);
        }
        EXPECT_EQ(b.auth.kind, a.auth.kind);
        ASSERT_EQ(b.environments.size(), 1U);
        EXPECT_EQ(b.environments[0].variables[0].value, "https://pets.example.com/v1");
    }
}

TEST(Export, RoundTripKeepsBodiesHeadersAndAuth) {
    mr::core::Collection c;
    c.name = "Shop";
    c.variables.push_back({"base_url", "https://shop.example.com", false});
    c.variables.push_back({"id", "42", false});
    c.auth.kind = AuthKind::Bearer;
    c.auth.token = "{{bearer_token}}";
    auto folder = *mr::core::addFolder(c, {}, "Orders");
    auto r1 = req("POST", "{{base_url}}/orders/{{id}}?dry=yes&n={{n}}");
    r1.headers.push_back({"X-Trace", "abc", true});
    r1.headers.push_back({"X-Off", "off", false});
    r1.headers.push_back({"Content-Type", "application/json", true});
    r1.body.kind = BodyKind::Json;
    r1.body.text = R"({"a": 1, "b": ["x", "012", null], "c": {"d": true}})";
    mr::core::addRequest(c, folder, "Create order", r1);
    auto r2 = req("POST", "{{base_url}}/form");
    r2.body.kind = BodyKind::Form;
    r2.body.fields = {{"name", "bob", true, false, ""}, {"skip", "x", false, false, ""}};
    r2.auth.kind = AuthKind::None;
    mr::core::addRequest(c, folder, "Form", r2);
    auto r3 = req("POST", "{{base_url}}/upload");
    r3.body.kind = BodyKind::Multipart;
    r3.body.fields = {{"title", "t", true, false, ""}, {"file", "/tmp/x", true, true, ""}};
    mr::core::addRequest(c, {}, "Upload", r3);
    auto r4 = req("PUT", "{{base_url}}/raw");
    r4.body.kind = BodyKind::Raw;
    r4.body.contentType = "text/csv";
    r4.body.text = "a,b\n1,2\n";
    r4.auth.kind = AuthKind::ApiKey;
    r4.auth.keyName = "X-Key";
    r4.auth.keyValue = "{{api_key}}";
    mr::core::addRequest(c, folder, "Raw", r4);

    for (const auto format : {Format::Yaml, Format::Json}) {
        const auto out = mr::openapi::exportSpec(c, {}, format);
        EXPECT_TRUE(out.warnings.empty()) << out.warnings[0].message;
        const auto again = reimport(out.text, format);
        const auto& b = again.collection;
        EXPECT_EQ(b.auth.kind, AuthKind::Bearer);
        const auto* orders = folderNamed(b.root, "Orders");
        ASSERT_NE(orders, nullptr);
        const auto* o = byName(*orders, "Create order");
        ASSERT_NE(o, nullptr);
        EXPECT_EQ(o->request.url, "{{base_url}}/orders/{{id}}?dry=yes");
        ASSERT_EQ(o->request.headers.size(), 1U);
        EXPECT_EQ(o->request.headers[0].name, "X-Trace");
        EXPECT_EQ(o->request.headers[0].value, "abc");
        EXPECT_EQ(o->request.body.kind, BodyKind::Json);
        EXPECT_EQ(Json::parse(o->request.body.text), Json::parse(r1.body.text));
        EXPECT_EQ(Json::parse(o->request.body.text)["b"][1], "012");
        const auto* f = byName(*orders, "Form");
        ASSERT_NE(f, nullptr);
        EXPECT_EQ(f->request.body.kind, BodyKind::Form);
        ASSERT_EQ(f->request.body.fields.size(), 1U);
        EXPECT_EQ(f->request.body.fields[0].value, "bob");
        EXPECT_EQ(f->request.auth.kind, AuthKind::None);
        const auto* u = byName(b.root, "Upload");
        ASSERT_NE(u, nullptr);
        EXPECT_EQ(u->request.body.kind, BodyKind::Multipart);
        ASSERT_EQ(u->request.body.fields.size(), 2U);
        EXPECT_FALSE(u->request.body.fields[0].isFile);
        EXPECT_EQ(u->request.body.fields[0].value, "t");
        EXPECT_TRUE(u->request.body.fields[1].isFile);
        const auto* r = byName(*orders, "Raw");
        ASSERT_NE(r, nullptr);
        EXPECT_EQ(r->request.method, "PUT");
        EXPECT_EQ(r->request.body.kind, BodyKind::Raw);
        EXPECT_EQ(r->request.body.contentType, "text/csv");
        EXPECT_EQ(r->request.body.text, "a,b\n1,2\n");
        EXPECT_EQ(r->request.auth.kind, AuthKind::ApiKey);
        EXPECT_EQ(r->request.auth.keyName, "X-Key");
    }
}

TEST(Export, NumberLikeStringsStayStrings) {
    mr::core::Collection c;
    c.name = "123";
    mr::core::addRequest(c, {}, "true", req("GET", "https://h.example.com/a"));
    auto r = req("GET", "https://h.example.com/b");
    r.headers.push_back({"X-Num", "0123", true});
    mr::core::addRequest(c, {}, "null", r);
    const auto out = mr::openapi::exportSpec(c, {}, Format::Yaml);
    const auto loaded = load(out.text, Format::Yaml);
    ASSERT_TRUE(loaded.spec) << out.text;
    const Json& doc = loaded.spec->files.at(loaded.spec->mainFile);
    EXPECT_EQ(doc["info"]["title"], "123");
    EXPECT_EQ(doc["info"]["version"], "1.0.0");
    EXPECT_EQ(doc["paths"]["/b"]["get"]["summary"], "null");
    EXPECT_EQ(doc["paths"]["/a"]["get"]["summary"], "true");
    EXPECT_EQ(doc["paths"]["/b"]["get"]["parameters"][0]["example"], "0123");
}

TEST(Export, ExportNeverWritesCredentials) {
    mr::core::Collection c;
    c.name = "Creds";
    c.variables.push_back({"base_url", "https://api.example.com", false});
    c.variables.push_back({"api_key", "", true});
    c.variables.push_back({"password", "", true});
    c.auth.kind = AuthKind::Basic;
    c.auth.username = "alice";
    c.auth.password = "s3cret";
    auto r = req("GET", "https://bob:hunter2@api.example.com/me?api_key=QUERYSECRET&x=1");
    r.auth.kind = AuthKind::Bearer;
    r.auth.token = "literal-token-123";
    r.headers.push_back({"Authorization", "Bearer HEADERSECRET", true});
    r.headers.push_back({"Cookie", "sid=COOKIESECRET", true});
    r.headers.push_back({"X-Auth-Token", "XTOKENSECRET", true});
    mr::core::addRequest(c, {}, "me", r);
    auto r2 = req("GET", "{{base_url}}/k");
    r2.auth.kind = AuthKind::ApiKey;
    r2.auth.keyName = "X-Api-Key";
    r2.auth.keyValue = "KEYSECRET";
    mr::core::addRequest(c, {}, "k", r2);
    auto login = req("POST", "{{base_url}}/login");
    login.body.kind = mr::core::BodyKind::Json;
    login.body.text = R"({"user":"carol","password":"BODYSECRET",)"
                      R"("credentials":{"pin":"NESTEDSECRET"},"items":[{"token":"ARRAYSECRET"}]})";
    mr::core::addRequest(c, {}, "login", login);
    for (const auto format : {Format::Yaml, Format::Json}) {
        const auto out = mr::openapi::exportSpec(c, {}, format);
        for (const char* secret : {"alice", "s3cret", "literal-token-123", "hunter2", "bob:",
                                   "QUERYSECRET", "HEADERSECRET", "COOKIESECRET", "XTOKENSECRET",
                                   "KEYSECRET", "BODYSECRET", "NESTEDSECRET", "ARRAYSECRET"}) {
            EXPECT_EQ(out.text.find(secret), std::string::npos) << secret << "\n" << out.text;
        }
        EXPECT_NE(out.text.find("basicAuth"), std::string::npos);
        EXPECT_NE(out.text.find("bearerAuth"), std::string::npos);
        EXPECT_NE(out.text.find("apiKeyAuth"), std::string::npos);
        EXPECT_NE(out.text.find("X-Api-Key"), std::string::npos);
        EXPECT_NE(out.text.find("https://api.example.com"), std::string::npos);
        EXPECT_NE(out.text.find("carol"), std::string::npos); // other values stay
        EXPECT_EQ(std::ranges::count_if(out.warnings,
                                        [](const mr::openapi::Problem& p) {
                                            return p.message ==
                                                   "Body of \"login\": values of "
                                                   "credential-looking fields were left out";
                                        }),
                  1);
    }
}

TEST(Export, LongKeyBodyIsStillRedacted) {
    mr::core::Collection c;
    c.name = "Long";
    auto r = req("POST", "https://api.example.com/x");
    r.body.kind = mr::core::BodyKind::Json;
    r.body.text = R"({"password":"S3CRET",")" + std::string(1100, 'k') + R"(":1})";
    mr::core::addRequest(c, {}, "long", r);
    for (const auto format : {Format::Yaml, Format::Json}) {
        const auto out = mr::openapi::exportSpec(c, {}, format);
        EXPECT_EQ(out.text.find("S3CRET"), std::string::npos) << out.text;
        EXPECT_NE(out.text.find(std::string(1100, 'k')), std::string::npos);
    }
}

TEST(Export, CredentialWordsOnly) {
    mr::core::Collection c;
    c.name = "Words";
    auto r = req("POST", "https://api.example.com/x");
    r.body.kind = mr::core::BodyKind::Json;
    r.body.text = R"({"author":"KEEP1","keyword":"KEEP2","monkey":"KEEP3","authorName":"KEEP4",)"
                  R"("keyboard":"KEEP5","password":"DROP1","X-Api-Key":"DROP2","apiKey":"DROP3",)"
                  R"("client_secret":"DROP4","accessToken":"DROP5","Authorization":"DROP6",)"
                  R"("api_key":"DROP7","APIKEY":"DROP8","x-auth":"DROP9","keyId":"DROP10",)"
                  R"("accesstoken":"DROP11","authtoken":"DROP12","sessionid":"DROP13",)"
                  R"("JSESSIONID":"DROP14","PHPSESSID":"DROP15","password1":"DROP16",)"
                  R"("secretkey":"DROP17","apikeyid":"DROP18","oauth":"DROP19"})";
    mr::core::addRequest(c, {}, "w", r);
    const auto out = mr::openapi::exportSpec(c, {}, Format::Json);
    for (const char* kept : {"KEEP1", "KEEP2", "KEEP3", "KEEP4", "KEEP5"}) {
        EXPECT_NE(out.text.find(kept), std::string::npos) << kept;
    }
    for (const char* dropped : {"DROP1", "DROP2", "DROP3", "DROP4", "DROP5", "DROP6", "DROP7",
                                "DROP8", "DROP9", "DROP10", "DROP11", "DROP12", "DROP13", "DROP14",
                                "DROP15", "DROP16", "DROP17", "DROP18", "DROP19"}) {
        EXPECT_EQ(out.text.find(dropped), std::string::npos) << dropped;
    }
}

TEST(Export, LiteralUrlsBecomeServers) {
    mr::core::Collection c;
    c.name = "Lit";
    mr::core::addRequest(c, {}, "a", req("GET", "https://one.example.com:8443/x/y?q=1"));
    mr::core::addRequest(c, {}, "b", req("POST", "http://two.example.com"));
    mr::core::addRequest(c, {}, "c", req("GET", "https://one.example.com:8443/z"));
    mr::core::addRequest(c, {}, "d", req("GET", "/relative"));
    const auto out = mr::openapi::exportSpec(c, {}, Format::Json);
    const Json doc = parsedJson(out.text);
    ASSERT_EQ(doc["servers"].size(), 2U);
    EXPECT_EQ(doc["servers"][0]["url"], "https://one.example.com:8443");
    EXPECT_EQ(doc["servers"][1]["url"], "http://two.example.com");
    EXPECT_TRUE(doc["paths"].contains("/x/y"));
    EXPECT_TRUE(doc["paths"].contains("/"));
    EXPECT_TRUE(doc["paths"].contains("/z"));
    EXPECT_TRUE(doc["paths"].contains("/relative"));
    EXPECT_EQ(doc["paths"]["/x/y"]["get"]["parameters"][0]["name"], "q");
    EXPECT_EQ(doc["paths"]["/x/y"]["get"]["parameters"][0]["example"], "1");
}

TEST(Export, ServerVariableUsesEnvironmentsThenCollection) {
    mr::core::Collection c;
    c.name = "Envs";
    c.variables.push_back({"base_url", "https://prod.example.com", false});
    c.variables.push_back({"id", "7", false});
    mr::core::Environment dev;
    dev.slug = "dev";
    dev.name = "Dev";
    dev.variables.push_back({"base_url", "https://dev.example.com", false});
    c.environments.push_back(dev);
    mr::core::addRequest(c, {}, "get", req("GET", "{{base_url}}/things/{{id}}/{{id}}"));
    mr::core::addRequest(c, {}, "nosrv", req("GET", "{{missing}}/m"));
    const auto out = mr::openapi::exportSpec(c, {}, Format::Json);
    const Json doc = parsedJson(out.text);
    ASSERT_EQ(doc["servers"].size(), 1U);
    EXPECT_EQ(doc["servers"][0]["url"], "https://dev.example.com");
    EXPECT_EQ(doc["servers"][0]["description"], "Dev");
    const Json& params = doc["paths"]["/things/{id}/{id}"]["get"]["parameters"];
    ASSERT_EQ(params.size(), 1U);
    EXPECT_EQ(params[0]["in"], "path");
    EXPECT_EQ(params[0]["required"], true);
    EXPECT_EQ(params[0]["example"], "7");
    EXPECT_EQ(params[0]["schema"]["type"], "string");
    EXPECT_EQ(out.warnings.size(), 2U); // no server for {{missing}}; repeated {id}
}

TEST(Export, InvalidJsonBodyExportsAsText) {
    mr::core::Collection c;
    c.name = "Bad";
    auto r = req("POST", "https://h.example.com/p");
    r.body.kind = BodyKind::Json;
    r.body.text = R"({"id": {{id}}})";
    mr::core::addRequest(c, {}, "Make", r);
    const auto out = mr::openapi::exportSpec(c, {}, Format::Json);
    ASSERT_EQ(out.warnings.size(), 1U);
    EXPECT_EQ(out.warnings[0].message, "Body of \"Make\" is not valid JSON; exported as text");
    const Json doc = parsedJson(out.text);
    EXPECT_EQ(doc["paths"]["/p"]["post"]["requestBody"]["content"]["application/json"]["example"],
              r.body.text);
}

TEST(Export, NestedFoldersFlattenToTopTag) {
    mr::core::Collection c;
    c.name = "Nest";
    const auto a = *mr::core::addFolder(c, {}, "A");
    const auto b = *mr::core::addFolder(c, a, "B");
    const auto cc = *mr::core::addFolder(c, b, "C");
    mr::core::addRequest(c, a, "in a", req("GET", "https://h.example.com/a"));
    mr::core::addRequest(c, cc, "in c", req("GET", "https://h.example.com/c"));
    mr::core::addRequest(c, {}, "root", req("GET", "https://h.example.com/r"));
    const auto out = mr::openapi::exportSpec(c, {}, Format::Json);
    ASSERT_EQ(out.warnings.size(), 1U);
    EXPECT_EQ(out.warnings[0].message,
              "Nested folders are exported as their top-level folder's tag");
    const Json doc = parsedJson(out.text);
    EXPECT_EQ(doc["paths"]["/c"]["get"]["tags"][0], "A");
    EXPECT_EQ(doc["paths"]["/a"]["get"]["tags"][0], "A");
    EXPECT_FALSE(doc["paths"]["/r"]["get"].contains("tags"));
    EXPECT_EQ(doc["paths"]["/c"]["get"]["operationId"], "a_b_c_in-c");
    ASSERT_EQ(doc["tags"].size(), 1U);

    // Exporting folder A: its subfolder B becomes the tag, A is the title.
    const auto sub = mr::openapi::exportSpec(c, a, Format::Json);
    const Json subDoc = parsedJson(sub.text);
    EXPECT_EQ(subDoc["info"]["title"], "A");
    EXPECT_FALSE(subDoc["paths"].contains("/r"));
    EXPECT_FALSE(subDoc["paths"]["/a"]["get"].contains("tags"));
    EXPECT_EQ(subDoc["paths"]["/c"]["get"]["tags"][0], "B");
}

TEST(Export, DuplicateAndUnsupportedRequestsAreSkipped) {
    mr::core::Collection c;
    c.name = "Dups";
    mr::core::addRequest(c, {}, "one", req("GET", "https://h.example.com/p"));
    mr::core::addRequest(c, {}, "two", req("get", "https://h.example.com/p?x=1"));
    mr::core::addRequest(c, {}, "three", req("PROPFIND", "https://h.example.com/q"));
    const auto out = mr::openapi::exportSpec(c, {}, Format::Json);
    EXPECT_EQ(out.warnings.size(), 2U);
    const Json doc = parsedJson(out.text);
    EXPECT_EQ(doc["paths"].size(), 1U);
    EXPECT_EQ(doc["paths"]["/p"]["get"]["summary"], "one");
}

TEST(Export, LineBreakHeadersAreSkipped) {
    mr::core::Collection c;
    c.name = "Hdr";
    auto r = req("GET", "https://h.example.com/p");
    r.headers.push_back({"X-Bad", "a\r\nInjected: 1", true});
    r.headers.push_back({"X-Ok", "fine", true});
    r.headers.push_back({"X\nNew", "v", true});
    mr::core::addRequest(c, {}, "r", r);
    for (const auto format : {Format::Yaml, Format::Json}) {
        const auto out = mr::openapi::exportSpec(c, {}, format);
        EXPECT_EQ(out.warnings.size(), 2U);
        EXPECT_EQ(out.text.find("Injected"), std::string::npos);
        EXPECT_EQ(out.text.find("X-Bad"), std::string::npos);
        EXPECT_NE(out.text.find("X-Ok"), std::string::npos);
    }
}

TEST(Export, AuthOverridesUseSecurityRequirements) {
    mr::core::Collection c;
    c.name = "Sec";
    c.auth.kind = AuthKind::Bearer;
    auto open = req("GET", "https://h.example.com/open");
    open.auth.kind = AuthKind::None;
    mr::core::addRequest(c, {}, "open", open);
    mr::core::addRequest(c, {}, "closed", req("GET", "https://h.example.com/closed"));
    const auto out = mr::openapi::exportSpec(c, {}, Format::Json);
    const Json doc = parsedJson(out.text);
    EXPECT_EQ(doc["security"][0].begin().key(), "bearerAuth");
    EXPECT_TRUE(doc["paths"]["/open"]["get"]["security"].is_array());
    EXPECT_TRUE(doc["paths"]["/open"]["get"]["security"].empty());
    EXPECT_FALSE(doc["paths"]["/closed"]["get"].contains("security"));
}

TEST(Export, ThousandRequestsExportQuickly) {
    mr::core::Collection c;
    c.name = "Big";
    c.variables.push_back({"base_url", "https://big.example.com", false});
    for (int f = 0; f < 20; ++f) {
        const auto folder = *mr::core::addFolder(c, {}, "Folder " + std::to_string(f));
        for (int i = 0; i < 50; ++i) {
            auto r = req("POST", "{{base_url}}/f" + std::to_string(f) + "/items/{{id}}/" +
                                     std::to_string(i) + "?a=1");
            r.body.kind = BodyKind::Json;
            r.body.text = R"({"name": "x", "list": [1, 2, 3]})";
            r.headers.push_back({"X-N", std::to_string(i), true});
            mr::core::addRequest(c, folder, "Request " + std::to_string(i), r);
        }
    }
    const auto start = std::chrono::steady_clock::now();
    const auto yaml = mr::openapi::exportSpec(c, {}, Format::Yaml);
    const auto json = mr::openapi::exportSpec(c, {}, Format::Json);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_LT(elapsed, std::chrono::seconds(5));
    EXPECT_EQ(parsedJson(json.text)["paths"].size(), 1000U);
    const auto again = reimport(yaml.text, Format::Yaml);
    EXPECT_EQ(again.operations, 1000U);
}

TEST(Export, AtSignOutsideTheAuthorityIsNotUserInfo) {
    mr::core::Collection c;
    c.name = "At";
    c.variables.push_back({"base_url", "https://api.example.com/users/@me", false});
    mr::core::addRequest(c, {}, "a", req("GET", "{{base_url}}/x"));
    mr::core::addRequest(c, {}, "b", req("GET", "https://api.example.com/users/@me"));
    mr::core::addRequest(c, {}, "c", req("GET", "https://u:p@h.example.com/y"));
    const auto out = mr::openapi::exportSpec(c, {}, Format::Json);
    const Json doc = parsedJson(out.text);
    ASSERT_EQ(doc["servers"].size(), 3U);
    EXPECT_EQ(doc["servers"][0]["url"], "https://api.example.com/users/@me");
    EXPECT_EQ(doc["servers"][1]["url"], "https://api.example.com");
    EXPECT_EQ(doc["servers"][2]["url"], "https://h.example.com");
    ASSERT_EQ(out.warnings.size(), 1U);
    EXPECT_NE(out.warnings[0].message.find("credentials"), std::string::npos);
    EXPECT_EQ(out.text.find("u:p"), std::string::npos);
}

TEST(Export, PathsDifferingInParameterNamesMerge) {
    mr::core::Collection c;
    c.name = "Merge";
    mr::core::addRequest(c, {}, "get", req("GET", "https://h.example.com/users/{{id}}"));
    mr::core::addRequest(c, {}, "del", req("DELETE", "https://h.example.com/users/{{userId}}"));
    mr::core::addRequest(c, {}, "get2", req("GET", "https://h.example.com/users/{{other}}"));
    for (const auto format : {Format::Yaml, Format::Json}) {
        const auto out = mr::openapi::exportSpec(c, {}, format);
        EXPECT_EQ(out.warnings.size(), 3U); // two renames + repeated GET
        const auto again = reimport(out.text, format);
        EXPECT_EQ(again.operations, 2U);
    }
    const Json doc = parsedJson(mr::openapi::exportSpec(c, {}, Format::Json).text);
    ASSERT_EQ(doc["paths"].size(), 1U);
    const Json& item = doc["paths"]["/users/{id}"];
    EXPECT_EQ(item["get"]["summary"], "get");
    EXPECT_EQ(item["delete"]["summary"], "del");
    ASSERT_EQ(item["delete"]["parameters"].size(), 1U);
    EXPECT_EQ(item["delete"]["parameters"][0]["name"], "id");
}

TEST(Export, VeryLongKeysStillRoundTripInJson) {
    mr::core::Collection c;
    c.name = "Long";
    auto r = req("POST", "https://h.example.com/" + std::string(1100, 'p'));
    mr::core::addRequest(c, {}, "longpath", r);
    auto b = req("POST", "https://h.example.com/b");
    b.body.kind = BodyKind::Json;
    b.body.text = "{\"" + std::string(1500, 'k') + "\": 1}";
    mr::core::addRequest(c, {}, "longkey", b);
    for (const auto format : {Format::Yaml, Format::Json}) {
        const auto out = mr::openapi::exportSpec(c, {}, format);
        EXPECT_EQ(out.warnings.size(), 2U);
        const auto again = reimport(out.text, format);
        EXPECT_EQ(again.operations, 1U);
        const auto* got = byName(again.collection.root, "longkey");
        ASSERT_NE(got, nullptr);
        EXPECT_EQ(got->request.body.kind, BodyKind::Json);
        EXPECT_NE(got->request.body.text.find(std::string(1500, 'k')), std::string::npos);
    }
}

TEST(Export, FolderExportUsesTheFoldersEffectiveAuth) {
    mr::core::Collection c;
    c.name = "F";
    const auto f = *mr::core::addFolder(c, {}, "Sec");
    mr::core::findFolder(c, f)->auth.kind = AuthKind::Bearer;
    mr::core::addRequest(c, f, "x", req("GET", "https://h.example.com/x"));
    const Json doc = parsedJson(mr::openapi::exportSpec(c, f, Format::Json).text);
    EXPECT_EQ(doc["security"][0].begin().key(), "bearerAuth");
    EXPECT_FALSE(doc["paths"]["/x"]["get"].contains("security"));
}

TEST(Export, SecretPlaceholdersNeverGetExamples) {
    mr::core::Collection c;
    c.name = "Sec";
    c.variables.push_back({"api_key", "", true});
    c.variables.push_back({"pw", "", true});
    // Current (local) values live outside the collection; the exporter never sees them. The
    // placeholders are used everywhere a value could be echoed.
    auto r = req("GET", "https://h.test/a/{{api_key}}?q={{pw}}");
    r.headers.push_back({"X-Thing", "{{api_key}}", true});
    r.headers.push_back({"X-Other", "{{pw}}", true});
    mr::core::addRequest(c, {}, "r", r);
    for (const auto format : {Format::Yaml, Format::Json}) {
        const auto out = mr::openapi::exportSpec(c, {}, format);
        const auto again = reimport(out.text, format);
        EXPECT_EQ(again.operations, 1U);
        EXPECT_EQ(out.text.find("example"), std::string::npos) << out.text;
    }
}

TEST(Export, MissingFolderWarns) {
    mr::core::Collection c;
    c.name = "X";
    const auto out = mr::openapi::exportSpec(c, {"nope"}, Format::Json);
    EXPECT_EQ(out.warnings.size(), 1U);
    EXPECT_TRUE(parsedJson(out.text)["paths"].empty());
}

TEST(Export, FolderExportUsesGrandparentAuth) {
    mr::core::Collection c;
    c.name = "F";
    const auto top = *mr::core::addFolder(c, {}, "Top");
    mr::core::findFolder(c, top)->auth.kind = AuthKind::Bearer;
    const auto mid = *mr::core::addFolder(c, top, "Mid");
    const auto leaf = *mr::core::addFolder(c, mid, "Leaf");
    mr::core::addRequest(c, leaf, "x", req("GET", "https://h.example.com/x"));
    const Json doc = parsedJson(mr::openapi::exportSpec(c, leaf, Format::Json).text);
    ASSERT_TRUE(doc.contains("security"));
    EXPECT_EQ(doc["security"][0].begin().key(), "bearerAuth");
    EXPECT_FALSE(doc["paths"]["/x"]["get"].contains("security"));
    const Json* scheme = doc.contains("components")
                             ? &doc.at("components").at("securitySchemes").at("bearerAuth")
                             : nullptr;
    ASSERT_NE(scheme, nullptr) << doc.dump(2);
    EXPECT_EQ(scheme->value("type", ""), "http");
    EXPECT_EQ(scheme->value("scheme", ""), "bearer");
}

TEST(Export, SkippedLongPathAddsNoServer) {
    mr::core::Collection c;
    c.name = "L";
    mr::core::addRequest(c, {}, "long",
                         req("GET", "https://only.example.com/" + std::string(1100, 'a')));
    for (const auto format : {Format::Json, Format::Yaml}) {
        const auto out = mr::openapi::exportSpec(c, {}, format);
        EXPECT_EQ(out.text.find("only.example.com"), std::string::npos) << out.text;
        EXPECT_EQ(out.text.find("servers"), std::string::npos) << out.text;
        ASSERT_FALSE(out.warnings.empty());
    }
}

TEST(Export, NonCharacterSurvivesYaml) {
    // U+FFFE, U+FFFF, U+FDD0 and U+1FFFE, among text.
    const std::string title = "a\xEF\xBF\xBE"
                              "b\xEF\xBF\xBF"
                              "c\xEF\xB7\x90"
                              "d\xF0\x9F\xBF\xBE"
                              "e";
    // A title over 80 characters with a non-character in the middle: the emitter must not split
    // the double-quoted scalar (and its marker) across lines.
    const std::string longTitle = std::string(60, 'L') + "\xEF\xBF\xBE" + std::string(59, 'R');
    for (const auto& name : {title, longTitle}) {
        mr::core::Collection c;
        c.name = name;
        mr::core::addRequest(c, {}, "r", req("GET", "https://h.example.com/x"));
        for (const auto format : {Format::Json, Format::Yaml}) {
            const auto out = mr::openapi::exportSpec(c, {}, format);
            const auto loaded = load(out.text, format);
            ASSERT_TRUE(loaded.spec) << loaded.error << "\n" << out.text;
            const Json& doc = loaded.spec->files.at(loaded.spec->mainFile);
            EXPECT_EQ(doc["info"]["title"].get<std::string>(), name) << out.text;
        }
    }
}

TEST(Export, YamlMarkerAvoidsTextOfTheDocument) {
    // Strings and keys that contain the marker text (even followed by 8 hex digits, as the marker
    // of a non-character is written) next to real non-characters: the marker chosen occurs in
    // none of them, so the rewrite to escapes touches only the non-characters.
    const std::string nonChar = "\xEF\xBF\xBE"; // U+FFFE
    const Json doc = {
        {"mrnonchar" + nonChar, "key with the marker"},
        {"text", "mrnonchar0000FFFE and mrnoncharx0000FFFF " + nonChar},
        {"list", {"mrnoncharxx", nonChar + "mrnonchar" + nonChar, "plain"}},
    };
    std::string error;
    const std::string yaml = mr::openapi::detail::toYaml(doc, error);
    ASSERT_TRUE(error.empty()) << error;
    Json back;
    mr::openapi::detail::NodeBudget budget{
        .used = 0, .max = 1000, .bytesUsed = 0, .bytesMax = 1 << 20, .cancel = nullptr};
    ASSERT_TRUE(mr::openapi::detail::parseToJson(yaml, back, budget, error)) << error << "\n"
                                                                             << yaml;
    EXPECT_EQ(back, doc) << yaml;
}

} // namespace

namespace {

TEST(Export, SnakeCaseRoundTrip) {
    const auto imported = reimport(R"({
      "openapi":"3.0.0","info":{"title":"T","version":"1"},"servers":[{"url":"https://x.test"}],
      "security":[{"bearer":[]}],
      "components":{"securitySchemes":{
        "bearer":{"type":"http","scheme":"bearer"},
        "hk":{"type":"apiKey","in":"header","name":"X-Key"}}},
      "paths":{"/pets/{petId}":{
        "get":{"summary":"get","parameters":[
          {"name":"petId","in":"path","required":true,"example":7}],"responses":{"200":{"description":"ok"}}},
        "put":{"summary":"hk","security":[{"hk":[]}],"responses":{"200":{"description":"ok"}}}}}})",
                                   Format::Json);
    auto c = imported.collection;
    ASSERT_EQ(c.root.requests.at(0).request.url, "{{base_url}}/pets/{{pet_id}}");
    for (auto& v : c.variables) {
        if (v.name == "bearer_token" || v.name == "api_key") {
            v.value = "SECRET_" + v.name;
            v.secret = false; // the name alone must still keep it out
        }
    }
    c.root.requests.at(0).request.url += "?t={{bearer_token}}&k={{api_key}}";
    for (const auto format : {Format::Yaml, Format::Json}) {
        const auto out = mr::openapi::exportSpec(c, {}, format);
        EXPECT_NE(out.text.find("/pets/{pet_id}"), std::string::npos) << out.text;
        EXPECT_EQ(out.text.find("SECRET_"), std::string::npos) << out.text;
        const auto again = reimport(out.text, format);
        const auto& vars = again.collection.variables;
        EXPECT_TRUE(std::ranges::any_of(
            vars, [](const mr::core::Variable& v) { return v.name == "pet_id"; }));
    }
}

TEST(Export, OAuth2Scheme) {
    mr::core::Collection c;
    c.name = "OAuth";
    c.variables.push_back({"client_id", "CLIENTIDVALUE", false});
    c.auth.kind = AuthKind::OAuth2;
    c.auth.oauth2.grant = mr::core::OAuth2Grant::ClientCredentials;
    c.auth.oauth2.tokenUrl = "https://auth.example.com/token";
    c.auth.oauth2.clientId = "LITERALCLIENT";
    c.auth.oauth2.clientSecret = "SECRETVALUE";
    c.auth.oauth2.scope = "a  b";
    mr::core::addRequest(c, {}, "get", req("GET", "https://api.example.com/x"));
    auto other = req("GET", "https://api.example.com/y");
    other.auth = c.auth;
    other.auth.oauth2.scope = "c";
    other.auth.oauth2.clientId = "{{client_id}}";
    mr::core::addRequest(c, {}, "other", other);
    for (const auto format : {Format::Yaml, Format::Json}) {
        const auto out = mr::openapi::exportSpec(c, {}, format);
        for (const char* secret : {"LITERALCLIENT", "SECRETVALUE", "CLIENTIDVALUE"}) {
            EXPECT_EQ(out.text.find(secret), std::string::npos) << secret << "\n" << out.text;
        }
        if (format == Format::Json) {
            const Json doc = parsedJson(out.text);
            const Json& scheme = doc["components"]["securitySchemes"]["oauth2Auth"];
            EXPECT_EQ(scheme["type"], "oauth2");
            const Json& flow = scheme["flows"]["clientCredentials"];
            EXPECT_EQ(flow["tokenUrl"], "https://auth.example.com/token");
            EXPECT_FALSE(flow.contains("authorizationUrl"));
            EXPECT_EQ(flow["scopes"], Json::parse(R"({"a":"","b":"","c":""})"));
            EXPECT_EQ(doc["security"], Json::parse(R"([{"oauth2Auth":["a","b"]}])"));
            EXPECT_FALSE(doc["paths"]["/x"]["get"].contains("security"));
            EXPECT_EQ(doc["paths"]["/y"]["get"]["security"],
                      Json::parse(R"([{"oauth2Auth":["c"]}])"));
        }
    }
}

TEST(Export, OAuth2AuthorizationCodeRoundTrip) {
    mr::core::Collection c;
    c.name = "OAuth";
    mr::core::Environment env;
    env.name = "Prod";
    env.slug = "prod";
    env.variables.push_back({"login_base", "https://auth.example.com", false});
    c.environments.push_back(env);
    c.auth.kind = AuthKind::OAuth2;
    c.auth.oauth2.grant = mr::core::OAuth2Grant::AuthorizationCode;
    c.auth.oauth2.authUrl = "{{login_base}}/authorize?audience=api&client_secret=QSECRET";
    c.auth.oauth2.tokenUrl = "https://user:PASSWORD@auth.example.com/token";
    c.auth.oauth2.clientId = "{{client_id}}";
    c.auth.oauth2.scope = "read:pets openid";
    c.auth.oauth2.callbackUrl = "http://127.0.0.1:8765/callback";
    mr::core::addRequest(c, {}, "get", req("GET", "https://api.example.com/x"));
    const auto out = mr::openapi::exportSpec(c, {}, Format::Yaml);
    for (const char* secret : {"QSECRET", "PASSWORD", "user:", "8765"}) {
        EXPECT_EQ(out.text.find(secret), std::string::npos) << secret << "\n" << out.text;
    }
    const auto back = reimport(out.text, Format::Yaml);
    ASSERT_EQ(back.collection.auth.kind, AuthKind::OAuth2) << out.text;
    const auto& o = back.collection.auth.oauth2;
    EXPECT_EQ(o.grant, mr::core::OAuth2Grant::AuthorizationCode);
    EXPECT_EQ(o.authUrl, "https://auth.example.com/authorize?audience=api");
    EXPECT_EQ(o.tokenUrl, "https://auth.example.com/token");
    EXPECT_EQ(o.scope, "read:pets openid");
    EXPECT_EQ(o.clientId, "{{client_id}}");
    std::vector<std::string> messages;
    for (const auto& w : out.warnings) {
        messages.push_back(w.message);
    }
    EXPECT_NE(std::ranges::find(messages, "OAuth2 Token URL had credentials; they were left out"),
              messages.end());
}

TEST(Export, OAuth2UnusableTokenUrlGivesNoScheme) {
    mr::core::Collection c;
    c.name = "OAuth";
    c.auth.kind = AuthKind::OAuth2;
    c.auth.oauth2.tokenUrl = "{{nowhere}}/token";
    mr::core::addRequest(c, {}, "get", req("GET", "https://api.example.com/x"));
    const auto out = mr::openapi::exportSpec(c, {}, Format::Json);
    const Json doc = parsedJson(out.text);
    EXPECT_FALSE(doc.contains("components"));
    EXPECT_FALSE(doc.contains("security"));
    ASSERT_FALSE(out.warnings.empty());
    EXPECT_EQ(out.warnings.back().message,
              "OAuth2 Token URL \"{{nowhere}}/token\" is not usable; no security");
}

TEST(Export, OAuth2UrlNeverUsesCredentialVariables) {
    mr::core::Collection c;
    c.name = "OAuth";
    mr::core::Environment env;
    env.name = "Prod";
    env.slug = "prod";
    env.variables.push_back({"api_key", "https://APIKEYVALUE.example.com", false});
    env.variables.push_back({"hidden_base", "https://HIDDENVALUE.example.com", true});
    c.environments.push_back(env);
    c.variables.push_back({"api_key", "https://APIKEYCOLLECTION.example.com", false});
    c.auth.kind = AuthKind::OAuth2;
    c.auth.oauth2.grant = mr::core::OAuth2Grant::AuthorizationCode;
    c.auth.oauth2.tokenUrl = "{{api_key}}/token";
    c.auth.oauth2.authUrl = "{{hidden_base}}/authorize?client_secret=WARNSECRET";
    mr::core::addRequest(c, {}, "a", req("GET", "{{api_key}}/a"));
    mr::core::addRequest(c, {}, "b", req("GET", "{{hidden_base}}/b"));
    for (const auto format : {Format::Yaml, Format::Json}) {
        const auto out = mr::openapi::exportSpec(c, {}, format);
        for (const char* secret :
             {"APIKEYVALUE", "APIKEYCOLLECTION", "HIDDENVALUE", "WARNSECRET"}) {
            EXPECT_EQ(out.text.find(secret), std::string::npos) << secret << "\n" << out.text;
            for (const auto& w : out.warnings) {
                EXPECT_EQ(w.message.find(secret), std::string::npos) << w.message;
            }
        }
        EXPECT_EQ(out.text.find("oauth2Auth"), std::string::npos) << out.text;
    }
}

} // namespace

TEST(Export, FunctionWarningListsTenCalls) {
    mr::core::Collection c;
    c.name = "Fn";
    mr::core::Request many = req("POST", "https://api.example.com/items");
    for (int i = 0; i < 25; ++i) {
        many.headers.push_back({.name = "X-" + std::to_string(i),
                                .value = "{{Timestamp(\"" + std::to_string(i) + "\")}}",
                                .enabled = true});
    }
    mr::core::addRequest(c, {}, "many", many);
    const auto out = mr::openapi::exportSpec(c, {}, Format::Json);
    std::string expected = "Function placeholders are exported as plain text: ";
    for (int i = 0; i < 10; ++i) {
        expected +=
            (i == 0 ? "" : ", ") + std::string("{{Timestamp(\"") + std::to_string(i) + "\")}}";
    }
    expected += " and 15 more";
    ASSERT_EQ(out.warnings.size(), 1U);
    EXPECT_EQ(out.warnings[0].message, expected);
}

TEST(Export, FunctionsStayLiteral) {
    mr::core::Collection c;
    c.name = "Fn";
    c.variables.push_back({"base", "https://api.example.com", false});
    mr::core::addRequest(c, {}, "get", req("GET", "{{base}}/items/{{Uuidv4}}"));
    auto out = mr::openapi::exportSpec(c, {}, Format::Json);
    Json doc = parsedJson(out.text);
    // Literal braces in a path key are percent-encoded, as for any literal brace: never a
    // template, so never a path parameter.
    ASSERT_TRUE(doc["paths"].contains("/items/%7B%7BUuidv4%7D%7D")) << out.text;
    EXPECT_FALSE(doc["paths"]["/items/%7B%7BUuidv4%7D%7D"]["get"].contains("parameters"));
    ASSERT_EQ(out.warnings.size(), 1U);
    EXPECT_EQ(out.warnings[0].message,
              "Function placeholders are exported as plain text: {{Uuidv4}}");
    EXPECT_TRUE(load(out.text, Format::Json).spec) << out.text;

    // A function prefix is not a server variable; one warning lists every function once.
    mr::core::Request ping = req("POST", "{{Timestamp}}/ping");
    ping.headers.push_back({.name = "X-Id", .value = "{{Uuidv4}}", .enabled = true});
    mr::core::addRequest(c, {}, "ping", ping);
    out = mr::openapi::exportSpec(c, {}, Format::Json);
    doc = parsedJson(out.text);
    ASSERT_EQ(doc["servers"].size(), 1U);
    EXPECT_EQ(doc["servers"][0]["url"], "https://api.example.com");
    EXPECT_TRUE(doc["paths"].contains("/%7B%7BTimestamp%7D%7D/ping")) << out.text;
    ASSERT_EQ(out.warnings.size(), 1U);
    EXPECT_EQ(out.warnings[0].message,
              "Function placeholders are exported as plain text: {{Uuidv4}}, {{Timestamp}}");
}
