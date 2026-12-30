#include "mcp_test_support.h"
#include "mr/core/collection.h"
#include "mr/core/model.h"
#include "mr/core/oauth2.h"
#include "mr/storage/store.h"
#include "mr/storage/tokens.h"
#include "mr/ui/app_paths.h"
#include "mr/ui/collection_session.h"
#include "mr/ui/preferences_dialog.h"
#include "test_server.h"

#include <QByteArray>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QIODevice>
#include <QTemporaryDir>
#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <httplib.h>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>

namespace {

namespace core = mr::core;
using mr::mcp::test::Harness;
using mr::mcp::test::pathOf;
using nlohmann::json;

/// Every file below `dir` with its bytes.
std::map<QString, QByteArray> allFiles(const QString& dir) {
    std::map<QString, QByteArray> out;
    QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString p = it.next();
        QFile f(p);
        if (f.open(QIODevice::ReadOnly)) {
            out[p] = f.readAll();
        }
    }
    return out;
}

class SendTools : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        dir = tmp.path() + "/pets";
        server.server().Get("/pets", [](const httplib::Request&, httplib::Response& res) {
            res.set_header("Set-Cookie", "sid=abc; Path=/");
            res.set_content(R"({"id":7})", "application/json");
        });
        server.server().Get("/big", [](const httplib::Request&, httplib::Response& res) {
            res.set_content(std::string(300 * 1024, 'x'), "text/plain");
        });
        core::Collection c;
        c.name = "Pets";
        c.variables = {{"base", server.url(""), false}};
        c.environments.push_back({.slug = "dev", .name = "Dev", .variables = {}});
        const auto folder = core::addFolder(c, {}, "pets");
        core::Request list;
        list.url = "{{base}}/pets";
        const auto r = core::addRequest(c, *folder, "list", list);
        core::findRequest(c, *r)->testScript =
            "test('id', () => expect(res.json().id).toBe(7));\nconsole.log('done');\n"
            "env.set('seen', '1');\ncollection.set('base_seen', 'y');\n";
        core::Request big;
        big.url = "{{base}}/big";
        core::addRequest(c, *folder, "big", big);
        ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), c.name).ok);
        ASSERT_TRUE(mr::storage::saveCollection(pathOf(dir), c).ok);
        h = std::make_unique<Harness>(dir, tmp.path() + "/settings.ini");
    }

    void allow() { h->settings.setValue(mr::ui::kAllowAgentSendKey, true); }

    QTemporaryDir tmp;
    QString dir;
    TestServer server;
    std::unique_ptr<Harness> h;
};

} // namespace

TEST_F(SendTools, OffByDefault) {
    const std::string off =
        "Sending is off. Ask the user to turn on Preferences › Let AI agents send requests";
    EXPECT_EQ(h->error("send_request", {{"path", {"pets", "list"}}}), off);
    EXPECT_EQ(h->error("run_folder", {{"path", {"pets"}}}), off);
}

TEST_F(SendTools, SendsToTestServer) {
    allow();
    json r = h->ok("send_request", {{"path", {"pets", "list"}}, {"environment", "dev"}});
    EXPECT_EQ(r["status"], 200);
    EXPECT_EQ(r["body"], R"({"id":7})");
    ASSERT_EQ(r["tests"].size(), 1U);
    EXPECT_EQ(r["tests"][0]["passed"], true);
    EXPECT_EQ(r["console"][0]["text"], "done");
    EXPECT_EQ(r.dump().find("\"sent\""), std::string::npos);
}

TEST_F(SendTools, BodyIsCapped) {
    allow();
    json r = h->ok("send_request", {{"path", {"pets", "big"}}});
    EXPECT_EQ(r["body"].get<std::string>().size(), 256U * 1024U);
    EXPECT_EQ(r["bodyNote"], "[truncated: 307200 bytes in all]");
}

TEST_F(SendTools, McpSendDiscardsScriptEdits) {
    allow();
    const auto before = allFiles(dir);
    h->ok("send_request", {{"path", {"pets", "list"}}, {"environment", "dev"}});
    EXPECT_EQ(allFiles(dir), before);
}

TEST_F(SendTools, NoHistoryNoCookieWrite) {
    allow();
    const QString data = QString::fromStdString(mr::ui::AppPaths::standard().dataDir.string());
    const auto before = allFiles(data);
    h->ok("send_request", {{"path", {"pets", "list"}}});
    EXPECT_EQ(allFiles(data), before);
}

TEST_F(SendTools, RunFolderOrder) {
    allow();
    json r = h->ok("run_folder", {{"path", {"pets"}}});
    ASSERT_EQ(r["results"].size(), 2U);
    EXPECT_EQ(r["results"][0]["path"], json({"pets", "list"}));
    EXPECT_EQ(r["results"][0]["status"], 200);
    EXPECT_EQ(r["results"][1]["path"], json({"pets", "big"}));
    EXPECT_EQ(r["results"][0].contains("body"), false);
}

TEST_F(SendTools, AuthCodeWithoutTokenFails) {
    allow();
    auto& s = h->context.session();
    core::RequestItem item = *core::findRequest(s.collection(), {"pets", "list"});
    item.request.auth.kind = core::AuthKind::OAuth2;
    item.request.auth.oauth2.grant = core::OAuth2Grant::AuthorizationCode;
    item.request.auth.oauth2.authUrl = server.url("/auth");
    item.request.auth.oauth2.tokenUrl = server.url("/token");
    item.request.auth.oauth2.clientId = "app";
    s.updateRequest({"pets", "list"}, item);
    ASSERT_TRUE(s.flush());
    json r = h->ok("send_request", {{"path", {"pets", "list"}}});
    EXPECT_EQ(r["error"], "No usable OAuth 2.0 token; press Get New Access Token in the app first")
        << r.dump();
}

TEST_F(SendTools, ReadOnlyTokensAreNotRefreshed) {
    allow();
    std::atomic<int> tokenCalls{0};
    server.server().Post("/token", [&](const httplib::Request&, httplib::Response& res) {
        ++tokenCalls;
        res.set_content(R"({"access_token":"new","refresh_token":"rotated"})", "application/json");
    });
    auto& s = h->context.session();
    core::RequestItem item = *core::findRequest(s.collection(), {"pets", "list"});
    item.request.auth.kind = core::AuthKind::OAuth2;
    item.request.auth.oauth2.grant = core::OAuth2Grant::AuthorizationCode;
    item.request.auth.oauth2.authUrl = server.url("/auth");
    item.request.auth.oauth2.tokenUrl = server.url("/token");
    item.request.auth.oauth2.clientId = "app";
    s.updateRequest({"pets", "list"}, item);
    ASSERT_TRUE(s.flush());
    core::OAuth2Token old;
    old.owner = core::ownerKey({"pets", "list"});
    old.grant = core::OAuth2Grant::AuthorizationCode;
    old.tokenUrl = server.url("/token");
    old.authUrl = server.url("/auth");
    old.clientId = "app";
    old.accessToken = "expired";
    old.refreshToken = "only-one";
    old.expiresAt = std::chrono::system_clock::now() - std::chrono::hours(1);
    ASSERT_TRUE(mr::storage::saveToken(pathOf(dir), old).ok);
    h->context.reopen();
    json r = h->ok("send_request", {{"path", {"pets", "list"}}});
    EXPECT_EQ(r["error"], "No usable OAuth 2.0 token; press Get New Access Token in the app first");
    EXPECT_EQ(tokenCalls.load(), 0);
}

TEST_F(SendTools, RunFolderChainsInMemory) {
    allow();
    server.server().Get("/use", [](const httplib::Request& req, httplib::Response& res) {
        res.set_content(req.get_header_value("X-Id") + "|" + req.get_header_value("Cookie"),
                        "text/plain");
    });
    auto& s = h->context.session();
    core::RequestItem use;
    use.request.url = server.url("/use");
    use.request.headers = {{.name = "X-Id", .value = "{{base_seen}}", .enabled = true}};
    const auto path = s.addRequest({"pets"}, "use");
    ASSERT_TRUE(path.has_value());
    use.slug = path->back();
    use.name = "use";
    use.testScript = "test('chained', () => expect(res.body).toBe('y|sid=abc'));";
    s.updateRequest(*path, use);
    ASSERT_TRUE(s.flush());
    const auto before = allFiles(dir);
    const json r = h->ok("run_folder", {{"path", {"pets"}}, {"environment", "dev"}});
    ASSERT_EQ(r["results"].size(), 3U) << r.dump();
    EXPECT_EQ(r["results"][2]["tests"][0]["passed"], true) << r.dump();
    EXPECT_EQ(allFiles(dir), before);
}
