#include "ascii.h"
#include "import_internal.h"
#include "mr/openapi/spec.h"

#include <algorithm>
#include <cstddef>
#include <mr/core/model.h>
#include <mr/core/url.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::openapi::detail {

namespace {

core::Auth none() {
    core::Auth auth;
    auth.kind = core::AuthKind::None;
    return auth;
}

/// The part of @p url before the first of @p stops (all of it when none is there).
std::string_view until(std::string_view url, std::string_view stops) {
    return url.substr(0, std::min(url.find_first_of(stops), url.size()));
}

/// RFC 3986 section 5.2.4.
std::string removeDotSegments(std::string_view input) {
    std::vector<std::string_view> out;
    const bool absolute = input.starts_with('/');
    std::size_t pos = absolute ? 1 : 0;
    bool trailing = false;
    while (pos <= input.size()) {
        const std::size_t slash = std::min(input.find('/', pos), input.size());
        const std::string_view segment = input.substr(pos, slash - pos);
        const bool last = slash == input.size();
        trailing = false;
        if (segment == "..") {
            if (!out.empty()) {
                out.pop_back();
            }
            trailing = true;
        } else if (segment == ".") {
            trailing = true;
        } else {
            out.push_back(segment);
        }
        if (last) {
            break;
        }
        pos = slash + 1;
    }
    std::string result = absolute ? "/" : "";
    for (std::size_t i = 0; i < out.size(); ++i) {
        result += out[i];
        if (i + 1 < out.size()) {
            result += '/';
        }
    }
    if (trailing && !result.empty() && result.back() != '/') {
        result += '/';
    }
    return result;
}

/// True when @p url starts with an RFC 3986 scheme and `:`.
bool hasScheme(std::string_view url) {
    const std::size_t colon = url.find(':');
    if (colon == std::string_view::npos || colon == 0 ||
        colon > std::min(url.find_first_of("/?#"), url.size())) {
        return false;
    }
    const auto alpha = [](char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'); };
    return alpha(url[0]) &&
           std::all_of(url.begin() + 1, url.begin() + static_cast<std::ptrdiff_t>(colon),
                       [&](char ch) {
                           return alpha(ch) || (ch >= '0' && ch <= '9') || ch == '+' || ch == '-' ||
                                  ch == '.';
                       });
}

/// The URL member @p key of an OAuth2 flow, resolved against the first server URL when it is
/// relative and that server is absolute; empty (with one warning for the scheme) when it holds
/// `{{` or a line break, and empty (with one warning for the field) when its scheme is not
/// `http` or `https`.
std::string flowUrl(Context& ctx, const Json& flow, const char* key, const std::string& name,
                    std::string_view where) {
    std::string url = stringMember(flow, key);
    if (url.find("{{") != std::string::npos || hasControlChar(url)) {
        if (ctx.warnedSchemes.insert(name).second) {
            ctx.warnings.push_back(
                {std::string(where),
                 "Security scheme \"" + name +
                     R"(" has a URL with "{{" or a line break; set it by hand)"});
        }
        return {};
    }
    const bool isTokenUrl = std::string_view(key) == "tokenUrl";
    if (url.empty()) {
        return url;
    }
    if (!hasScheme(url)) {
        if (!hasScheme(ctx.firstServer)) {
            if (ctx.warnedSchemes.insert(name).second) {
                ctx.warnings.push_back(
                    {std::string(where), "Security scheme \"" + name + "\" has a relative " +
                                             (isTokenUrl ? "Token URL" : "Auth URL") +
                                             " and no absolute server; set it by hand"});
            }
            return url;
        }
        url = resolveReference(ctx.firstServer, url);
    }
    if (!core::isHttpUrl(url)) {
        // Never a file, a share or a protocol handler: the Auth URL opens in the browser.
        if (ctx.warnedSchemes.insert(name + '\n' + key).second) {
            ctx.warnings.push_back(
                {std::string(where), "Security scheme \"" + name + "\" has " +
                                         (isTokenUrl ? "a Token URL" : "an Auth URL") +
                                         " that is not http or https; set it by hand"});
        }
        return {};
    }
    return url;
}

core::Auth fromOAuth2(Context& ctx, const Json& scheme, const std::string& name,
                      std::string_view where) {
    const auto flows = scheme.find("flows");
    if (flows == scheme.end() || !flows->is_object()) {
        return none();
    }
    core::Auth auth;
    auth.kind = core::AuthKind::OAuth2;
    core::OAuth2Settings& o = auth.oauth2;
    if (const auto code = flows->find("authorizationCode");
        code != flows->end() && code->is_object()) {
        o.grant = core::OAuth2Grant::AuthorizationCode;
        o.authUrl = flowUrl(ctx, *code, "authorizationUrl", name, where);
        o.tokenUrl = flowUrl(ctx, *code, "tokenUrl", name, where);
    } else if (const auto cc = flows->find("clientCredentials");
               cc != flows->end() && cc->is_object()) {
        o.grant = core::OAuth2Grant::ClientCredentials;
        o.tokenUrl = flowUrl(ctx, *cc, "tokenUrl", name, where);
    } else {
        return none();
    }
    auto it = ctx.oauthVariables.find(name);
    if (it == ctx.oauthVariables.end()) {
        const std::size_t n = ctx.oauthVariables.size() + 1;
        it = ctx.oauthVariables.emplace(name, n == 1 ? "" : "_" + std::to_string(n)).first;
    }
    o.clientId = "{{client_id" + it->second + "}}";
    declareVariable(ctx, {.name = "client_id" + it->second, .value = "", .secret = false});
    if (o.grant == core::OAuth2Grant::ClientCredentials) {
        o.clientSecret = "{{client_secret" + it->second + "}}";
        declareVariable(ctx, {.name = "client_secret" + it->second, .value = "", .secret = true});
    }
    if (const auto scopes = ctx.oauthScopes.find(name); scopes != ctx.oauthScopes.end()) {
        for (const auto& scope : scopes->second) {
            o.scope += (o.scope.empty() ? "" : " ") + scope;
        }
    }
    return auth;
}

core::Auth fromScheme(Context& ctx, const std::string& name, std::string_view where) {
    const auto found = ctx.schemes.find(name);
    if (found == ctx.schemes.end() || !found->second.node->is_object()) {
        if (ctx.warnedSchemes.insert(name).second) {
            ctx.warnings.push_back(
                {std::string(where), "Security scheme \"" + name + "\" is not defined"});
        }
        return none();
    }
    const Json& scheme = *found->second.node;
    const std::string type = stringMember(scheme, "type");
    core::Auth auth;
    if (type == "http") {
        const std::string kind = lowerAscii(stringMember(scheme, "scheme"));
        if (kind == "bearer") {
            auth.kind = core::AuthKind::Bearer;
            auth.token = "{{bearer_token}}";
            declareVariable(ctx, {.name = "bearer_token", .value = "", .secret = true});
            return auth;
        }
        if (kind == "basic") {
            auth.kind = core::AuthKind::Basic;
            auth.username = "{{username}}";
            auth.password = "{{password}}";
            declareVariable(ctx, {.name = "username", .value = "", .secret = false});
            declareVariable(ctx, {.name = "password", .value = "", .secret = true});
            return auth;
        }
    } else if (type == "oauth2") {
        if (core::Auth oauth = fromOAuth2(ctx, scheme, name, where);
            oauth.kind == core::AuthKind::OAuth2) {
            return oauth;
        }
    } else if (type == "apiKey") {
        const std::string in = stringMember(scheme, "in");
        if (stringMember(scheme, "name").find("{{") != std::string::npos) {
            if (ctx.warnedSchemes.insert(name).second) {
                ctx.warnings.push_back(
                    {std::string(where), bracesSkipped(stringMember(scheme, "name"))});
            }
            return none();
        }
        if ((in == "header" && isHeaderToken(stringMember(scheme, "name"))) || in == "query") {
            auth.kind = core::AuthKind::ApiKey;
            auth.keyName = stringMember(scheme, "name");
            auth.in = in == "query" ? core::ApiKeyIn::Query : core::ApiKeyIn::Header;
            auto it = ctx.apiKeyVariables.find(name);
            if (it == ctx.apiKeyVariables.end()) {
                const std::size_t n = ctx.apiKeyVariables.size() + 1;
                it = ctx.apiKeyVariables
                         .emplace(name, n == 1 ? "api_key" : "api_key_" + std::to_string(n))
                         .first;
            }
            auth.keyValue = "{{" + it->second + "}}";
            declareVariable(ctx, {.name = it->second, .value = "", .secret = true});
            return auth;
        }
    }
    if (ctx.warnedSchemes.insert(name).second) {
        ctx.warnings.push_back(
            {std::string(where), "Security scheme \"" + name + "\" (" + type +
                                     ") is not supported; set the auth by hand"});
    }
    return none();
}

} // namespace

std::string resolveReference(std::string_view base, std::string_view reference) {
    const std::string_view noFragment = until(base, "#");
    const std::size_t schemeEnd = base.find(':') + 1;
    const std::string_view scheme = base.substr(0, schemeEnd);
    std::string_view rest = noFragment.substr(schemeEnd);
    std::string_view authority;
    if (rest.starts_with("//")) {
        authority = until(rest.substr(2), "/?");
        authority = rest.substr(0, authority.size() + 2);
        rest.remove_prefix(authority.size());
    }
    const std::string_view basePath = until(rest, "?");
    const std::string_view baseQuery = rest.substr(basePath.size());

    if (hasScheme(reference)) {
        return std::string(reference);
    }
    if (reference.starts_with("//")) {
        return std::string(scheme) + std::string(reference);
    }
    const std::string_view refPath = until(reference, "?#");
    const std::string_view refTail = reference.substr(refPath.size());
    std::string path;
    std::string tail;
    if (refPath.empty()) {
        path = std::string(basePath);
        tail = refTail.starts_with('?') ? std::string(refTail)
                                        : std::string(baseQuery) + std::string(refTail);
    } else {
        if (refPath.starts_with('/')) {
            path = removeDotSegments(refPath);
        } else if (!authority.empty() && basePath.empty()) {
            path = removeDotSegments("/" + std::string(refPath));
        } else {
            const std::size_t slash = basePath.rfind('/');
            const std::string merged =
                (slash == std::string_view::npos ? std::string()
                                                 : std::string(basePath.substr(0, slash + 1))) +
                std::string(refPath);
            path = removeDotSegments(merged);
        }
        tail = std::string(refTail);
    }
    return std::string(scheme) + std::string(authority) + path + tail;
}

void collectScopes(Context& ctx, const Json& security) {
    if (!security.is_array()) {
        return;
    }
    for (const Json& requirement : security) {
        if (!requirement.is_object()) {
            continue;
        }
        for (const auto& [name, scopes] : requirement.items()) {
            if (!scopes.is_array()) {
                continue;
            }
            auto& known = ctx.oauthScopes[name];
            for (const Json& scope : scopes) {
                if (!scope.is_string()) {
                    continue;
                }
                const auto& text = scope.get_ref<const std::string&>();
                const bool usable = !text.empty() && !hasControlChar(text) &&
                                    text.find_first_of(" \t") == std::string::npos &&
                                    text.find("{{") == std::string::npos;
                if (usable && std::ranges::find(known, text) == known.end()) {
                    known.push_back(text);
                }
            }
        }
    }
}

void indexSecuritySchemes(Context& ctx) {
    const auto fileIt = ctx.spec.files.find(ctx.file);
    if (fileIt == ctx.spec.files.end()) {
        return;
    }
    const Json& root = fileIt->second;
    const auto components = root.find("components");
    if (components == root.end() || !components->is_object()) {
        return;
    }
    const auto schemes = components->find("securitySchemes");
    if (schemes == components->end() || !schemes->is_object()) {
        return;
    }
    for (const auto& [name, node] : schemes->items()) {
        const Resolved r = resolve(ctx.spec, node, ctx.file, ctx.warnings);
        if (r.node != nullptr) {
            ctx.schemes[name] = {.node = r.node, .file = r.file};
        }
    }
}

bool isMappableOAuth2(const Context& ctx, const std::string& name) {
    const auto found = ctx.schemes.find(name);
    if (found == ctx.schemes.end() || !found->second.node->is_object() ||
        stringMember(*found->second.node, "type") != "oauth2") {
        return false;
    }
    const Json& scheme = *found->second.node;
    const auto flows = scheme.find("flows");
    if (flows == scheme.end() || !flows->is_object()) {
        return false;
    }
    const auto has = [&](const char* flow) {
        const auto it = flows->find(flow);
        return it != flows->end() && it->is_object();
    };
    return has("authorizationCode") || has("clientCredentials");
}

core::Auth authFromScheme(Context& ctx, const std::string& name, std::string_view where) {
    return fromScheme(ctx, name, where);
}

core::Auth authFromSecurity(Context& ctx, const Json& security, std::string_view where) {
    if (!security.is_array() || security.empty()) {
        return none();
    }
    const Json& first = security.front();
    if (!first.is_object() || first.empty()) {
        return none();
    }
    if (first.size() > 1) {
        ctx.warnings.push_back(
            {std::string(where), "Security requirement combines several schemes; only \"" +
                                     first.begin().key() + "\" is used"});
    }
    return fromScheme(ctx, first.begin().key(), where);
}

} // namespace mr::openapi::detail
