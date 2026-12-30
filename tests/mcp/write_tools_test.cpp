#include "mcp_test_support.h"
#include "mr/core/collection.h"
#include "mr/core/model.h"
#include "mr/storage/store.h"
#include "mr/ui/collection_session.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <qt_wait.h>
#include <string>

namespace {

namespace core = mr::core;
using mr::mcp::test::Harness;
using mr::mcp::test::pathOf;
using nlohmann::json;

QString readText(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

class WriteTools : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        dir = tmp.path() + "/pets";
        ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), "Pets").ok);
        h = std::make_unique<Harness>(dir, tmp.path() + "/settings.ini");
    }

    /// A request "login" at the root with a typed password, written as the app would.
    void addTypedPassword() {
        h->ok("create_request", {{"folder", json::array()}, {"name", "login"}});
        auto& s = h->context.session();
        core::RequestItem item = *core::findRequest(s.collection(), {"login"});
        item.request.auth.kind = core::AuthKind::Basic;
        item.request.auth.username = "alice";
        item.request.auth.password = "typed-pw";
        s.updateRequest({"login"}, item);
        ASSERT_TRUE(s.flush());
    }

    QTemporaryDir tmp;
    QString dir;
    std::unique_ptr<Harness> h;
};

} // namespace

TEST_F(WriteTools, CreateFolderAndRequestFiles) {
    const json f = h->ok("create_folder", {{"parent", json::array()}, {"name", "Pet Store"}});
    EXPECT_EQ(f["path"], json({"pet-store"}));
    const json r =
        h->ok("create_request", {{"folder", {"pet-store"}},
                                 {"name", "List pets"},
                                 {"request", {{"method", "GET"}, {"url", "{{base_url}}/pets"}}}});
    EXPECT_EQ(r["path"], json({"pet-store", "list-pets"}));
    const QString yaml = readText(dir + "/pet-store/list-pets.request.yaml");
    EXPECT_TRUE(yaml.contains("url: \"{{base_url}}/pets\"") || yaml.contains("{{base_url}}/pets"))
        << yaml.toStdString();
    EXPECT_TRUE(QFileInfo::exists(dir + "/pet-store/folder.yaml"));
    EXPECT_EQ(h->error("create_request", {{"folder", {"nope"}}, {"name", "x"}}),
              "No folder at nope");
}

TEST_F(WriteTools, UpdateRequestPatchesNamedFields) {
    h->ok("create_request", {{"folder", json::array()},
                             {"name", "a"},
                             {"request", {{"method", "POST"}, {"url", "http://x/1"}}}});
    h->ok("update_request", {{"path", {"a"}}, {"request", {{"url", "http://x/2"}}}});
    const core::RequestItem* item = core::findRequest(h->context.session().collection(), {"a"});
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->request.url, "http://x/2");
    EXPECT_EQ(item->request.method, "POST");
    EXPECT_EQ(h->error("update_request", {{"path", {"a"}}, {"request", {{"nope", 1}}}}),
              "Unknown request field \"nope\"");
}

TEST_F(WriteTools, UpdateKeepsTypedCredential) {
    addTypedPassword();
    json got = h->ok("get_request", {{"path", {"login"}}});
    json req = got["request"];
    req["url"] = "http://example.invalid/login";
    req.erase("name");
    h->ok("update_request", {{"path", {"login"}}, {"request", req}});
    EXPECT_TRUE(readText(dir + "/login.request.yaml").contains("typed-pw"));
    const core::RequestItem* item = core::findRequest(h->context.session().collection(), {"login"});
    EXPECT_EQ(item->request.auth.password, "typed-pw");
    EXPECT_EQ(item->request.url, "http://example.invalid/login");
}

TEST_F(WriteTools, RefusesTypedCredential) {
    h->ok("create_request", {{"folder", json::array()}, {"name", "a"}});
    EXPECT_EQ(h->error("update_request",
                       {{"path", {"a"}},
                        {"request", {{"auth", {{"kind", "bearer"}, {"token", "abc123"}}}}}}),
              "Credentials are not stored by agents: declare a secret variable and use {{name}} in "
              "\"auth.token\"");
    EXPECT_EQ(h->error("update_request",
                       {{"path", {"a"}},
                        {"request",
                         {{"headers",
                           json::array({{{"name", "Authorization"}, {"value", "Basic eHl6"}}})}}}}),
              "Credentials are not stored by agents: declare a secret variable and use {{name}} "
              "in \"headers.Authorization\"");
    EXPECT_FALSE(readText(dir + "/a.request.yaml").contains("abc123"));
    EXPECT_EQ(h->error("update_collection",
                       {{"auth", {{"kind", "basic"}, {"username", "u"}, {"password", "pw"}}}}),
              "Credentials are not stored by agents: declare a secret variable and use {{name}} "
              "in \"auth.password\"");
}

TEST_F(WriteTools, PlaceholderCredentialAllowed) {
    h->ok("create_request", {{"folder", json::array()}, {"name", "a"}});
    h->ok("update_request",
          {{"path", {"a"}},
           {"request",
            {{"auth", {{"kind", "bearer"}, {"token", "{{token}}"}}},
             {"headers",
              json::array({{{"name", "Authorization"}, {"value", "Bearer {{token}}"}}})}}}});
    const core::RequestItem* item = core::findRequest(h->context.session().collection(), {"a"});
    EXPECT_EQ(item->request.auth.token, "{{token}}");
    h->ok("update_folder", {{"path", json::array()},
                            {"auth", {{"kind", "bearer"}, {"token", "{{token}}"}}},
                            {"defaults", {{"timeoutMs", 5000}}}});
    EXPECT_EQ(h->context.session().collection().auth.token, "{{token}}");
    EXPECT_EQ(h->context.session().collection().defaults.timeoutMs, 5000);
}

TEST_F(WriteTools, RenameMoveDelete) {
    h->ok("create_folder", {{"parent", json::array()}, {"name", "a"}});
    h->ok("create_folder", {{"parent", json::array()}, {"name", "b"}});
    h->ok("create_request", {{"folder", {"a"}}, {"name", "r"}});
    EXPECT_EQ(h->ok("rename_item", {{"path", {"a", "r"}}, {"name", "Renamed"}})["path"],
              json({"a", "renamed"}));
    EXPECT_EQ(h->ok("move_item", {{"path", {"a", "renamed"}}, {"to", {"b"}}})["path"],
              json({"b", "renamed"}));
    EXPECT_TRUE(QFileInfo::exists(dir + "/b/renamed.request.yaml"));
    h->ok("delete_item", {{"path", {"b", "renamed"}}});
    EXPECT_FALSE(QFileInfo::exists(dir + "/b/renamed.request.yaml"));
    EXPECT_EQ(h->error("delete_item", {{"path", json::array()}}),
              "The collection itself cannot be deleted");
}

TEST_F(WriteTools, SetScriptWritesFiles) {
    h->ok("create_folder", {{"parent", json::array()}, {"name", "a"}});
    h->ok("create_request", {{"folder", {"a"}}, {"name", "r"}});
    h->ok("set_script",
          {{"path", {"a", "r"}}, {"kind", "tests"}, {"text", "test('t', () => {});\n"}});
    h->ok("set_script", {{"path", {"a"}}, {"kind", "pre"}, {"text", "vars.set('x', '1');\n"}});
    h->ok("set_script", {{"path", json::array()}, {"kind", "pre"}, {"text", "// root\n"}});
    EXPECT_EQ(readText(dir + "/a/r.test.js"), "test('t', () => {});\n");
    EXPECT_EQ(readText(dir + "/a/_folder.pre.js"), "vars.set('x', '1');\n");
    EXPECT_EQ(readText(dir + "/_collection.pre.js"), "// root\n");
    EXPECT_EQ(h->error("set_script", {{"path", {"a"}}, {"kind", "other"}, {"text", ""}}),
              "\"kind\" must be \"pre\" or \"tests\"");
}

TEST_F(WriteTools, OpenSessionSeesMcpWrite) {
    QString error;
    auto app = mr::ui::CollectionSession::open(dir, error);
    ASSERT_NE(app, nullptr) << error.toStdString();
    h->ok("create_request", {{"folder", json::array()}, {"name", "from agent"}});
    EXPECT_TRUE(
        waitFor([&] { return core::findRequest(app->collection(), {"from-agent"}) != nullptr; },
                [] { return QString("the open session did not reload"); }));
}

TEST_F(WriteTools, CreateCollectionRefusesExisting) {
    EXPECT_EQ(h->error("create_collection", {{"name", "Again"}}),
              "A collection already exists here");
    QTemporaryDir other;
    Harness fresh(other.path() + "/new", other.path() + "/s.ini");
    EXPECT_EQ(fresh.ok("create_collection", {{"name", "New API"}})["name"], "New API");
    EXPECT_TRUE(QFileInfo::exists(other.path() + "/new/collection.yaml"));
    fresh.ok("create_folder", {{"parent", json::array()}, {"name", "x"}});
}

TEST_F(WriteTools, UrlPasswordsRefusedAndKept) {
    const std::string refusal = "Credentials are not stored by agents: declare a secret variable "
                                "and use {{name}} in ";
    EXPECT_EQ(
        h->error("create_request", {{"folder", json::array()},
                                    {"name", "b"},
                                    {"request", {{"url", "https://bob:typedPW@example.com/x"}}}}),
        refusal + "\"url\"");
    EXPECT_FALSE(QFileInfo::exists(dir + "/b.request.yaml"));
    EXPECT_EQ(core::findRequest(h->context.session().collection(), {"b"}), nullptr);
    h->ok("create_request", {{"folder", json::array()}, {"name", "c"}});
    EXPECT_EQ(h->error("update_request",
                       {{"path", {"c"}},
                        {"request",
                         {{"options",
                           {{"proxy", "manual"}, {"proxyUrl", "http://u:proxyPW@proxy:3128"}}}}}}),
              refusal + "\"options.proxyUrl\"");
    EXPECT_EQ(h->error("update_collection",
                       {{"defaults", {{"proxy", "manual"}, {"proxyUrl", "http://u:pw@p:1"}}}}),
              refusal + "\"defaults.proxyUrl\"");

    auto& s = h->context.session();
    core::RequestItem item = *core::findRequest(s.collection(), {"c"});
    item.request.url = "https://bob:typedPW@example.com/x";
    item.request.options.proxy = core::ProxyMode::Manual;
    item.request.options.proxyUrl = "http://u:proxyPW@proxy:3128";
    s.updateRequest({"c"}, item);
    ASSERT_TRUE(s.flush());
    json req = h->ok("get_request", {{"path", {"c"}}})["request"];
    EXPECT_EQ(req["url"], "https://bob@example.com/x");
    req.erase("name");
    req["url"] = "https://bob@example.com/y";
    h->ok("update_request", {{"path", {"c"}}, {"request", req}});
    const core::RequestItem* after = core::findRequest(s.collection(), {"c"});
    EXPECT_EQ(after->request.url, "https://bob:typedPW@example.com/y");
    EXPECT_EQ(after->request.options.proxyUrl.value_or(""), "http://u:proxyPW@proxy:3128");
}
