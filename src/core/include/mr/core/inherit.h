#pragma once

#include <mr/core/collection.h>
#include <mr/core/model.h>
#include <string>
#include <string_view>

namespace mr::core {

/// Standard Base64 (RFC 4648, with padding) of the bytes of `bytes`.
std::string base64Encode(std::string_view bytes);

/// The auth that applies to the request at `requestPath`, computed from the tree as it is now:
/// the request's own auth unless it inherits, then the nearest folder above it whose auth is not
/// Inherit, then the collection's. The result's kind is never Inherit (None when nothing above
/// sets one). A path that names no request still uses the folders along it.
Auth effectiveAuth(const Collection& c, const ItemPath& requestPath);

/// Like `effectiveAuth`, but `own` stands in for the stored request's auth (unsaved edits, or a
/// request that is not in `c` any more); the folders above `requestPath` are still read from `c`.
Auth effectiveAuth(const Collection& c, const ItemPath& requestPath, const Auth& own);

/// The options that apply to the request at `requestPath`: field by field, the request's value,
/// else the nearest folder's default, else the collection's. A field set nowhere stays unset.
Options effectiveOptions(const Collection& c, const ItemPath& requestPath);

/// Like `effectiveOptions`, but `own` stands in for the stored request's options.
Options effectiveOptions(const Collection& c, const ItemPath& requestPath, const Options& own);

/// Adds the credentials of `auth` to `resolved`. Call it after the variables of both the request
/// and `auth` were resolved (`resolveRequest`, `resolveAuth`), so `{{var}}` in a token works:
/// Basic sets `Authorization: Basic base64(user:pass)`, Bearer `Authorization: Bearer <token>`,
/// ApiKey adds a header `<name>: <value>` or appends `name=value` (percent-encoded) to the URL's
/// query, keeping the rest of the URL as typed. An enabled header already in the request with the
/// name that would be added (`Authorization`, or the API key's header name, any letter case) wins:
/// nothing is added. None and Inherit change nothing.
void applyAuth(Request& resolved, const Auth& auth);

} // namespace mr::core
