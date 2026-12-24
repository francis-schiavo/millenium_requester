#include <gtest/gtest.h>
#include <mr/core/inherit.h>
#include <mr/core/variables.h>
#include <string>
#include <vector>

using namespace mr::core;

namespace {

Auth bearer(std::string token) {
    Auth a;
    a.kind = AuthKind::Bearer;
    a.token = std::move(token);
    return a;
}

/// Collection with folder `api` > `v1` and a request `get` in `v1`.
Collection tree() {
    Collection c;
    c.name = "c";
    const auto api = *addFolder(c, {}, "api");
    const auto v1 = *addFolder(c, api, "v1");
    addRequest(c, v1, "get", Request{});
    return c;
}

const ItemPath kGet{"api", "v1", "get"};

std::string headerValue(const Request& r, const std::string& name) {
    for (const auto& h : r.headers) {
        if (h.name == name && h.enabled) {
            return h.value;
        }
    }
    return "<none>";
}

} // namespace

TEST(Inherit, EffectiveAuthUsesNearestFolder) {
    auto c = tree();
    c.auth = bearer("collection");
    findFolder(c, {"api"})->auth = bearer("api");
    findFolder(c, {"api", "v1"})->auth = bearer("v1");
    EXPECT_EQ(effectiveAuth(c, kGet).token, "v1");
    findFolder(c, {"api", "v1"})->auth = Auth{}; // inherit again
    EXPECT_EQ(effectiveAuth(c, kGet).token, "api");
    findRequest(c, kGet)->request.auth = bearer("own");
    EXPECT_EQ(effectiveAuth(c, kGet).token, "own");
}

TEST(Inherit, EffectiveAuthFallsBackToCollection) {
    auto c = tree();
    c.auth = bearer("collection");
    const auto auth = effectiveAuth(c, kGet);
    EXPECT_EQ(auth.kind, AuthKind::Bearer);
    EXPECT_EQ(auth.token, "collection");
}

TEST(Inherit, InheritWithNothingAboveIsNone) {
    auto c = tree();
    EXPECT_EQ(effectiveAuth(c, kGet).kind, AuthKind::None);
    c.auth = Auth{}; // a collection that says Inherit has nothing above it either
    EXPECT_EQ(effectiveAuth(c, kGet).kind, AuthKind::None);
}

TEST(Inherit, ExplicitNoneStopsInheritance) {
    auto c = tree();
    c.auth = bearer("collection");
    findFolder(c, {"api"})->auth = noAuth();
    EXPECT_EQ(effectiveAuth(c, kGet).kind, AuthKind::None);
}

TEST(Inherit, EffectiveAuthFollowsCurrentTree) {
    auto c = tree();
    const auto other = *addFolder(c, {}, "other");
    findFolder(c, {"api"})->auth = bearer("api");
    findFolder(c, other)->auth = bearer("other");
    EXPECT_EQ(effectiveAuth(c, kGet).token, "api");
    // Renaming the parent folder changes the path; recomputing from the new path follows the tree.
    const auto renamed = *renameItem(c, {"api"}, "Renamed");
    EXPECT_NE(renamed, (ItemPath{"api"}));
    ItemPath newPath{renamed[0], "v1", "get"};
    EXPECT_EQ(effectiveAuth(c, newPath).token, "api");
    // A request that is no longer there still uses the folders above it.
    EXPECT_EQ(effectiveAuth(c, kGet).kind, AuthKind::None);
    findFolder(c, renamed)->auth = bearer("changed");
    EXPECT_EQ(effectiveAuth(c, newPath).token, "changed");
}

TEST(Inherit, AuthFieldsResolveVariables) {
    auto c = tree();
    c.auth = bearer("{{tok}}");
    VariableScopes scopes;
    scopes.push({{"tok", "abc"}});
    std::vector<std::string> unresolved;
    auto request = resolveRequest(findRequest(c, kGet)->request, scopes, unresolved);
    applyAuth(request, resolveAuth(effectiveAuth(c, kGet), scopes, unresolved));
    EXPECT_EQ(headerValue(request, "Authorization"), "Bearer abc");
    EXPECT_TRUE(unresolved.empty());
}

TEST(Inherit, ExplicitAuthorizationHeaderWins) {
    Request r;
    r.headers = {{"authorization", "Token mine", true}};
    applyAuth(r, bearer("x"));
    ASSERT_EQ(r.headers.size(), 1U);
    EXPECT_EQ(r.headers[0].value, "Token mine");

    Request disabled;
    disabled.headers = {{"Authorization", "Token mine", false}};
    applyAuth(disabled, bearer("x"));
    EXPECT_EQ(headerValue(disabled, "Authorization"), "Bearer x");
}

TEST(Inherit, ApiKeyInQueryIsEncoded) {
    Request r;
    r.url = "https://h/p";
    Auth a;
    a.kind = AuthKind::ApiKey;
    a.keyName = "key";
    a.keyValue = "a b";
    a.in = ApiKeyIn::Query;
    applyAuth(r, a);
    EXPECT_EQ(r.url, "https://h/p?key=a%20b");

    Request existing;
    existing.url = "https://h/p?x=1+2#frag";
    applyAuth(existing, a);
    EXPECT_EQ(existing.url, "https://h/p?x=1+2&key=a%20b#frag");
}

TEST(Inherit, ApiKeyInHeader) {
    Request r;
    Auth a;
    a.kind = AuthKind::ApiKey;
    a.keyName = "X-Api-Key";
    a.keyValue = "secret";
    applyAuth(r, a);
    EXPECT_EQ(headerValue(r, "X-Api-Key"), "secret");
    EXPECT_EQ(r.url, "");
}

TEST(Inherit, ApiKeyHeaderDoesNotDuplicateExplicitHeader) {
    Request r;
    r.headers = {{"x-api-key", "explicit", true}, {"X-Other", "1", true}};
    Auth a;
    a.kind = AuthKind::ApiKey;
    a.keyName = "X-Api-Key";
    a.keyValue = "secret";
    applyAuth(r, a);
    ASSERT_EQ(r.headers.size(), 2U);
    EXPECT_EQ(headerValue(r, "x-api-key"), "explicit");
    // A disabled header of that name does not count: the key is added.
    Request disabled;
    disabled.headers = {{"X-Api-Key", "off", false}};
    applyAuth(disabled, a);
    ASSERT_EQ(disabled.headers.size(), 2U);
    EXPECT_EQ(disabled.headers.back().value, "secret");
}

TEST(Inherit, BasicAuthEncodesUtf8) {
    Request r;
    Auth a;
    a.kind = AuthKind::Basic;
    a.username = "user";
    a.password = "p\xC3\xA4ssword";
    applyAuth(r, a);
    EXPECT_EQ(headerValue(r, "Authorization"), "Basic dXNlcjpww6Rzc3dvcmQ=");
}

TEST(Inherit, Base64MatchesRfcVectors) {
    EXPECT_EQ(base64Encode(""), "");
    EXPECT_EQ(base64Encode("f"), "Zg==");
    EXPECT_EQ(base64Encode("fo"), "Zm8=");
    EXPECT_EQ(base64Encode("foo"), "Zm9v");
    EXPECT_EQ(base64Encode("foob"), "Zm9vYg==");
    EXPECT_EQ(base64Encode("fooba"), "Zm9vYmE=");
    EXPECT_EQ(base64Encode("foobar"), "Zm9vYmFy");
}

TEST(Inherit, NoneAndInheritChangeNothing) {
    Request r;
    r.url = "u";
    const Request before = r;
    applyAuth(r, noAuth());
    applyAuth(r, Auth{});
    EXPECT_EQ(r, before);
}

TEST(Inherit, EffectiveOptionsMergeFieldByField) {
    auto c = tree();
    c.defaults.followRedirects = false;
    c.defaults.timeoutMs = 1000;
    findFolder(c, {"api", "v1"})->defaults.verifyTls = false;
    findFolder(c, {"api"})->defaults.timeoutMs = 2000;
    findRequest(c, kGet)->request.options.timeoutMs = 3000;
    const auto o = effectiveOptions(c, kGet);
    EXPECT_EQ(o.timeoutMs, 3000);
    EXPECT_EQ(o.verifyTls, false);
    EXPECT_EQ(o.followRedirects, false);
    EXPECT_FALSE(o.clientCert);
    EXPECT_FALSE(o.proxy);
    findRequest(c, kGet)->request.options.timeoutMs.reset();
    EXPECT_EQ(effectiveOptions(c, kGet).timeoutMs, 2000);
}

TEST(Inherit, OwnSettingsStandInForTheStoredRequest) {
    auto c = tree();
    c.auth = bearer("collection");
    c.defaults.timeoutMs = 5000;
    c.defaults.verifyTls = true;
    findFolder(c, {"api"})->defaults.verifyTls = false;
    // Unsaved edits of the open editor win over what is stored.
    Auth own = bearer("own");
    EXPECT_EQ(effectiveAuth(c, kGet, own).token, "own");
    Auth inherit;
    EXPECT_EQ(effectiveAuth(c, kGet, inherit).token, "collection");
    Options mine;
    mine.timeoutMs = 7;
    const Options merged = effectiveOptions(c, kGet, mine);
    EXPECT_EQ(merged.timeoutMs, 7);
    EXPECT_EQ(merged.verifyTls, false);
    // A request that is gone from the collection still gets its folders and its own settings.
    const ItemPath gone{"api", "v1", "missing"};
    EXPECT_EQ(effectiveAuth(c, gone, inherit).token, "collection");
    EXPECT_EQ(effectiveOptions(c, gone, mine).timeoutMs, 7);
}

TEST(Inherit, SourceOfOAuth2IsFolder) {
    Collection c;
    c.name = "c";
    const auto pets = *addFolder(c, {}, "Pets");
    addRequest(c, pets, "list", Request{});
    const ItemPath list{"pets", "list"};
    c.auth = bearer("collection");
    Auth oauth;
    oauth.kind = AuthKind::OAuth2;
    oauth.oauth2.clientId = "folder";
    findFolder(c, pets)->auth = oauth;

    const AuthSource fromFolder = effectiveAuthSource(c, list, Auth{});
    EXPECT_EQ(fromFolder.auth.kind, AuthKind::OAuth2);
    EXPECT_EQ(fromFolder.auth.oauth2.clientId, "folder");
    EXPECT_EQ(fromFolder.owner, "pets");
    EXPECT_EQ(fromFolder.ownerLabel, "folder \"Pets\"");
    EXPECT_EQ(effectiveAuth(c, list, Auth{}), fromFolder.auth);

    Auth own = oauth;
    own.oauth2.clientId = "own";
    const AuthSource fromRequest = effectiveAuthSource(c, list, own);
    EXPECT_EQ(fromRequest.auth.oauth2.clientId, "own");
    EXPECT_EQ(fromRequest.owner, "pets/list");
    EXPECT_EQ(fromRequest.ownerLabel, "request");

    findFolder(c, pets)->auth = Auth{};
    oauth.oauth2.clientId = "collection";
    c.auth = oauth;
    const AuthSource fromCollection = effectiveAuthSource(c, list, Auth{});
    EXPECT_EQ(fromCollection.auth.oauth2.clientId, "collection");
    EXPECT_EQ(fromCollection.owner, "");
    EXPECT_EQ(fromCollection.ownerLabel, "collection");
}

TEST(Inherit, ApplyAuthLeavesOAuth2Alone) {
    Request r;
    r.url = "https://x.test/";
    Auth oauth;
    oauth.kind = AuthKind::OAuth2;
    oauth.oauth2.clientId = "id";
    applyAuth(r, oauth);
    EXPECT_TRUE(r.headers.empty());
    EXPECT_EQ(r.url, "https://x.test/");
}
