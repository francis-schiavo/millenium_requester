#include "import_internal.h"

#include <mr/core/model.h>
#include <string>
#include <string_view>
#include <utility>

namespace mr::openapi::detail {

namespace {

std::string stringOf(const Json& node, const char* key) {
    const auto it = node.find(key);
    return it != node.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::string lower(std::string s) {
    for (auto& ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return s;
}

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
    const std::string type = stringOf(scheme, "type");
    core::Auth auth;
    if (type == "http") {
        const std::string kind = lower(stringOf(scheme, "scheme"));
        if (kind == "bearer") {
            auth.kind = core::AuthKind::Bearer;
            auth.token = "{{bearerToken}}";
            declareVariable(ctx, "bearerToken", "", true);
            return auth;
        }
        if (kind == "basic") {
            auth.kind = core::AuthKind::Basic;
            auth.username = "{{username}}";
            auth.password = "{{password}}";
            declareVariable(ctx, "username", "", false);
            declareVariable(ctx, "password", "", true);
            return auth;
        }
    } else if (type == "apiKey") {
        const std::string in = stringOf(scheme, "in");
        if (in == "header" || in == "query") {
            auth.kind = core::AuthKind::ApiKey;
            auth.keyName = stringOf(scheme, "name");
            auth.in = in == "query" ? core::ApiKeyIn::Query : core::ApiKeyIn::Header;
            auto it = ctx.apiKeyVariables.find(name);
            if (it == ctx.apiKeyVariables.end()) {
                const std::size_t n = ctx.apiKeyVariables.size() + 1;
                it = ctx.apiKeyVariables
                         .emplace(name, n == 1 ? "apiKey" : "apiKey" + std::to_string(n))
                         .first;
            }
            auth.keyValue = "{{" + it->second + "}}";
            declareVariable(ctx, it->second, "", true);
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
    return fromScheme(ctx, first.begin().key(), where);
}

} // namespace mr::openapi::detail
