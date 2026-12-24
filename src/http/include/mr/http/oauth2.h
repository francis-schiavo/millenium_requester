#pragma once

/// @file
/// The OAuth 2.0 protocol: PKCE, the authorization URL, token requests and token responses.

#include "mr/core/model.h"
#include "mr/http/client.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace mr::http {

/// A new PKCE code verifier (RFC 7636): 64 characters from `A-Za-z0-9-._~`, each from
/// `std::random_device`.
std::string pkceVerifier();

/// The S256 PKCE challenge of @p verifier: base64url(SHA-256(verifier)) without padding.
std::string pkceChallenge(std::string_view verifier);

/// A new `state` value: 16 random bytes as base64url without padding.
std::string oauthState();

/// The URL the browser opens to log in: @p resolved's `authUrl` with `response_type=code`,
/// `client_id`, `redirect_uri`, `scope` (only when set), `state`, `code_challenge` and
/// `code_challenge_method=S256` appended (after `&` when the auth URL already has a query), each
/// value percent-encoded. A fragment of the auth URL is dropped.
/// @param resolved settings with variables already resolved
/// @param redirectUri the callback URL the listener answers on
/// @param state the value of `oauthState()` the reply must carry
/// @param challenge the value of `pkceChallenge()`
std::string authorizationUrl(const core::OAuth2Settings& resolved, std::string_view redirectUri,
                             std::string_view state, std::string_view challenge);

/// The grant a token request uses.
enum class TokenGrant : std::uint8_t { ClientCredentials, AuthorizationCode, RefreshToken };

/// What to send to the token endpoint. `settings` holds resolved values (no `{{variables}}`).
struct TokenRequest {
    /// The grant type sent as `grant_type`.
    TokenGrant grant = TokenGrant::ClientCredentials;
    /// Token URL, client ID and secret, scope and client authentication.
    core::OAuth2Settings settings;
    /// The authorization code (AuthorizationCode only).
    std::string code;
    /// The redirect URI used in the authorization request (AuthorizationCode only).
    std::string redirectUri;
    /// The PKCE verifier (AuthorizationCode only).
    std::string codeVerifier;
    /// The refresh token (RefreshToken only).
    std::string refreshToken;
};

/// A successful token response.
struct TokenResponse {
    /// `access_token`; never empty.
    std::string accessToken;
    /// `refresh_token`; empty when the response has none (a refresh then keeps the old one).
    std::string refreshToken;
    /// `scope`; empty when the response has none.
    std::string scope;
    /// `expires_in`, clamped to 0 s – 10 years; nullopt when missing or not a number.
    std::optional<std::chrono::seconds> expiresIn;
};

/// Outcome of a token request: exactly one of `token` and `error` is set.
struct TokenResult {
    /// The token, on success.
    std::optional<TokenResponse> token;
    /// The message, on failure; empty on success.
    std::string error;
};

/// Largest token response read, in bytes (1 MB). A longer one is treated as having no token.
inline constexpr std::size_t kMaxTokenResponseBytes = std::size_t{1000} * 1000;

/// Largest `expires_in` kept, in seconds (10 years).
inline constexpr std::chrono::seconds kMaxExpiresIn{315360000};

/// Characters of `error_description` kept in a message.
inline constexpr std::size_t kMaxErrorDescriptionChars = 200;

/// Sends @p request to the token endpoint and blocks until it answers, fails or is cancelled.
///
/// `POST settings.tokenUrl` with an `application/x-www-form-urlencoded` body and
/// `Accept: application/json`. Client authentication per `settings.clientAuth`: `basic` sends
/// `Authorization: Basic base64(urlencode(id):urlencode(secret))` (RFC 6749 §2.3.1), `body` sends
/// `client_id` and `client_secret`; an empty secret (public client) always sends `client_id` in
/// the body and no Basic header. No cookies are sent or kept. A transport failure (cancel
/// included) returns `http::send`'s message unchanged. The response body is never logged and is in
/// the result only as the parsed token. Thread-safe.
/// @param request what to send
/// @param options transport options (proxy, TLS, timeout); the body cap and cookies are replaced
/// @param cancel checked during the transfer
TokenResult requestToken(const TokenRequest& request, SendOptions options,
                         const CancelToken& cancel);

/// Parses a token endpoint's answer. A non-2xx status or an `error` member gives
/// `Token request failed: <error>: <error_description>` (description cut to 200 characters; no
/// `: <error_description>` when it is missing), else `Token request failed: HTTP <status>`; a body
/// that is not a JSON object or has no non-empty string `access_token` gives
/// `Token request failed: the response has no access_token`. `expires_in` may be a number or a
/// string of digits; `<= 0` gives 0 s.
/// @param status HTTP status code
/// @param body the response body
TokenResult parseTokenResponse(int status, std::string_view body);

} // namespace mr::http
