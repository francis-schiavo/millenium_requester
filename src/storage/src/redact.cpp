#include "mr/storage/redact.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <mr/core/collection.h>
#include <mr/core/model.h>
#include <mr/core/variables.h>
#include <string>
#include <string_view>

namespace mr::storage {
namespace {

constexpr char kMark = '\x01'; // stands for one well-formed placeholder

/// `value` with every well-formed placeholder (the grammar of variable resolution) replaced by
/// `kMark`; empty (and `false`) when `value` already holds `kMark`.
bool maskPlaceholders(std::string_view value, std::string& masked) {
    masked.clear();
    if (value.find(kMark) != std::string_view::npos) {
        return false;
    }
    std::size_t at = 0;
    for (const core::Placeholder& p : core::findPlaceholders(value)) {
        masked.append(value.substr(at, p.begin - at));
        masked.push_back(kMark);
        at = p.end;
    }
    masked.append(value.substr(at));
    return true;
}

bool blank(std::string_view text) {
    return std::ranges::all_of(text, [](char c) { return c == ' ' || c == '\t' || c == kMark; });
}

std::string lowered(std::string text) {
    std::ranges::transform(text, text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

/// A `Cookie` header value that is `name={{placeholder}}` pairs and bare placeholders only.
bool cookieOfPlaceholders(std::string_view masked) {
    std::size_t pos = 0;
    while (pos <= masked.size()) {
        std::size_t end = masked.find(';', pos);
        if (end == std::string_view::npos) {
            end = masked.size();
        }
        std::string_view part = masked.substr(pos, end - pos);
        pos = end + 1;
        if (const auto eq = part.find('='); eq != std::string_view::npos) {
            const std::string_view name = part.substr(0, eq);
            const bool nameOk = std::ranges::all_of(name, [](char c) {
                return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-' ||
                       c == '.' || c == ' ' || c == kMark;
            });
            if (!nameOk || !blank(part.substr(eq + 1))) {
                return false;
            }
        } else if (!blank(part)) {
            return false;
        }
    }
    return true;
}

enum class Shape : std::uint8_t { Plain, Authorization, Cookie };

/// True for a credential that may stay in history: empty, or made of `{{placeholders}}` and
/// nothing typed around them. An `Authorization` value may also start with a scheme word
/// (`Bearer {{token}}`); a `Cookie` value may hold `name=` before each placeholder.
bool onlyPlaceholders(std::string_view value, Shape shape) {
    std::string masked;
    if (!maskPlaceholders(value, masked)) {
        return false;
    }
    switch (shape) {
    case Shape::Plain:
        return blank(masked);
    case Shape::Cookie:
        return cookieOfPlaceholders(masked);
    case Shape::Authorization:
        break;
    }
    if (blank(masked)) {
        return true;
    }
    const std::size_t start = masked.find_first_not_of(" \t");
    const std::size_t end = std::min(masked.find_first_of(" \t", start), masked.size());
    const std::string scheme = lowered(masked.substr(start, end - start));
    return (scheme == "bearer" || scheme == "basic" || scheme == "digest" || scheme == "token") &&
           blank(std::string_view(masked).substr(end));
}

bool namedLike(std::string name, std::initializer_list<std::string_view> wanted) {
    std::ranges::transform(name, name.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::ranges::find(wanted, name) != wanted.end();
}

void redact(std::string& value, Shape shape = Shape::Plain) {
    if (!onlyPlaceholders(value, shape)) {
        value.clear();
    }
}

void redactAuth(core::Auth& auth) {
    redact(auth.password);
    redact(auth.token);
    redact(auth.keyValue);
    redact(auth.oauth2.clientSecret);
}

void redactOptions(core::Options& options) {
    if (options.clientKeyPassphrase) {
        redact(*options.clientKeyPassphrase);
    }
}

/// Empties the password in the userinfo of `url` (`scheme://user:password@host`), with its
/// `:`, unless it consists only of `{{placeholders}}`. A URL without a scheme (such as
/// `{{base_url}}/x`) is left alone.
void redactUrlPassword(std::string& url) {
    const std::size_t scheme = url.find("://");
    if (scheme == std::string::npos || scheme == 0 ||
        !std::all_of(url.begin(), url.begin() + static_cast<std::ptrdiff_t>(scheme), [](char c) {
            return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '+' || c == '-' ||
                   c == '.';
        })) {
        return;
    }
    const std::size_t start = scheme + 3;
    const std::size_t end = std::min(url.find_first_of("/?#", start), url.size());
    const std::size_t at = url.rfind('@', end);
    if (at == std::string::npos || at < start || at >= end) {
        return;
    }
    const std::size_t colon = url.find(':', start);
    if (colon == std::string::npos || colon > at) {
        return;
    }
    if (onlyPlaceholders(std::string_view(url).substr(colon + 1, at - colon - 1), Shape::Plain)) {
        return;
    }
    url.erase(colon, at - colon);
}

void redactUrls(core::Options& options) {
    if (options.proxyUrl) {
        redactUrlPassword(*options.proxyUrl);
    }
}

void redactFolder(core::Folder& folder) {
    redactAuth(folder.auth);
    redactOptions(folder.defaults);
    redactUrls(folder.defaults);
    for (core::RequestItem& item : folder.requests) {
        redactRequestCredentials(item.request);
        redactUrlPassword(item.request.url);
        redactUrls(item.request.options);
    }
    for (core::Folder& sub : folder.folders) {
        redactFolder(sub);
    }
}

} // namespace

void redactRequestCredentials(core::Request& r) {
    redactAuth(r.auth);
    redactOptions(r.options);
    for (core::Header& h : r.headers) {
        if (namedLike(h.name, {"authorization", "proxy-authorization"})) {
            redact(h.value, Shape::Authorization);
        } else if (namedLike(h.name, {"cookie"})) {
            redact(h.value, Shape::Cookie);
        }
    }
}

void redactCollectionCredentials(core::Collection& c) {
    redactAuth(c.auth);
    redactOptions(c.defaults);
    redactUrls(c.defaults);
    redactFolder(c.root);
}

} // namespace mr::storage
