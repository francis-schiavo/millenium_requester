/// @file
/// Empties typed credentials, for history and for a shared copy of a collection.
#pragma once

#include <mr/core/collection.h>
#include <mr/core/model.h>
#include <string>

namespace mr::storage {

/// Empties the typed credentials of `r`: the auth password, token, API key value, OAuth 2.0
/// client secret and client key passphrase, and the value of an `Authorization`,
/// `Proxy-Authorization` or `Cookie` header (names compared ASCII case-insensitively). A value
/// that consists only of `{{placeholders}}` is kept (an `Authorization` value may also start
/// with a scheme word: `Bearer {{token}}`; a `Cookie` value may hold `name=` before each
/// placeholder). Nothing else changes.
void redactRequestCredentials(core::Request& r);

/// Empties typed credentials everywhere in `c`: the collection's auth and its defaults' client
/// key passphrase, every folder's auth and defaults' passphrase, and every request
/// (`redactRequestCredentials`); also the password in the userinfo of every request URL and
/// proxy URL (`https://user:password@host` becomes `https://user@host`) unless it is only
/// `{{placeholders}}`. Usernames, client IDs, variables and scripts are kept. (History keeps URLs
/// as typed; only `redactRequestCredentials` applies there.)
void redactCollectionCredentials(core::Collection& c);

/// Empties the password in the userinfo of `url` (`scheme://user:password@host` becomes
/// `scheme://user@host`) unless it consists only of `{{placeholders}}`; a URL without a scheme
/// (such as `{{base_url}}/x`) is left alone. What `redactCollectionCredentials` does to URLs.
void redactUrlPassword(std::string& url);

} // namespace mr::storage
