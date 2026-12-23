#pragma once

#include <chrono>
#include <mr/core/collection.h>
#include <mr/core/inherit.h>
#include <mr/core/model.h>
#include <optional>
#include <string>

namespace mr::core {

/// How long before its expiry a token stops counting as valid, so it does not expire in flight.
inline constexpr std::chrono::seconds kTokenExpiryMargin{30};

/// An OAuth 2.0 token as saved for one owner (collection, folder or request) and environment,
/// with the resolved settings it was fetched with (never the client secret).
struct OAuth2Token {
    /// `ownerKey` of the item whose auth fetched it.
    std::string owner;
    /// The environment that was active when it was fetched (`""` for none).
    std::string environment;
    OAuth2Grant grant = OAuth2Grant::ClientCredentials;
    std::string tokenUrl;
    std::string authUrl;
    std::string clientId;
    std::string scope;
    std::string accessToken;
    std::string refreshToken;
    /// When the access token expires; unset when the server gave no `expires_in`.
    std::optional<std::chrono::system_clock::time_point> expiresAt;
    bool operator==(const OAuth2Token&) const = default;
};

/// True when `token` has no expiry, or expires more than `kTokenExpiryMargin` after `now`.
bool isTokenValid(const OAuth2Token& token, std::chrono::system_clock::time_point now);

/// True when `token` was fetched with the same resolved settings as `resolved`: grant, token URL,
/// client ID and scope, plus the auth URL for Authorization Code. The client secret, callback URL
/// and client authentication do not matter.
bool tokenMatches(const OAuth2Token& token, const OAuth2Settings& resolved);

/// The key a token's owner is saved under: `""` for the collection, else the slugs of `path`
/// joined by `/` (`pets` for a folder, `pets/list` for a request).
std::string ownerKey(const ItemPath& path);

} // namespace mr::core
