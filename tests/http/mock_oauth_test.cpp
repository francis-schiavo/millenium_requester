#include "mock_routes.h"
#include "mock_test_helpers.h"
#include "mr/core/digest.h"
#include "mr/core/model.h"
#include "mr/http/callback_listener.h"
#include "mr/http/oauth2.h"

#include <chrono>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace {

using namespace std::chrono_literals;
using mock_test::bodyJson;
using mock_test::header;
using mock_test::req;
using mock_test::Running;
using mock_test::sendTo;
using mr::core::OAuth2ClientAuth;
using mr::core::OAuth2Settings;
using mr::http::CancelToken;
using mr::http::TokenGrant;
using mr::http::TokenRequest;
using mr::http::TokenResult;
using mr::http::detail::MockAuthCode;
using mr::http::detail::MockResponse;
using mr::http::detail::MockState;
using nlohmann::json;

constexpr std::string_view kRedirect = "http://127.0.0.1:53682/callback";

OAuth2Settings settingsFor(const Running& mock, OAuth2ClientAuth clientAuth) {
    OAuth2Settings s;
    s.authUrl = mock.url("/oauth/authorize");
    s.tokenUrl = mock.url("/oauth/token");
    s.clientId = "mock-client";
    s.clientSecret = "mock-secret";
    s.clientAuth = clientAuth;
    return s;
}

TokenResult token(const TokenRequest& request) {
    return mr::http::requestToken(request, mock_test::sendOptions(), CancelToken{});
}

std::string basic(std::string_view credentials) {
    return "Basic " + mr::core::base64Encode(credentials);
}

/// `POST /oauth/token` with a form body and Basic `mock-client:mock-secret`.
MockResponse tokenCall(MockState& state, const std::string& form,
                       const std::string& authorization = basic("mock-client:mock-secret")) {
    auto r =
        req("POST", "/oauth/token", form, {{"Content-Type", "application/x-www-form-urlencoded"}});
    if (!authorization.empty()) {
        r.headers.emplace_back("Authorization", authorization);
    }
    return mr::http::detail::route(r, state);
}

/// The authorization code the mock issues for @p challenge (asserts it redirects).
std::string codeFor(MockState& state, const std::string& challenge,
                    std::string_view redirect = kRedirect) {
    OAuth2Settings s;
    s.authUrl = "/oauth/authorize";
    s.clientId = "mock-client";
    const auto url = mr::http::authorizationUrl(s, redirect, "st", challenge);
    const auto res = mr::http::detail::route(req("GET", url), state);
    EXPECT_EQ(res.status, 302) << res.body;
    std::string message;
    const auto code =
        mr::http::codeFromRedirectUrl(header(res, "Location").value_or(""), "st", message);
    EXPECT_TRUE(code.has_value()) << message;
    return code.value_or("");
}

/// The form of an authorization code exchange for `kRedirect`.
std::string exchangeForm(const std::string& code, const std::string& verifier) {
    return "grant_type=authorization_code&code=" + code +
           "&redirect_uri=http%3A%2F%2F127.0.0.1%3A53682%2Fcallback&code_verifier=" + verifier;
}

} // namespace

TEST(MockOAuth, ClientCredentialsBasicAndBody) {
    Running mock;
    for (const auto clientAuth : {OAuth2ClientAuth::Basic, OAuth2ClientAuth::Body}) {
        TokenRequest request;
        request.grant = TokenGrant::ClientCredentials;
        request.settings = settingsFor(mock, clientAuth);
        const auto ok = token(request);
        ASSERT_TRUE(ok.token.has_value()) << ok.error;
        EXPECT_FALSE(ok.token->accessToken.empty());
        EXPECT_TRUE(ok.token->refreshToken.empty());
        EXPECT_EQ(ok.token->expiresIn, std::chrono::seconds(3600));

        request.settings.clientSecret = "wrong";
        const auto wrong = token(request);
        EXPECT_FALSE(wrong.token.has_value());
        EXPECT_EQ(wrong.error, "Token request failed: invalid_client: The mock server's client is "
                               "mock-client with the secret mock-secret");
    }

    // The raw shape: no refresh token for client credentials, scope echoed, never cached.
    MockState state;
    const auto res = tokenCall(state, "grant_type=client_credentials&scope=read+write");
    ASSERT_EQ(res.status, 200) << res.body;
    EXPECT_EQ(header(res, "Content-Type"), "application/json");
    EXPECT_EQ(header(res, "Cache-Control"), "no-store");
    const auto j = bodyJson(res);
    EXPECT_TRUE(j["access_token"].is_string());
    EXPECT_EQ(j["token_type"], "Bearer");
    EXPECT_EQ(j["expires_in"], 3600);
    EXPECT_EQ(j["scope"], "read write");
    EXPECT_FALSE(j.contains("refresh_token"));
    EXPECT_NE(bodyJson(tokenCall(state, "grant_type=client_credentials"))["access_token"],
              j["access_token"]);
    EXPECT_FALSE(bodyJson(tokenCall(state, "grant_type=client_credentials")).contains("scope"));

    // Body authentication, and a Basic header whose values are form-url-encoded.
    EXPECT_EQ(tokenCall(state,
                        "grant_type=client_credentials&client_id=mock-client&client_secret=mock-"
                        "secret",
                        "")
                  .status,
              200);
    EXPECT_EQ(tokenCall(state, "grant_type=client_credentials", basic("mock%2Dclient:mock-secret"))
                  .status,
              200);

    const auto error = [&](const MockResponse& r, int status, std::string_view code) {
        EXPECT_EQ(r.status, status) << r.body;
        EXPECT_EQ(bodyJson(r)["error"], std::string(code)) << r.body;
        EXPECT_TRUE(bodyJson(r)["error_description"].is_string()) << r.body;
    };
    error(tokenCall(state, "grant_type=client_credentials", ""), 401, "invalid_client");
    error(tokenCall(state, "grant_type=client_credentials", basic("other:mock-secret")), 401,
          "invalid_client");
    error(tokenCall(state, "grant_type=client_credentials", "Basic !!!"), 401, "invalid_client");
    EXPECT_EQ(
        header(tokenCall(state, "grant_type=client_credentials", basic("a:b")), "WWW-Authenticate"),
        R"(Basic realm="mock")");
    // Two client authentication methods at once.
    error(tokenCall(state, "grant_type=client_credentials&client_secret=mock-secret"), 400,
          "invalid_request");
    error(tokenCall(state, "grant_type=password&username=a&password=b"), 400,
          "unsupported_grant_type");
    error(tokenCall(state, "scope=x"), 400, "invalid_request");
    error(tokenCall(state, "grant_type=client_credentials&grant_type=client_credentials"), 400,
          "invalid_request");
    error(tokenCall(state, "grant_type=%zz"), 400, "invalid_request");
    auto jsonBody = req("POST", "/oauth/token", R"({"grant_type":"client_credentials"})",
                        {{"Content-Type", "application/json"},
                         {"Authorization", basic("mock-client:mock-secret")}});
    error(mr::http::detail::route(jsonBody, state), 400, "invalid_request");
    auto get = req("GET", "/oauth/token?grant_type=client_credentials", {},
                   {{"Authorization", basic("mock-client:mock-secret")}});
    const auto getRes = mr::http::detail::route(get, state);
    error(getRes, 405, "invalid_request");
    EXPECT_EQ(header(getRes, "Allow"), "POST");
}

TEST(MockOAuth, AuthorizationCodeWithPkce) {
    Running mock;
    const auto settings = settingsFor(mock, OAuth2ClientAuth::Basic);
    const auto verifier = mr::http::pkceVerifier();
    const auto challenge = mr::http::pkceChallenge(verifier);
    const auto state = mr::http::oauthState();

    const auto login = [&](std::string_view redirect) {
        return sendTo(mr::http::authorizationUrl(settings, redirect, state, challenge));
    };
    const auto codeOf = [&](std::string_view redirect = kRedirect) {
        const auto sent = login(redirect);
        EXPECT_TRUE(sent.response.has_value()) << sent.message;
        EXPECT_EQ(sent.response->status, 302);
        std::string location;
        for (const auto& h : sent.response->headers) {
            if (h.name == "Location") {
                location = h.value;
            }
        }
        EXPECT_TRUE(location.starts_with(std::string(redirect) + "?code=")) << location;
        std::string message;
        const auto code = mr::http::codeFromRedirectUrl(location, state, message);
        EXPECT_TRUE(code.has_value()) << message << " " << location;
        return code.value_or("");
    };
    const auto exchange = [&](const std::string& code, const std::string& codeVerifier,
                              std::string_view redirect = kRedirect) {
        TokenRequest request;
        request.grant = TokenGrant::AuthorizationCode;
        request.settings = settings;
        request.code = code;
        request.redirectUri = std::string(redirect);
        request.codeVerifier = codeVerifier;
        return token(request);
    };

    const auto code = codeOf();
    const auto ok = exchange(code, verifier);
    ASSERT_TRUE(ok.token.has_value()) << ok.error;
    EXPECT_FALSE(ok.token->accessToken.empty());
    EXPECT_FALSE(ok.token->refreshToken.empty());
    EXPECT_EQ(ok.token->expiresIn, std::chrono::seconds(3600));

    const auto isInvalidGrant = [](const TokenResult& r) {
        return !r.token && r.error.starts_with("Token request failed: invalid_grant: ");
    };
    // A code is single use.
    EXPECT_TRUE(isInvalidGrant(exchange(code, verifier))) << exchange(code, verifier).error;
    // A wrong verifier spends the code too.
    const auto second = codeOf();
    EXPECT_TRUE(isInvalidGrant(exchange(second, mr::http::pkceVerifier())));
    EXPECT_TRUE(isInvalidGrant(exchange(second, verifier)));
    // Another redirect_uri than the one the code was issued for.
    EXPECT_TRUE(isInvalidGrant(exchange(codeOf(), verifier, "http://127.0.0.1:53682/other")));
    EXPECT_TRUE(isInvalidGrant(exchange("no-such-code", verifier)));
    // localhost and any port are loopback too.
    const auto local = codeOf("http://localhost:9/cb");
    EXPECT_TRUE(exchange(local, verifier, "http://localhost:9/cb").token.has_value());
    // Scheme and host in any case.
    const auto upper = codeOf("HTTP://LOCALHOST:5/cb");
    EXPECT_TRUE(exchange(upper, verifier, "HTTP://LOCALHOST:5/cb").token.has_value());

    // Not a loopback redirect_uri: a 400 page, never a redirect.
    for (const std::string_view bad :
         {"http://example.com/cb", "https://127.0.0.1:53682/cb", "http://127.0.0.1.evil.com:1/cb",
          "http://user@127.0.0.1:1/cb", "http://127.0.0.1:99999/cb", "http://127.0.0.1:1/cb#f",
          "http://127.0.0.1:1\\@evil.com/", "//127.0.0.1:1/cb", "", "javascript:alert(1)",
          "http://[::1]:1/cb", "http://localhost.evil.com:1/cb", "http://127.0.0.1.nip.io/cb",
          "http://127.0.0.1@evil/cb"}) {
        const auto sent = login(bad);
        ASSERT_TRUE(sent.response.has_value()) << sent.message;
        EXPECT_EQ(sent.response->status, 400) << bad;
        for (const auto& h : sent.response->headers) {
            EXPECT_NE(h.name, "Location") << bad;
        }
    }

    // Wrong client or redirect_uri: 400, no redirect.
    MockState direct;
    const auto authorize = [&](const std::string& query) {
        return mr::http::detail::route(req("GET", "/oauth/authorize?" + query), direct);
    };
    const std::string good = "client_id=mock-client&redirect_uri=http%3A%2F%2F127.0.0.1%3A1%2Fcb"
                             "&state=a%20b&code_challenge=" +
                             challenge;
    const auto okDirect = authorize("response_type=code&" + good + "&code_challenge_method=S256");
    ASSERT_EQ(okDirect.status, 302) << okDirect.body;
    const auto location = header(okDirect, "Location").value_or("");
    EXPECT_TRUE(location.starts_with("http://127.0.0.1:1/cb?code=")) << location;
    EXPECT_TRUE(location.ends_with("&state=a%20b")) << location;
    for (const auto& query :
         {std::string("response_type=code&client_id=other&redirect_uri=http%3A%2F%2F127.0.0.1%3A1%"
                      "2Fcb"),
          std::string("response_type=code&client_id=mock-client"),
          std::string("response_type=code&client_id=mock-client&client_id=mock-client&redirect_"
                      "uri=http%3A%2F%2F127.0.0.1%3A1%2Fcb")}) {
        const auto res = authorize(query);
        EXPECT_EQ(res.status, 400) << query;
        EXPECT_FALSE(header(res, "Location").has_value()) << query;
        EXPECT_EQ(bodyJson(res)["error"], "invalid_request") << query;
    }
    // With a valid client and redirect_uri, other errors go back to the redirect_uri.
    const auto backWith = [&](const std::string& query, std::string_view error,
                              std::string_view stateSuffix) {
        const auto res = authorize(query);
        ASSERT_EQ(res.status, 302) << query;
        const auto to = header(res, "Location").value_or("");
        EXPECT_TRUE(to.starts_with("http://127.0.0.1:1/cb?error=" + std::string(error) + "&"))
            << to;
        EXPECT_TRUE(to.ends_with(stateSuffix)) << to;
        EXPECT_EQ(to.find("code="), std::string::npos) << to;
    };
    backWith("response_type=token&" + good + "&code_challenge_method=S256",
             "unsupported_response_type", "&state=a%20b");
    backWith(good + "&code_challenge_method=S256", "invalid_request", "&state=a%20b");
    backWith("response_type=code&state=x&" + good + "&code_challenge_method=S256",
             "invalid_request",
             "error_description=Send%20response_type%20once%2C%20and%20scope%20and%20state%20at%"
             "20most%20once");
    backWith("response_type=code&scope=a&scope=b&" + good + "&code_challenge_method=S256",
             "invalid_request", "&state=a%20b");

    // HEAD checks the request but issues no code: a thousand HEADs drop no code issued by GET.
    const auto kept = codeFor(direct, challenge);
    for (std::size_t i = 0; i < mr::http::detail::kMockMaxCodes; ++i) {
        const auto head =
            mr::http::detail::route(req("HEAD", "/oauth/authorize?response_type=code&" + good +
                                                    "&code_challenge_method=S256"),
                                    direct);
        ASSERT_EQ(head.status, 200);
        ASSERT_FALSE(header(head, "Location").has_value());
        ASSERT_TRUE(head.body.empty());
    }
    EXPECT_EQ(mr::http::detail::route(req("HEAD", "/oauth/authorize?" + good), direct).status, 302);
    EXPECT_EQ(tokenCall(direct, exchangeForm(kept, verifier)).status, 200);

    // A redirect_uri with a query keeps it.
    const auto withQuery = authorize(
        "response_type=code&client_id=mock-client&redirect_uri=http%3A%2F%2Flocalhost%3A5%2Fcb%"
        "3Fx%3D1&code_challenge_method=S256&code_challenge=" +
        challenge);
    EXPECT_TRUE(
        header(withQuery, "Location").value_or("").starts_with("http://localhost:5/cb?x=1&code="));
    // PKCE is required and only S256: the error goes back to the client's redirect_uri.
    for (const auto& pkce :
         {std::string("code_challenge_method=plain&code_challenge=") + challenge,
          std::string("code_challenge_method=S256"), std::string("code_challenge=") + challenge,
          std::string("code_challenge_method=S256&code_challenge=short")}) {
        const auto res = authorize("response_type=code&" +
                                   good.substr(0, good.find("&code_challenge")) + "&" + pkce);
        ASSERT_EQ(res.status, 302) << pkce;
        const auto to = header(res, "Location").value_or("");
        EXPECT_TRUE(to.starts_with("http://127.0.0.1:1/cb?error=invalid_request&")) << to;
        EXPECT_TRUE(to.ends_with("&state=a%20b")) << to;
        EXPECT_EQ(to.find("code="), std::string::npos) << to;
    }
}

TEST(MockOAuth, Refresh) {
    Running mock;
    const auto settings = settingsFor(mock, OAuth2ClientAuth::Body);
    const auto verifier = mr::http::pkceVerifier();

    // Get a refresh token through the code flow (the route directly, then over the wire).
    TokenRequest exchange;
    exchange.grant = TokenGrant::AuthorizationCode;
    exchange.settings = settings;
    const auto login = sendTo(
        mr::http::authorizationUrl(settings, kRedirect, "s", mr::http::pkceChallenge(verifier)));
    ASSERT_TRUE(login.response.has_value()) << login.message;
    std::string location;
    for (const auto& h : login.response->headers) {
        if (h.name == "Location") {
            location = h.value;
        }
    }
    std::string message;
    exchange.code = mr::http::codeFromRedirectUrl(location, "s", message).value_or("");
    exchange.redirectUri = std::string(kRedirect);
    exchange.codeVerifier = verifier;
    const auto first = token(exchange);
    ASSERT_TRUE(first.token.has_value()) << first.error;

    TokenRequest refresh;
    refresh.grant = TokenGrant::RefreshToken;
    refresh.settings = settings;
    refresh.refreshToken = first.token->refreshToken;
    const auto renewed = token(refresh);
    ASSERT_TRUE(renewed.token.has_value()) << renewed.error;
    EXPECT_NE(renewed.token->accessToken, first.token->accessToken);
    EXPECT_FALSE(renewed.token->refreshToken.empty());
    EXPECT_NE(renewed.token->refreshToken, first.token->refreshToken);
    EXPECT_EQ(renewed.token->expiresIn, std::chrono::seconds(3600));

    // A used refresh token is spent (rotation); an unknown one never worked.
    const auto reused = token(refresh);
    EXPECT_TRUE(reused.error.starts_with("Token request failed: invalid_grant: ")) << reused.error;
    refresh.refreshToken = "unknown";
    const auto unknown = token(refresh);
    EXPECT_TRUE(unknown.error.starts_with("Token request failed: invalid_grant: "))
        << unknown.error;
    refresh.refreshToken = renewed.token->refreshToken;
    EXPECT_TRUE(token(refresh).token.has_value());

    MockState state;
    const auto missing = tokenCall(state, "grant_type=refresh_token");
    EXPECT_EQ(missing.status, 400);
    EXPECT_EQ(bodyJson(missing)["error"], "invalid_request");
}

TEST(MockOAuth, CodesExpireAndAreCapped) {
    MockState state;
    const auto verifier = mr::http::pkceVerifier();
    const auto challenge = mr::http::pkceChallenge(verifier);

    // A code older than 10 minutes is refused.
    MockAuthCode old;
    old.code = "old-code";
    old.clientId = "mock-client";
    old.redirectUri = std::string(kRedirect);
    old.challenge = challenge;
    old.issued = std::chrono::steady_clock::now() - 10min - 1s;
    state.addCode(old);
    const auto expired = tokenCall(state, exchangeForm("old-code", verifier));
    EXPECT_EQ(expired.status, 400);
    EXPECT_EQ(bodyJson(expired)["error"], "invalid_grant");
    old.code = "fresh-code";
    old.issued = std::chrono::steady_clock::now() - 9min;
    state.addCode(old);
    EXPECT_EQ(tokenCall(state, exchangeForm("fresh-code", verifier)).status, 200);

    // At most 1,000 codes are kept: the oldest goes first.
    const auto firstCode = codeFor(state, challenge);
    std::string lastCode;
    for (std::size_t i = 0; i < mr::http::detail::kMockMaxCodes; ++i) {
        lastCode = codeFor(state, challenge);
    }
    EXPECT_EQ(bodyJson(tokenCall(state, exchangeForm(firstCode, verifier)))["error"],
              "invalid_grant");
    EXPECT_EQ(tokenCall(state, exchangeForm(lastCode, verifier)).status, 200);

    // A restart forgets every code.
    const auto beforeReset = codeFor(state, challenge);
    state.reset();
    EXPECT_EQ(tokenCall(state, exchangeForm(beforeReset, verifier)).status, 400);
}
