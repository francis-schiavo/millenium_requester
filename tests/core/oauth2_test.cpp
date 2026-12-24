#include <chrono>
#include <gtest/gtest.h>
#include <mr/core/oauth2.h>

using namespace mr::core;
using namespace std::chrono_literals;

namespace {

OAuth2Settings settings() {
    OAuth2Settings s;
    s.grant = OAuth2Grant::ClientCredentials;
    s.tokenUrl = "https://id.test/token";
    s.authUrl = "https://id.test/authorize";
    s.clientId = "app";
    s.clientSecret = "s3cret";
    s.scope = "read";
    return s;
}

OAuth2Token tokenFor(const OAuth2Settings& s) {
    OAuth2Token t;
    t.grant = s.grant;
    t.tokenUrl = s.tokenUrl;
    t.authUrl = s.authUrl;
    t.clientId = s.clientId;
    t.scope = s.scope;
    t.accessToken = "at";
    return t;
}

} // namespace

TEST(OAuth2Token, ValidityMargin) {
    const auto now = std::chrono::system_clock::now();
    OAuth2Token t;
    t.accessToken = "at";
    EXPECT_TRUE(isTokenValid(t, now));
    t.expiresAt = now + 31s;
    EXPECT_TRUE(isTokenValid(t, now));
    t.expiresAt = now + 30s;
    EXPECT_FALSE(isTokenValid(t, now));
    t.expiresAt = now - 1s;
    EXPECT_FALSE(isTokenValid(t, now));
}

TEST(OAuth2Token, MatchesResolvedSettings) {
    const OAuth2Settings s = settings();
    OAuth2Token t = tokenFor(s);
    EXPECT_TRUE(tokenMatches(t, s));

    OAuth2Settings wider = s;
    wider.scope = "read write";
    EXPECT_FALSE(tokenMatches(t, wider));

    OAuth2Settings otherSecret = s;
    otherSecret.clientSecret = "different";
    EXPECT_TRUE(tokenMatches(t, otherSecret));

    OAuth2Settings otherClient = s;
    otherClient.clientId = "other";
    EXPECT_FALSE(tokenMatches(t, otherClient));

    OAuth2Settings otherTokenUrl = s;
    otherTokenUrl.tokenUrl = "https://id.test/v2/token";
    EXPECT_FALSE(tokenMatches(t, otherTokenUrl));

    // The auth URL matters only for Authorization Code.
    OAuth2Settings otherAuthUrl = s;
    otherAuthUrl.authUrl = "https://other.test/authorize";
    EXPECT_TRUE(tokenMatches(t, otherAuthUrl));

    OAuth2Settings code = s;
    code.grant = OAuth2Grant::AuthorizationCode;
    EXPECT_FALSE(tokenMatches(t, code)); // grant differs
    t.grant = OAuth2Grant::AuthorizationCode;
    EXPECT_TRUE(tokenMatches(t, code));
    code.authUrl = "https://other.test/authorize";
    EXPECT_FALSE(tokenMatches(t, code));
}

TEST(OAuth2Token, OwnerKey) {
    EXPECT_EQ(ownerKey({}), "");
    EXPECT_EQ(ownerKey({"pets"}), "pets");
    EXPECT_EQ(ownerKey({"pets", "list"}), "pets/list");
}
