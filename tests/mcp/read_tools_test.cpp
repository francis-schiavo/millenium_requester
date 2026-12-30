#include "mcp_test_support.h"
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/model.h"
#include "mr/storage/store.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>

namespace {

namespace core = mr::core;
using mr::mcp::test::Harness;
using mr::mcp::test::pathOf;
using nlohmann::json;

class ReadTools : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        dir = tmp.path() + "/pets";
        core::Collection c;
        c.name = "Pets API";
        c.variables = {{"base_url", "http://127.0.0.1", false}, {"token", "", true}};
        c.environments.push_back(
            {.slug = "dev", .name = "Dev", .variables = {{"host", "dev.local", false}}});
        const auto folder = core::addFolder(c, {}, "Pets");
        ASSERT_TRUE(folder.has_value());
        core::findFolder(c, *folder)->variables = {{"pets:last_id", "", false}};
        core::Request r;
        r.method = "POST";
        r.url = "{{base_url}}/pets";
        r.auth.kind = core::AuthKind::Bearer;
        r.auth.token = "TYPED_SECRET";
        r.headers = {{"Authorization", "Basic TYPED_HEADER", true}, {"X-A", "1", true}};
        const auto req = core::addRequest(c, *folder, "create pet", r);
        ASSERT_TRUE(req.has_value());
        core::findRequest(c, *req)->testScript = "test('ok', () => {});\n";
        ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), c.name).ok);
        ASSERT_TRUE(mr::storage::saveCollection(pathOf(dir), c).ok);
        core::LocalState local;
        local.collection["token"] = "CURRENT_SECRET";
        local.environments["dev"]["host"] = "CURRENT_ENV";
        local.folders["pets"]["pets:last_id"] = "CURRENT_FOLDER";
        ASSERT_TRUE(mr::storage::saveLocal(pathOf(dir), local).ok);
        h = std::make_unique<Harness>(dir, tmp.path() + "/settings.ini");
    }

    QTemporaryDir tmp;
    QString dir;
    std::unique_ptr<Harness> h;
};

} // namespace

TEST_F(ReadTools, CollectionTree) {
    json c = h->ok("get_collection");
    EXPECT_EQ(c["name"], "Pets API");
    ASSERT_EQ(c["children"].size(), 1U);
    json& pets = c["children"][0];
    EXPECT_EQ(pets["type"], "folder");
    EXPECT_EQ(pets["slug"], "pets");
    EXPECT_EQ(pets["variables"][0]["name"], "pets:last_id");
    ASSERT_EQ(pets["children"].size(), 1U);
    EXPECT_EQ(pets["children"][0]["type"], "request");
    EXPECT_EQ(pets["children"][0]["slug"], "create-pet");
    EXPECT_EQ(pets["children"][0]["method"], "POST");
    EXPECT_EQ(pets["children"][0]["url"], "{{base_url}}/pets");
    EXPECT_EQ(c["environments"][0]["slug"], "dev");
    EXPECT_EQ(c["environments"][0]["variables"][0]["name"], "host");
    EXPECT_EQ(c["variables"][1]["name"], "token");
    EXPECT_EQ(c["variables"][1]["secret"], true);
    EXPECT_EQ(c["auth"], "none");
}

TEST_F(ReadTools, RequestHasFileFields) {
    json r = h->ok("get_request", {{"path", {"pets", "create-pet"}}});
    EXPECT_EQ(r["request"]["name"], "create pet");
    EXPECT_EQ(r["request"]["method"], "POST");
    EXPECT_EQ(r["request"]["auth"]["kind"], "bearer");
    EXPECT_EQ(r["request"]["auth"].value("token", ""), "");
    EXPECT_EQ(r["testScript"], "test('ok', () => {});\n");
    EXPECT_EQ(r["preRequestScript"], "");
    json f = h->ok("get_folder", {{"path", {"pets"}}});
    EXPECT_EQ(f["folder"]["name"], "Pets");
    EXPECT_EQ(f["folder"]["variables"][0]["name"], "pets:last_id");
}

TEST_F(ReadTools, ReadToolsNeverLeakValues) {
    std::string all = h->call("get_collection").dump();
    all += h->call("get_request", {{"path", {"pets", "create-pet"}}}).dump();
    all += h->call("get_folder", {{"path", {"pets"}}}).dump();
    all += h->call("get_folder", {{"path", json::array()}}).dump();
    for (const char* secret :
         {"TYPED_SECRET", "TYPED_HEADER", "CURRENT_SECRET", "CURRENT_ENV", "CURRENT_FOLDER"}) {
        EXPECT_EQ(all.find(secret), std::string::npos) << secret;
    }
}

TEST_F(ReadTools, UnknownPath) {
    EXPECT_EQ(h->error("get_request", {{"path", {"nope"}}}), "No request at nope");
    EXPECT_EQ(h->error("get_folder", {{"path", {"pets", "x"}}}), "No folder at pets/x");
    EXPECT_EQ(h->error("get_request", {{"path", "pets"}}),
              "\"path\" must be an array of slugs, for example [\"pets\", \"list-pets\"]");
}

TEST_F(ReadTools, HelpTexts) {
    for (const char* tool : {"get_file_format_help", "get_scripting_help"}) {
        const json r = h->call(tool);
        const std::string text = r["content"][0].value("text", std::string());
        EXPECT_EQ(text.rfind("# ", 0), 0U) << tool;
    }
}

TEST(ReadToolsNoCollection, ToolsSayWhy) {
    QTemporaryDir tmp;
    Harness h(tmp.path() + "/missing", tmp.path() + "/s.ini");
    EXPECT_EQ(h.error("get_collection").rfind("No collection: ", 0), 0U);
}
