#include <gtest/gtest.h>
#include <mr/core/collection.h>
#include <mr/core/environment.h>
#include <mr/core/model.h>
#include <mr/storage/redact.h>
#include <string>
#include <utility>
#include <vector>

using namespace mr;

namespace {

core::RequestItem item(std::string slug, std::string token) {
    core::RequestItem it;
    it.slug = slug;
    it.name = std::move(slug);
    it.request.auth.kind = core::AuthKind::Bearer;
    it.request.auth.token = std::move(token);
    return it;
}

} // namespace

TEST(Redact, RequestTypedValuesEmptied) {
    core::Request r;
    r.auth.username = "bob";
    r.auth.password = "hunter2";
    r.auth.token = "abc";
    r.auth.keyValue = "k1";
    r.auth.oauth2.clientId = "cid";
    r.auth.oauth2.clientSecret = "s";
    r.options.clientKeyPassphrase = "p";
    r.headers = {{"authorization", "Bearer abc", true},
                 {"Proxy-Authorization", "Basic x", true},
                 {"Cookie", "sid=1", true},
                 {"X-Other", "abc", true}};
    storage::redactRequestCredentials(r);
    EXPECT_EQ(r.auth.username, "bob");
    EXPECT_EQ(r.auth.password, "");
    EXPECT_EQ(r.auth.token, "");
    EXPECT_EQ(r.auth.keyValue, "");
    EXPECT_EQ(r.auth.oauth2.clientId, "cid");
    EXPECT_EQ(r.auth.oauth2.clientSecret, "");
    EXPECT_EQ(r.options.clientKeyPassphrase, std::string());
    EXPECT_EQ(r.headers[0].value, "");
    EXPECT_EQ(r.headers[1].value, "");
    EXPECT_EQ(r.headers[2].value, "");
    EXPECT_EQ(r.headers[3].value, "abc");
}

TEST(Redact, PlaceholdersKept) {
    core::Request r;
    r.auth.token = "{{api_token}}";
    r.headers = {{"Authorization", "Bearer {{t}}", true}, {"Cookie", "sid={{sid}}", true}};
    storage::redactRequestCredentials(r);
    EXPECT_EQ(r.auth.token, "{{api_token}}");
    EXPECT_EQ(r.headers[0].value, "Bearer {{t}}");
    EXPECT_EQ(r.headers[1].value, "sid={{sid}}");
}

TEST(Redact, CollectionWalksEveryLevel) {
    core::Collection c;
    c.name = "C";
    c.auth.kind = core::AuthKind::Basic;
    c.auth.password = "a";
    c.defaults.clientKeyPassphrase = "b";
    c.variables = {core::Variable{.name = "base_url", .value = "https://x"}};
    core::Folder inner;
    inner.slug = "inner";
    inner.name = "inner";
    inner.auth.kind = core::AuthKind::Bearer;
    inner.auth.token = "c";
    inner.requests.push_back(item("deep", "d"));
    inner.requests.back().preRequestScript = "pm()";
    inner.order = {"deep"};
    core::Folder outer;
    outer.slug = "outer";
    outer.name = "outer";
    outer.folders.push_back(inner);
    outer.order = {"inner"};
    c.root.folders.push_back(outer);
    c.root.order = {"outer"};
    const auto variables = c.variables;
    storage::redactCollectionCredentials(c);
    EXPECT_EQ(c.auth.password, "");
    EXPECT_EQ(c.defaults.clientKeyPassphrase, std::string());
    const core::Folder& in = c.root.folders[0].folders[0];
    EXPECT_EQ(in.auth.token, "");
    EXPECT_EQ(in.requests[0].request.auth.token, "");
    EXPECT_EQ(in.requests[0].preRequestScript, "pm()");
    EXPECT_EQ(c.variables, variables);
}

TEST(Redact, CollectionEmptiesUrlPasswords) {
    core::Collection c;
    c.defaults.proxyUrl = "http://u:proxypw@proxy:8080";
    core::RequestItem typed = item("typed", "");
    typed.request.url = "https://alice:s3cret@host/x?q=1";
    typed.request.options.proxyUrl = "http://p:pw2@proxy";
    core::RequestItem kept = item("kept", "");
    kept.request.url = "https://alice:{{pw}}@host/x";
    core::RequestItem plain = item("plain", "");
    plain.request.url = "{{base_url}}/a@b:c";
    core::Folder f;
    f.slug = "f";
    f.name = "f";
    f.defaults.proxyUrl = "http://x:y@p";
    f.requests = {typed, kept, plain};
    c.root.folders.push_back(f);
    storage::redactCollectionCredentials(c);
    EXPECT_EQ(c.defaults.proxyUrl, std::string("http://u@proxy:8080"));
    const core::Folder& out = c.root.folders[0];
    EXPECT_EQ(out.defaults.proxyUrl, std::string("http://x@p"));
    EXPECT_EQ(out.requests[0].request.url, "https://alice@host/x?q=1");
    EXPECT_EQ(out.requests[0].request.options.proxyUrl, std::string("http://p@proxy"));
    EXPECT_EQ(out.requests[1].request.url, "https://alice:{{pw}}@host/x");
    EXPECT_EQ(out.requests[2].request.url, "{{base_url}}/a@b:c");
}

TEST(Redact, RequestRedactionLeavesUrlsAsHistoryKeepsThem) {
    core::Request r;
    r.url = "https://alice:s3cret@host/x";
    storage::redactRequestCredentials(r);
    EXPECT_EQ(r.url, "https://alice:s3cret@host/x");
}
