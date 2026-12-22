#include "mr/core/cookies.h"

#include <algorithm>
#include <cctype>
#include <string>

namespace mr::core {
namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return out;
}

struct Target {
    std::string scheme;
    std::string host;
    std::string path = "/";
};

/// Splits `scheme://[user@]host[:port]/path?query#frag`; a URL without a scheme counts as http.
Target parseTarget(std::string_view url) {
    Target t;
    t.scheme = "http";
    if (const auto sep = url.find("://"); sep != std::string_view::npos) {
        t.scheme = lower(url.substr(0, sep));
        url.remove_prefix(sep + 3);
    }
    const auto authorityEnd = url.find_first_of("/?#");
    std::string_view authority = url.substr(0, authorityEnd);
    if (authorityEnd != std::string_view::npos && url[authorityEnd] == '/') {
        std::string_view rest = url.substr(authorityEnd);
        rest = rest.substr(0, rest.find_first_of("?#"));
        t.path = std::string(rest);
    }
    if (const auto at = authority.rfind('@'); at != std::string_view::npos) {
        authority.remove_prefix(at + 1);
    }
    if (!authority.empty() && authority.front() == '[') {
        const auto close = authority.find(']');
        authority = authority.substr(0, close == std::string_view::npos ? close : close + 1);
    } else {
        authority = authority.substr(0, authority.find(':'));
    }
    t.host = lower(authority);
    return t;
}

bool domainMatches(const Cookie& c, const std::string& host) {
    std::string domain = lower(c.domain);
    bool subdomains = c.includeSubdomains;
    if (domain.starts_with('.')) {
        domain.erase(0, 1);
        subdomains = true;
    }
    if (domain.empty()) {
        return false;
    }
    if (host == domain) {
        return true;
    }
    return subdomains && host.size() > domain.size() && host.ends_with(domain) &&
           host[host.size() - domain.size() - 1] == '.';
}

bool pathMatches(const std::string& cookiePath, const std::string& requestPath) {
    if (cookiePath.empty() || cookiePath == "/") {
        return true;
    }
    if (!requestPath.starts_with(cookiePath)) {
        return false;
    }
    return requestPath.size() == cookiePath.size() || cookiePath.back() == '/' ||
           requestPath[cookiePath.size()] == '/';
}

} // namespace

std::string cookieHeaderFor(std::string_view url, const std::vector<Cookie>& cookies,
                            std::int64_t now) {
    const Target target = parseTarget(url);
    if (target.host.empty()) {
        return {};
    }
    const bool https = target.scheme == "https";
    std::string header;
    for (const Cookie& c : cookies) {
        const bool expired = c.expires != 0 && c.expires <= now;
        if (expired || (c.secure && !https) || !domainMatches(c, target.host) ||
            !pathMatches(c.path, target.path)) {
            continue;
        }
        if (!header.empty()) {
            header += "; ";
        }
        header += c.name + "=" + c.value;
    }
    return header;
}

} // namespace mr::core
