#include "mr/core/collection.h"
#include "mr/core/model.h"

#include <chrono>
#include <mr/core/oauth2.h>
#include <string>

namespace mr::core {

bool isTokenValid(const OAuth2Token& token, std::chrono::system_clock::time_point now) {
    return !token.expiresAt || *token.expiresAt - now > kTokenExpiryMargin;
}

bool tokenMatches(const OAuth2Token& token, const OAuth2Settings& resolved) {
    if (token.grant != resolved.grant || token.tokenUrl != resolved.tokenUrl ||
        token.clientId != resolved.clientId || token.scope != resolved.scope) {
        return false;
    }
    return resolved.grant != OAuth2Grant::AuthorizationCode || token.authUrl == resolved.authUrl;
}

std::string ownerKey(const ItemPath& path) {
    std::string key;
    for (const std::string& slug : path) {
        if (!key.empty()) {
            key += '/';
        }
        key += slug;
    }
    return key;
}

} // namespace mr::core
