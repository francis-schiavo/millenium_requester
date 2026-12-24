#include "mr/core/digest.h"
#include "mr/http/oauth2.h"
#include "test_server.h"

#include <chrono>
#include <gtest/gtest.h>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace {

using namespace std::chrono_literals;
using mr::core::OAuth2ClientAuth;
using mr::core::OAuth2Settings;
using mr::http::CancelToken;
using mr::http::SendOptions;
using mr::http::TokenGrant;
using mr::http::TokenRequest;
using mr::http::TokenResult;

/// What the token endpoint received.
struct Seen {
    std::string method;
    std::string body;
    std::string contentType;
    std::string accept;
    std::string authorization;
    bool hasAuthorization = false;
    bool hasCookie = false;
};

/// A token endpoint on 127.0.0.1 at `/token` that records the request and answers `reply`.
class TokenServer {
  public:
    explicit TokenServer(std::string reply = R"({"access_token":"tok","token_type":"Bearer"})",
                         int status = 200)
        : reply_(std::move(reply)), status_(status) {
        server_.server().Post("/token",
                              [this](const httplib::Request& req, httplib::Response& res) {
                                  const std::lock_guard<std::mutex> lock(mutex_);
                                  seen_.method = req.method;
                                  seen_.body = req.body;
                                  seen_.contentType = req.get_header_value("Content-Type");
                                  seen_.accept = req.get_header_value("Accept");
                                  seen_.hasAuthorization = req.has_header("Authorization");
                                  seen_.authorization = req.get_header_value("Authorization");
                                  seen_.hasCookie = req.has_header("Cookie");
                                  res.status = status_;
                                  res.set_content(reply_, "application/json");
                              });
    }

    std::string url() const { return server_.url("/token"); }

    Seen seen() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return seen_;
    }

  private:
    std::string reply_;
    int status_;
    std::mutex mutex_;
    Seen seen_;
    TestServer server_;
};

/// The `name=value` pairs of a form body, values left encoded.
std::map<std::string, std::string> fields(std::string_view body) {
    std::map<std::string, std::string> out;
    while (!body.empty()) {
        const auto amp = body.find('&');
        const std::string_view pair = body.substr(0, amp);
        const auto eq = pair.find('=');
        out[std::string(pair.substr(0, eq))] =
            eq == std::string_view::npos ? "" : std::string(pair.substr(eq + 1));
        body = amp == std::string_view::npos ? std::string_view{} : body.substr(amp + 1);
    }
    return out;
}

OAuth2Settings settings(const std::string& tokenUrl) {
    OAuth2Settings s;
    s.tokenUrl = tokenUrl;
    s.clientId = "client";
    s.clientSecret = "secret";
    return s;
}

TokenResult run(const TokenRequest& r) {
    return mr::http::requestToken(r, SendOptions{}, CancelToken{});
}

std::chrono::seconds expiresIn(const std::string& json) {
    const TokenResult r = mr::http::parseTokenResponse(200, json);
    EXPECT_TRUE(r.token.has_value()) << r.error;
    if (!r.token) {
        return -1s;
    }
    EXPECT_TRUE(r.token->expiresIn.has_value()) << json;
    return r.token->expiresIn.value_or(-1s);
}

bool hasExpiry(const std::string& json) {
    const TokenResult r = mr::http::parseTokenResponse(200, json);
    EXPECT_TRUE(r.token.has_value()) << r.error;
    return r.token && r.token->expiresIn.has_value();
}

constexpr std::string_view kNoToken = "Token request failed: the response has no access_token";

} // namespace

TEST(Pkce, VerifierShapeAndChallenge) {
    const std::string a = mr::http::pkceVerifier();
    const std::string b = mr::http::pkceVerifier();
    ASSERT_EQ(a.size(), 64U);
    EXPECT_EQ(
        a.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~"),
        std::string::npos);
    EXPECT_NE(a, b);
    EXPECT_EQ(mr::http::pkceChallenge("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"),
              "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
}

TEST(Pkce, StateIsBase64UrlOf16Bytes) {
    const std::string s = mr::http::oauthState();
    EXPECT_EQ(s.size(), 22U);
    EXPECT_EQ(
        s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"),
        std::string::npos);
    EXPECT_NE(s, mr::http::oauthState());
}

TEST(OAuth2, AuthorizationUrlKeepsQueryAndEncodes) {
    OAuth2Settings s;
    s.authUrl = "https://id.example.com/authorize?audience=api";
    s.clientId = "my app";
    s.scope = "openid https://graph.microsoft.com/.default";
    const std::string url =
        mr::http::authorizationUrl(s, "http://127.0.0.1:8765/callback", "st-1", "chal_lenge");
    EXPECT_TRUE(url.starts_with(
        "https://id.example.com/authorize?audience=api&response_type=code&client_id="))
        << url;
    EXPECT_NE(url.find("client_id=my%20app"), std::string::npos) << url;
    EXPECT_NE(url.find("scope=openid%20https%3A%2F%2Fgraph.microsoft.com%2F.default"),
              std::string::npos)
        << url;
    EXPECT_NE(url.find("code_challenge_method=S256"), std::string::npos) << url;
    EXPECT_NE(url.find("&code_challenge=chal_lenge"), std::string::npos) << url;
    EXPECT_NE(url.find("state=st-1"), std::string::npos) << url;
    EXPECT_NE(url.find("redirect_uri=http%3A%2F%2F127.0.0.1%3A8765%2Fcallback"), std::string::npos)
        << url;

    s.scope.clear();
    s.authUrl = "https://id.example.com/authorize";
    const std::string bare = mr::http::authorizationUrl(s, "http://127.0.0.1:1/cb", "x", "y");
    EXPECT_TRUE(bare.starts_with("https://id.example.com/authorize?response_type=code&")) << bare;
    EXPECT_EQ(bare.find("scope="), std::string::npos) << bare;
}

TEST(OAuth2, TokenRequestFormEncoding) {
    TokenServer server;
    TokenRequest r;
    r.settings = settings(server.url());
    r.settings.clientAuth = OAuth2ClientAuth::Body;
    r.settings.scope = "a b:c";
    const TokenResult result = run(r);
    ASSERT_TRUE(result.token.has_value()) << result.error;
    EXPECT_EQ(result.token->accessToken, "tok");
    EXPECT_TRUE(result.error.empty());
    const Seen seen = server.seen();
    EXPECT_EQ(seen.method, "POST");
    EXPECT_EQ(seen.contentType, "application/x-www-form-urlencoded");
    EXPECT_EQ(seen.accept, "application/json");
    EXPECT_FALSE(seen.hasAuthorization);
    EXPECT_FALSE(seen.hasCookie);
    const auto f = fields(seen.body);
    EXPECT_EQ(f.at("grant_type"), "client_credentials");
    EXPECT_EQ(f.at("scope"), "a%20b%3Ac");
    EXPECT_EQ(f.at("client_id"), "client");
    EXPECT_EQ(f.at("client_secret"), "secret");
}

TEST(OAuth2, BasicClientAuthEncodesColon) {
    TokenServer server;
    TokenRequest r;
    r.settings = settings(server.url());
    r.settings.clientId = "my:app";
    r.settings.clientSecret = "p%ss";
    ASSERT_TRUE(run(r).token.has_value());
    const Seen seen = server.seen();
    EXPECT_EQ(seen.authorization, "Basic " + mr::core::base64Encode("my%3Aapp:p%25ss"));
    const auto f = fields(seen.body);
    EXPECT_EQ(f.count("client_secret"), 0U);
    EXPECT_EQ(f.count("client_id"), 0U);
    EXPECT_EQ(f.count("scope"), 0U);
}

TEST(OAuth2, PublicClientSendsIdInBody) {
    TokenServer server;
    TokenRequest r;
    r.settings = settings(server.url());
    r.settings.clientSecret.clear();
    ASSERT_TRUE(run(r).token.has_value());
    const Seen seen = server.seen();
    EXPECT_FALSE(seen.hasAuthorization);
    const auto f = fields(seen.body);
    EXPECT_EQ(f.at("client_id"), "client");
    EXPECT_EQ(f.count("client_secret"), 0U);
}

TEST(OAuth2, AuthorizationCodeExchange) {
    TokenServer server;
    TokenRequest r;
    r.grant = TokenGrant::AuthorizationCode;
    r.settings = settings(server.url());
    r.code = "c/d+e";
    r.redirectUri = "http://127.0.0.1:8765/callback";
    r.codeVerifier = "verifier-1";
    ASSERT_TRUE(run(r).token.has_value());
    const auto f = fields(server.seen().body);
    EXPECT_EQ(f.at("grant_type"), "authorization_code");
    EXPECT_EQ(f.at("code"), "c%2Fd%2Be");
    EXPECT_EQ(f.at("redirect_uri"), "http%3A%2F%2F127.0.0.1%3A8765%2Fcallback");
    EXPECT_EQ(f.at("code_verifier"), "verifier-1");
}

TEST(OAuth2, RefreshRequest) {
    TokenServer server(R"({"access_token":"new","expires_in":60,"scope":"s"})");
    TokenRequest r;
    r.grant = TokenGrant::RefreshToken;
    r.settings = settings(server.url());
    r.settings.scope = "s";
    r.refreshToken = "old-refresh";
    const TokenResult result = run(r);
    ASSERT_TRUE(result.token.has_value()) << result.error;
    EXPECT_EQ(result.token->accessToken, "new");
    EXPECT_TRUE(result.token->refreshToken.empty());
    EXPECT_EQ(result.token->scope, "s");
    EXPECT_EQ(result.token->expiresIn, 60s);
    const auto f = fields(server.seen().body);
    EXPECT_EQ(f.at("grant_type"), "refresh_token");
    EXPECT_EQ(f.at("refresh_token"), "old-refresh");
    EXPECT_EQ(f.at("scope"), "s");

    const TokenResult withRefresh =
        mr::http::parseTokenResponse(200, R"({"access_token":"a","refresh_token":"r2"})");
    ASSERT_TRUE(withRefresh.token.has_value());
    EXPECT_EQ(withRefresh.token->refreshToken, "r2");
}

TEST(OAuth2, ExpiresInVariants) {
    EXPECT_EQ(expiresIn(R"({"access_token":"a","expires_in":3600})"), 3600s);
    EXPECT_EQ(expiresIn(R"({"access_token":"a","expires_in":"3600"})"), 3600s);
    EXPECT_EQ(expiresIn(R"({"access_token":"a","expires_in":3600.0})"), 3600s);
    EXPECT_EQ(expiresIn(R"({"access_token":"a","expires_in":0})"), 0s);
    EXPECT_EQ(expiresIn(R"({"access_token":"a","expires_in":-5})"), 0s);
    EXPECT_EQ(expiresIn(R"({"access_token":"a","expires_in":1e12})"), 315360000s);
    EXPECT_EQ(expiresIn(R"({"access_token":"a","expires_in":"99999999999999999999999"})"),
              315360000s);
    EXPECT_EQ(expiresIn(R"({"access_token":"a","expires_in":18446744073709551615})"), 315360000s);
    EXPECT_FALSE(hasExpiry(R"({"access_token":"a"})"));
    EXPECT_FALSE(hasExpiry(R"({"access_token":"a","expires_in":"abc"})"));
    EXPECT_FALSE(hasExpiry(R"({"access_token":"a","expires_in":"36.5"})"));
    EXPECT_FALSE(hasExpiry(R"({"access_token":"a","expires_in":""})"));
    EXPECT_FALSE(hasExpiry(R"({"access_token":"a","expires_in":null})"));
    EXPECT_FALSE(hasExpiry(R"({"access_token":"a","expires_in":true})"));
}

TEST(OAuth2, TokenErrors) {
    const std::string longDescription(250, 'x');
    const TokenResult described = mr::http::parseTokenResponse(
        400, R"({"error":"invalid_client","error_description":")" + longDescription + "\"}");
    EXPECT_FALSE(described.token.has_value());
    EXPECT_EQ(described.error, "Token request failed: invalid_client: " + std::string(200, 'x'));
    EXPECT_EQ(mr::http::parseTokenResponse(400, R"({"error":"invalid_grant"})").error,
              "Token request failed: invalid_grant");
    // An error member wins even with 200.
    EXPECT_EQ(mr::http::parseTokenResponse(
                  200, R"({"error":"e","error_description":"d","access_token":"a"})")
                  .error,
              "Token request failed: e: d");
    // An empty or non-string error member is no error member.
    EXPECT_EQ(mr::http::parseTokenResponse(400, R"({"error":""})").error,
              "Token request failed: HTTP 400");
    EXPECT_EQ(mr::http::parseTokenResponse(400, R"({"error":5})").error,
              "Token request failed: HTTP 400");
    EXPECT_EQ(mr::http::parseTokenResponse(500, "<html>oops</html>").error,
              "Token request failed: HTTP 500");
    EXPECT_EQ(mr::http::parseTokenResponse(401, "").error, "Token request failed: HTTP 401");
    EXPECT_EQ(mr::http::parseTokenResponse(200, "{}").error, kNoToken);
    EXPECT_EQ(mr::http::parseTokenResponse(200, "not json").error, kNoToken);
    // A hostile token endpoint's deeply nested JSON is not parsed (no stack overflow).
    const std::string deep = std::string(100000, '[') + std::string(100000, ']');
    EXPECT_EQ(mr::http::parseTokenResponse(200, deep).error, kNoToken);
    EXPECT_EQ(mr::http::parseTokenResponse(400, deep).error, "Token request failed: HTTP 400");
    std::string deepObject;
    for (int i = 0; i < 100000; ++i) {
        deepObject += R"({"error":)";
    }
    deepObject += "1" + std::string(100000, '}');
    EXPECT_EQ(mr::http::parseTokenResponse(400, deepObject).error,
              "Token request failed: HTTP 400");
    EXPECT_EQ(mr::http::parseTokenResponse(200, "[1]").error, kNoToken);
    EXPECT_EQ(mr::http::parseTokenResponse(200, R"({"access_token":""})").error, kNoToken);
    EXPECT_EQ(mr::http::parseTokenResponse(200, R"({"access_token":5})").error, kNoToken);
    EXPECT_FALSE(mr::http::parseTokenResponse(200, "{}").token.has_value());
    // Deep nesting neither crashes nor counts as a token.
    EXPECT_EQ(mr::http::parseTokenResponse(200, std::string(500000, '[')).error, kNoToken);
    EXPECT_EQ(mr::http::parseTokenResponse(200, std::string(200000, '[') + std::string(200000, ']'))
                  .error,
              kNoToken);

    // A body over the cap.
    {
        const std::string big = R"({"access_token":"a","pad":")" +
                                std::string(mr::http::kMaxTokenResponseBytes, 'p') + "\"}";
        TokenServer server(big);
        TokenRequest r;
        r.settings = settings(server.url());
        const TokenResult result = run(r);
        EXPECT_FALSE(result.token.has_value());
        EXPECT_EQ(result.error, kNoToken);
    }
    // A body of exactly the cap is read.
    {
        const std::string head = R"({"access_token":"a","pad":")";
        const std::string exact =
            head + std::string(mr::http::kMaxTokenResponseBytes - head.size() - 2, 'p') + "\"}";
        ASSERT_EQ(exact.size(), mr::http::kMaxTokenResponseBytes);
        TokenServer server(exact);
        TokenRequest r;
        r.settings = settings(server.url());
        const TokenResult result = run(r);
        EXPECT_TRUE(result.token.has_value()) << result.error;
    }
}

TEST(OAuth2, TokenTransportErrors) {
    TestServer server;
    server.server().Post("/slow", [&server](const httplib::Request&, httplib::Response& res) {
        server.sleepInterruptibly(2000ms);
        res.set_content(R"({"access_token":"a"})", "application/json");
    });
    TokenRequest r;
    r.settings = settings(server.url("/slow"));

    SendOptions quick;
    quick.timeout = 200ms;
    const TokenResult timedOut = mr::http::requestToken(r, quick, CancelToken{});
    EXPECT_FALSE(timedOut.token.has_value());
    EXPECT_TRUE(timedOut.error.starts_with("Request to 127.0.0.1:" + std::to_string(server.port()) +
                                           " timed out"))
        << timedOut.error;

    CancelToken cancelled;
    cancelled.cancel();
    const TokenResult c = mr::http::requestToken(r, SendOptions{}, cancelled);
    EXPECT_FALSE(c.token.has_value());
    mr::core::Request same;
    same.method = "POST";
    same.url = r.settings.tokenUrl;
    const auto direct = mr::http::send(same, SendOptions{}, cancelled);
    ASSERT_EQ(direct.error, mr::http::ErrorKind::Cancelled);
    EXPECT_EQ(c.error, direct.message);
    EXPECT_FALSE(c.error.empty());
}
