#include <algorithm>
#include <cctype>
#include <cstddef>
#include <mr/core/inherit.h>
#include <mr/core/oauth2.h>
#include <mr/core/url.h>
#include <vector>

namespace mr::core {
namespace {

/// The folders above the request (or item) at `path`, nearest first, stopping at a missing one.
/// The root folder is not included: its role is played by the collection's own settings.
std::vector<const Folder*> foldersAbove(const Collection& c, const ItemPath& path) {
    std::vector<const Folder*> chain;
    const Folder* current = &c.root;
    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        const Folder* next = nullptr;
        for (const auto& child : current->folders) {
            if (child.slug == path[i]) {
                next = &child;
                break;
            }
        }
        if (next == nullptr) {
            break;
        }
        chain.push_back(next);
        current = next;
    }
    std::ranges::reverse(chain);
    return chain;
}

bool hasEnabledHeader(const Request& r, std::string_view name) {
    return std::ranges::any_of(r.headers, [&](const Header& h) {
        return h.enabled && h.name.size() == name.size() &&
               std::ranges::equal(h.name, name, [](char a, char b) {
                   return std::tolower(static_cast<unsigned char>(a)) ==
                          std::tolower(static_cast<unsigned char>(b));
               });
    });
}

/// `current` if set, else `inherited`.
template <class T> void fillIfUnset(std::optional<T>& current, const std::optional<T>& inherited) {
    if (!current) {
        current = inherited;
    }
}

void fillUnset(Options& into, const Options& from) {
    fillIfUnset(into.followRedirects, from.followRedirects);
    fillIfUnset(into.timeoutMs, from.timeoutMs);
    fillIfUnset(into.verifyTls, from.verifyTls);
    fillIfUnset(into.clientCert, from.clientCert);
    fillIfUnset(into.clientKey, from.clientKey);
    fillIfUnset(into.clientKeyPassphrase, from.clientKeyPassphrase);
    fillIfUnset(into.proxy, from.proxy);
    fillIfUnset(into.proxyUrl, from.proxyUrl);
}

} // namespace

std::string base64Encode(std::string_view bytes) {
    static constexpr std::string_view kAlphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::size_t left = bytes.size() - i;
        const auto b0 = static_cast<unsigned>(static_cast<unsigned char>(bytes[i]));
        const auto b1 =
            left > 1 ? static_cast<unsigned>(static_cast<unsigned char>(bytes[i + 1])) : 0U;
        const auto b2 =
            left > 2 ? static_cast<unsigned>(static_cast<unsigned char>(bytes[i + 2])) : 0U;
        const unsigned triple = (b0 << 16U) | (b1 << 8U) | b2;
        out += kAlphabet[(triple >> 18U) & 0x3FU];
        out += kAlphabet[(triple >> 12U) & 0x3FU];
        out += left > 1 ? kAlphabet[(triple >> 6U) & 0x3FU] : '=';
        out += left > 2 ? kAlphabet[triple & 0x3FU] : '=';
    }
    return out;
}

Auth effectiveAuth(const Collection& c, const ItemPath& requestPath) {
    const RequestItem* item = findRequest(c, requestPath);
    return effectiveAuth(c, requestPath, item != nullptr ? item->request.auth : Auth{});
}

Auth effectiveAuth(const Collection& c, const ItemPath& requestPath, const Auth& own) {
    return effectiveAuthSource(c, requestPath, own).auth;
}

AuthSource effectiveAuthSource(const Collection& c, const ItemPath& requestPath, const Auth& own) {
    if (own.kind != AuthKind::Inherit) {
        return {.auth = own, .owner = ownerKey(requestPath), .ownerLabel = "request"};
    }
    const std::vector<const Folder*> chain = foldersAbove(c, requestPath);
    for (std::size_t i = 0; i < chain.size(); ++i) {
        const Folder* folder = chain[i];
        if (folder->auth.kind != AuthKind::Inherit) {
            // The chain is nearest first and starts below the root, so this folder's path is the
            // first `chain.size() - i` slugs of the request's path.
            const auto depth = static_cast<std::ptrdiff_t>(chain.size() - i);
            const ItemPath folderPath(requestPath.begin(), requestPath.begin() + depth);
            return {.auth = folder->auth,
                    .owner = ownerKey(folderPath),
                    .ownerLabel = "folder \"" + folder->name + '"'};
        }
    }
    return {.auth = c.auth.kind == AuthKind::Inherit ? noAuth() : c.auth,
            .owner = "",
            .ownerLabel = "collection"};
}

Options effectiveOptions(const Collection& c, const ItemPath& requestPath) {
    const RequestItem* item = findRequest(c, requestPath);
    return effectiveOptions(c, requestPath, item != nullptr ? item->request.options : Options{});
}

Options effectiveOptions(const Collection& c, const ItemPath& requestPath, const Options& own) {
    Options merged = own;
    for (const Folder* folder : foldersAbove(c, requestPath)) {
        fillUnset(merged, folder->defaults);
    }
    fillUnset(merged, c.defaults);
    return merged;
}

void applyAuth(Request& resolved, const Auth& auth) {
    switch (auth.kind) {
    case AuthKind::Basic:
        if (!hasEnabledHeader(resolved, "Authorization")) {
            resolved.headers.push_back(
                {"Authorization", "Basic " + base64Encode(auth.username + ':' + auth.password),
                 true});
        }
        break;
    case AuthKind::Bearer:
        if (!hasEnabledHeader(resolved, "Authorization")) {
            resolved.headers.push_back({"Authorization", "Bearer " + auth.token, true});
        }
        break;
    case AuthKind::ApiKey:
        if (auth.keyName.empty()) {
            break;
        }
        if (auth.in == ApiKeyIn::Header) {
            if (!hasEnabledHeader(resolved, auth.keyName)) {
                resolved.headers.push_back({auth.keyName, auth.keyValue, true});
            }
        } else {
            // Append to the URL as typed instead of re-encoding the user's own parameters.
            std::string pair = percentEncode(auth.keyName) + '=' + percentEncode(auth.keyValue);
            const auto hash = resolved.url.find('#');
            const std::string fragment = hash == std::string::npos ? "" : resolved.url.substr(hash);
            std::string base = resolved.url.substr(0, hash);
            const auto query = base.find('?');
            if (query == std::string::npos) {
                base += '?';
            } else if (query + 1 < base.size() && base.back() != '&') {
                base += '&';
            }
            resolved.url = base + pair + fragment;
        }
        break;
    case AuthKind::Inherit:
    case AuthKind::None:
    case AuthKind::OAuth2:
        break;
    }
}

} // namespace mr::core
