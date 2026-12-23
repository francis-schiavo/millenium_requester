#include "import_internal.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <mr/core/collection.h>
#include <mr/openapi/import.h>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace mr::openapi {

namespace detail {

void declareVariable(Context& ctx, const std::string& name, const std::string& value, bool secret) {
    const auto it = ctx.variableIndex.find(name);
    if (it == ctx.variableIndex.end()) {
        ctx.variableIndex.emplace(name, ctx.collection.variables.size());
        ctx.collection.variables.push_back({name, secret ? std::string() : value, secret});
        return;
    }
    core::Variable& v = ctx.collection.variables[it->second];
    if (secret && !v.secret) {
        v.secret = true;
        v.value.clear();
    }
}

std::string variableName(const std::string& name) {
    std::string out = name;
    std::ranges::replace(out, '{', '_');
    std::ranges::replace(out, '}', '_');
    return out;
}

std::string valueText(const Json& value) {
    if (value.is_string()) {
        return value.get<std::string>();
    }
    if (value.is_null()) {
        return {};
    }
    if (value.is_array()) {
        std::string out;
        for (const auto& item : value) {
            if (!out.empty()) {
                out += ',';
            }
            out += valueText(item);
        }
        return out;
    }
    return value.dump(-1, ' ', false, Json::error_handler_t::replace);
}

std::string whereOf(const Context& ctx, const std::string& path, std::string_view method) {
    std::string pointer;
    for (const char ch : path) {
        if (ch == '~') {
            pointer += "~0";
        } else if (ch == '/') {
            pointer += "~1";
        } else {
            pointer += ch;
        }
    }
    return ctx.file + "#/paths/" + pointer + "/" + std::string(method);
}

} // namespace detail

namespace {

using detail::Context;

constexpr std::array<const char*, 8> kMethods = {"get",     "put",  "post",  "delete",
                                                 "options", "head", "patch", "trace"};

std::string upper(std::string s) {
    for (auto& ch : s) {
        if (ch >= 'a' && ch <= 'z') {
            ch = static_cast<char>(ch - 'a' + 'A');
        }
    }
    return s;
}

std::string lowerAscii(std::string s) {
    for (auto& ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return s;
}

std::string stringMember(const Json& node, const char* key) {
    if (!node.is_object()) {
        return {};
    }
    const auto it = node.find(key);
    return it != node.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::string stemOf(const std::string& file) {
    const auto slash = file.find_last_of('/');
    std::string name = slash == std::string::npos ? file : file.substr(slash + 1);
    const auto dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) {
        name.resize(dot);
    }
    return name;
}

/// A mapped operation waiting for its folder.
struct Pending {
    std::string tag;
    core::RequestItem item;
};

std::string expandServerUrl(const Json& server) {
    std::string url = stringMember(server, "url");
    const auto vars = server.find("variables");
    if (vars == server.end() || !vars->is_object()) {
        return url;
    }
    for (const auto& [name, def] : vars->items()) {
        const std::string value = stringMember(def, "default");
        const std::string token = "{" + name + "}";
        for (auto pos = url.find(token); pos != std::string::npos; pos = url.find(token, pos)) {
            url.replace(pos, token.size(), value);
            pos += value.size();
        }
    }
    return url;
}

void mapServers(Context& ctx, const Json& root) {
    std::string base;
    const auto servers = root.find("servers");
    if (servers != root.end() && servers->is_array() && !servers->empty()) {
        std::set<std::string> taken{"folder"};
        for (const auto& server : *servers) {
            if (!server.is_object()) {
                continue;
            }
            const std::string url = expandServerUrl(server);
            if (ctx.collection.environments.empty()) {
                base = url;
            }
            const std::string description = stringMember(server, "description");
            core::Environment env;
            env.name = description.empty() ? url : description;
            const std::string stem = core::slugify(env.name);
            env.slug = stem;
            for (int n = 2; taken.contains(lowerAscii(env.slug)); ++n) {
                env.slug = stem + "-" + std::to_string(n);
            }
            taken.insert(lowerAscii(env.slug));
            env.variables.push_back({"baseUrl", url, false});
            ctx.collection.environments.push_back(std::move(env));
        }
    }
    if (ctx.collection.environments.empty()) {
        ctx.warnings.push_back({"", "No servers; set baseUrl"});
    }
    detail::declareVariable(ctx, "baseUrl", base, false);
}

void mapOperation(Context& ctx, const Json& pathItem, const Json& op, const std::string& path,
                  const std::string& method, const core::Auth& rootAuth,
                  std::vector<Pending>& out) {
    const std::string where = detail::whereOf(ctx, path, method);
    Pending p;
    core::Request& req = p.item.request;
    req.method = upper(method);
    detail::applyParameters(ctx, pathItem, op, path, where, req);
    detail::applyBody(ctx, op, where, req);

    if (const auto sec = op.find("security"); sec != op.end() && sec->is_array()) {
        const core::Auth own = detail::authFromSecurity(ctx, *sec, where);
        if (own == rootAuth) {
            req.auth = core::Auth{};
        } else {
            req.auth = own;
        }
    }

    std::string name = stringMember(op, "summary");
    if (name.empty()) {
        name = stringMember(op, "operationId");
    }
    if (name.empty()) {
        name = req.method + " " + path;
    }
    p.item.name = std::move(name);

    if (const auto tags = op.find("tags");
        tags != op.end() && tags->is_array() && !tags->empty() && tags->front().is_string()) {
        p.tag = tags->front().get<std::string>();
    }
    out.push_back(std::move(p));
}

std::string folderSlug(const core::Folder& parent, const std::string& name) {
    std::string slug = core::uniqueSlug(parent, name);
    if (parent.slug.empty() && lowerAscii(slug) == "environments") {
        slug = core::uniqueSlug(parent, slug + "-2");
    }
    return slug;
}

} // namespace

ImportResult importSpec(const Spec& spec) {
    ImportResult result;
    const auto fileIt = spec.files.find(spec.mainFile);
    if (fileIt == spec.files.end() || !fileIt->second.is_object()) {
        result.warnings.push_back({"", "The spec has no main document"});
        return result;
    }
    const Json& root = fileIt->second;
    Context ctx{.spec = spec,
                .file = spec.mainFile,
                .warnings = result.warnings,
                .collection = result.collection,
                .variableIndex = {},
                .schemes = {},
                .warnedSchemes = {},
                .apiKeyVariables = {}};

    const auto info = root.find("info");
    std::string title = info != root.end() ? stringMember(*info, "title") : std::string();
    result.collection.name = title.empty() ? stemOf(spec.mainFile) : title;

    mapServers(ctx, root);
    detail::indexSecuritySchemes(ctx);
    core::Auth rootAuth = core::noAuth();
    if (const auto sec = root.find("security"); sec != root.end() && sec->is_array()) {
        rootAuth = detail::authFromSecurity(ctx, *sec, ctx.file + "#/security");
    }
    result.collection.auth = rootAuth;

    std::vector<Pending> pending;
    if (const auto paths = root.find("paths"); paths != root.end() && paths->is_object()) {
        for (const auto& [path, rawItem] : paths->items()) {
            if (path.starts_with("x-")) {
                continue;
            }
            const Resolved item = resolve(spec, rawItem, ctx.file, result.warnings);
            if (item.node == nullptr || !item.node->is_object()) {
                continue;
            }
            for (const char* method : kMethods) {
                const auto op = item.node->find(method);
                if (op != item.node->end() && op->is_object()) {
                    mapOperation(ctx, *item.node, *op, path, method, rootAuth, pending);
                    ++result.operations;
                }
            }
        }
    }

    // Folders: top-level `tags` order, then first appearance.
    std::vector<std::string> tagOrder;
    const auto addTag = [&](const std::string& tag) {
        if (!tag.empty() && std::ranges::find(tagOrder, tag) == tagOrder.end()) {
            tagOrder.push_back(tag);
        }
    };
    std::set<std::string> used;
    for (const auto& p : pending) {
        used.insert(p.tag);
    }
    if (const auto tags = root.find("tags"); tags != root.end() && tags->is_array()) {
        for (const auto& t : *tags) {
            const std::string name = stringMember(t, "name");
            if (used.contains(name)) {
                addTag(name);
            }
        }
    }
    for (const auto& p : pending) {
        addTag(p.tag);
    }

    core::Folder& rootFolder = result.collection.root;
    for (const auto& tag : tagOrder) {
        core::Folder f;
        f.slug = folderSlug(rootFolder, tag);
        f.name = tag;
        rootFolder.order.push_back(f.slug);
        rootFolder.folders.push_back(std::move(f));
    }
    for (auto& p : pending) {
        core::Folder* target = &rootFolder;
        if (!p.tag.empty()) {
            const auto idx =
                static_cast<std::size_t>(std::ranges::find(tagOrder, p.tag) - tagOrder.begin());
            target = &rootFolder.folders[idx];
        }
        p.item.slug = core::uniqueSlug(*target, p.item.name);
        target->order.push_back(p.item.slug);
        target->requests.push_back(std::move(p.item));
    }
    return result;
}

} // namespace mr::openapi
