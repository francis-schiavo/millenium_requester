#include "import_internal.h"

#include <mr/core/model.h>
#include <string>
#include <string_view>
#include <utility>

namespace mr::openapi::detail {

namespace {

core::Auth none() {
    core::Auth auth;
    auth.kind = core::AuthKind::None;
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
