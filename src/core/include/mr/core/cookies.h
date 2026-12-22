#pragma once

/// @file
/// Cookies as the app stores and sends them.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mr::core {

/// One cookie, in the fields of a Netscape cookie-jar line.
struct Cookie {
    /// Host the cookie belongs to (as libcurl reports it; a leading dot means sub-domains too).
    std::string domain;
    /// Whether sub-domains of `domain` receive the cookie as well.
    bool includeSubdomains = false;
    /// Path prefix the cookie applies to.
    std::string path = "/";
    /// Only sent over https.
    bool secure = false;
    /// Expiry in seconds since the Unix epoch; 0 means a session cookie.
    std::int64_t expires = 0;
    /// Cookie name.
    std::string name;
    /// Cookie value.
    std::string value;
    /// Set with the HttpOnly attribute (kept so the jar round-trips; the app has no scripts in
    /// pages, so it has no other effect).
    bool httpOnly = false;
    bool operator==(const Cookie&) const = default;
};

/// The `Cookie` header value (`a=1; b=2`) a browser-like client would send to `url` at time `now`
/// (seconds since the epoch): cookies whose domain, path and `secure` flag match and that have
/// not expired, longest path first. A Secure cookie also goes over http to localhost,
/// `*.localhost`, 127.0.0.1 and ::1, as libcurl does. Empty when none match or `url` has no host.
/// Used by Copy as curl; redirects are not followed.
std::string cookieHeaderFor(std::string_view url, const std::vector<Cookie>& cookies,
                            std::int64_t now);

} // namespace mr::core
