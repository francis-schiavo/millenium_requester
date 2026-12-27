#include "ascii.h"
#include "import_internal.h"
#include "mr/core/environment.h"
#include "mr/core/model.h"
#include "mr/openapi/spec.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <mr/core/collection.h>
#include <mr/openapi/import.h>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mr::openapi {

namespace detail {

bool isHeaderToken(std::string_view name) {
    if (name.empty()) {
        return false;
    }
    return std::ranges::all_of(name, [](char ch) {
        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
               std::string_view("!#$%&'*+-.^_`|~").find(ch) != std::string_view::npos;
    });
}

bool chargeBytes(Context& ctx, std::size_t bytes) {
    if (ctx.budgetCut) {
        return false;
    }
    if (ctx.producedBytes + bytes > kMaxImportTextBytes) {
        ctx.budgetCut = true;
        ctx.warnings.push_back({"", "Import examples cut at 128 MB"});
        return false;
    }
    ctx.producedBytes += bytes;
    return true;
}

std::string takeExample(Context& ctx, std::string text) {
    if (text.empty() || chargeBytes(ctx, text.size())) {
        return text;
    }
    return {};
}

void declareVariable(Context& ctx, core::Variable variable) {
    const std::string& name = variable.name;
    const bool secret = variable.secret;
    std::string value = std::move(variable.value);
    const auto it = ctx.variableIndex.find(name);
    if (it == ctx.variableIndex.end()) {
        std::string stored = secret ? std::string() : std::move(value);
        // A stored value ends up in a URL, header or body: no line breaks (header injection).
        if (stored.find_first_of(std::string("\r\n\0", 3)) != std::string::npos) {
            ctx.warnings.push_back(
                {ctx.where, "Example of \"" + name + "\" contains a line break; not used"});
            stored.clear();
        }
        ctx.variableIndex.emplace(name, ctx.collection.variables.size());
        ctx.collection.variables.push_back({name, takeExample(ctx, std::move(stored)), secret});
        return;
    }
    core::Variable& v = ctx.collection.variables[it->second];
    if (secret && !v.secret) {
        v.secret = true;
        v.value.clear();
    }
}

namespace {

bool isUpperAscii(char ch) { return ch >= 'A' && ch <= 'Z'; }
bool isLowerAscii(char ch) { return ch >= 'a' && ch <= 'z'; }
bool isDigitAscii(char ch) { return ch >= '0' && ch <= '9'; }

/// The names import declares for servers and auth; a parameter never takes one of them.
bool reservedVariable(const std::string& name) {
    const auto numbered = [&name](std::string_view stem) {
        if (!name.starts_with(stem)) {
            return false;
        }
        const std::string_view rest = std::string_view(name).substr(stem.size());
        return rest.empty() || (rest.size() > 1 && rest[0] == '_' &&
                                std::ranges::all_of(rest.substr(1), isDigitAscii));
    };
    return name == "base_url" || name == "bearer_token" || name == "username" ||
           name == "password" || name.starts_with("api_key") || numbered("client_id") ||
           numbered("client_secret");
}

} // namespace

std::string toSnakeCase(std::string_view name) {
    std::string out;
    out.reserve(name.size() + 4);
    const auto push = [&out](char ch) {
        if (ch != '_' || (!out.empty() && out.back() != '_')) {
            out += ch;
        }
    };
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char ch = name[i];
        if (isUpperAscii(ch)) {
            const bool afterWord =
                i > 0 && (isLowerAscii(name[i - 1]) || isDigitAscii(name[i - 1]));
            const bool endsAcronym = i > 0 && isUpperAscii(name[i - 1]) && i + 1 < name.size() &&
                                     isLowerAscii(name[i + 1]);
            if (afterWord || endsAcronym) {
                push('_');
            }
            push(static_cast<char>(ch - 'A' + 'a'));
        } else if (isLowerAscii(ch) || isDigitAscii(ch)) {
            push(ch);
        } else {
            push('_');
        }
    }
    if (!out.empty() && out.back() == '_') {
        out.pop_back();
    }
    if (out.empty()) {
        return "v";
    }
    return isDigitAscii(out.front()) ? "v_" + out : out;
}

namespace {

bool isSpace(char ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n'; }

} // namespace

std::string paramVariable(Context& ctx, const std::string& name) {
    std::size_t begin = 0;
    std::size_t end = name.size();
    while (begin < end && isSpace(name[begin])) {
        ++begin;
    }
    while (end > begin && isSpace(name[end - 1])) {
        --end;
    }
    std::string clean = name.substr(begin, end - begin);
    for (auto& ch : clean) {
        if (ch == '{' || ch == '}' || isSpace(ch)) {
            ch = '_';
        }
    }
    if (clean.empty()) {
        clean = "_";
    }
    if (const auto it = ctx.paramVariables.find(clean); it != ctx.paramVariables.end()) {
        return it->second;
    }
    const std::string snake = toSnakeCase(clean);
    const std::string base = reservedVariable(snake) ? "param_" + snake : snake;
    std::string candidate = base;
    for (int n = 2; reservedVariable(candidate) || ctx.paramVariableNames.contains(candidate);
         ++n) {
        candidate = base + "_" + std::to_string(n);
    }
    ctx.paramVariables.emplace(clean, candidate);
    ctx.paramVariableNames.insert(candidate);
    return candidate;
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
using detail::lowerAscii;
using detail::stringMember;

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
        // "folder" is reserved for environment slugs by storage (`slugUsableForFile`).
        std::set<std::string> taken{"folder"};
        for (const auto& server : *servers) {
            if (!server.is_object()) {
                continue;
            }
            const std::string url = expandServerUrl(server);
            if (ctx.collection.environments.empty()) {
                base = url;
                ctx.firstServer = url;
                if (url.find("://") == std::string::npos) {
                    ctx.warnings.push_back(
                        {"", "Server URL \"" + url + "\" is relative; set base_url"});
                }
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
            env.variables.push_back({"base_url", url, false});
            ctx.collection.environments.push_back(std::move(env));
        }
    }
    if (ctx.collection.environments.empty()) {
        ctx.warnings.push_back({"", "No servers; set base_url"});
    }
    detail::declareVariable(ctx, {.name = "base_url", .value = base, .secret = false});
}

/// Maps one operation. With @p promoted (an OAuth2 auth moved to the collection from the
/// operations), an operation with no `security` gets auth None instead of inheriting it.
void mapOperation(Context& ctx, detail::Operation op, const core::Auth& rootAuth, bool promoted,
                  std::vector<Pending>& out) {
    Pending p;
    core::Request& req = p.item.request;
    req.method = upper(op.method);
    op.where = detail::whereOf(ctx, op.path, op.method);
    ctx.where = op.where;

    std::string name = stringMember(*op.node, "summary");
    if (name.empty()) {
        name = stringMember(*op.node, "operationId");
    }
    if (name.empty()) {
        name = req.method + " " + op.path;
    }
    op.name = name;
    p.item.name = std::move(name);

    detail::applyParameters(ctx, op, req);
    detail::applyBody(ctx, op, req);

    if (const auto sec = op.node->find("security"); sec != op.node->end() && sec->is_array()) {
        const core::Auth own = detail::authFromSecurity(ctx, *sec, op.where);
        req.auth = own == rootAuth ? core::Auth{} : own;
    } else if (promoted) {
        req.auth = core::noAuth();
    }

    if (const auto tags = op.node->find("tags");
        tags != op.node->end() && tags->is_array() && !tags->empty() && tags->front().is_string()) {
        p.tag = tags->front().get<std::string>();
    }
    out.push_back(std::move(p));
}

/// Fills `ctx.oauthScopes` from the top-level `security` and every operation's, before any auth is
/// mapped, so an OAuth2 auth carries every scope the spec asks for wherever it is placed.
/// Also returns the first scheme (with the operation's location) that an operation's first
/// requirement names and import maps as OAuth2, or an empty name.
std::pair<std::string, std::string> collectAllScopes(Context& ctx, const Json& root) {
    std::pair<std::string, std::string> firstOAuth2;
    if (const auto sec = root.find("security"); sec != root.end()) {
        detail::collectScopes(ctx, *sec);
    }
    const auto paths = root.find("paths");
    if (paths == root.end() || !paths->is_object()) {
        return firstOAuth2;
    }
    std::vector<Problem> ignored; // the mapping pass reports these once
    for (const auto& [path, rawItem] : paths->items()) {
        if (path.starts_with("x-")) {
            continue;
        }
        const Resolved item = resolve(ctx.spec, rawItem, ctx.file, ignored);
        if (item.node == nullptr || !item.node->is_object()) {
            continue;
        }
        for (const char* method : kMethods) {
            const auto node = item.node->find(method);
            if (node == item.node->end() || !node->is_object()) {
                continue;
            }
            const auto sec = node->find("security");
            if (sec == node->end()) {
                continue;
            }
            detail::collectScopes(ctx, *sec);
            if (firstOAuth2.first.empty() && sec->is_array() && !sec->empty() &&
                sec->front().is_object() && !sec->front().empty() &&
                detail::isMappableOAuth2(ctx, sec->front().begin().key())) {
                firstOAuth2 = {sec->front().begin().key(), detail::whereOf(ctx, path, method)};
            }
        }
    }
    return firstOAuth2;
}

/// Slug in @p parent; the root never uses `environments` (storage reserves it there).
std::string childSlug(const core::Folder& parent, const std::string& name) {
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
                .apiKeyVariables = {},
                .oauthVariables = {},
                .oauthScopes = {},
                .firstServer = {},
                .paramVariables = {},
                .paramVariableNames = {},
                .bodies = {},
                .where = {},
                .refusedExamples = {}};

    const auto info = root.find("info");
    std::string title = info != root.end() ? stringMember(*info, "title") : std::string();
    result.collection.name = title.empty() ? stemOf(spec.mainFile) : title;

    mapServers(ctx, root);
    detail::indexSecuritySchemes(ctx);
    const auto [oauthScheme, oauthWhere] = collectAllScopes(ctx, root);
    core::Auth rootAuth = core::noAuth();
    if (const auto sec = root.find("security"); sec != root.end() && sec->is_array()) {
        rootAuth = detail::authFromSecurity(ctx, *sec, ctx.file + "#/security");
    }
    // One login covers the API: an OAuth2 scheme only operations use goes on the collection once.
    bool promoted = false;
    if (rootAuth.kind == core::AuthKind::None && !oauthScheme.empty()) {
        rootAuth = detail::authFromScheme(ctx, oauthScheme, oauthWhere);
        promoted = rootAuth.kind == core::AuthKind::OAuth2;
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
                const auto node = item.node->find(method);
                if (node != item.node->end() && node->is_object()) {
                    detail::Operation op;
                    op.pathItem = item.node;
                    op.node = &*node;
                    op.file = item.file;
                    op.path = path;
                    op.method = method;
                    mapOperation(ctx, std::move(op), rootAuth, promoted, pending);
                    ++result.operations;
                }
            }
        }
    }

    // Folders: top-level `tags` order, then first appearance.
    std::vector<std::string> tagOrder;
    std::unordered_map<std::string, std::size_t> tagIndex;
    const auto addTag = [&](const std::string& tag) {
        if (!tag.empty() && tagIndex.emplace(tag, tagOrder.size()).second) {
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
        f.slug = childSlug(rootFolder, tag);
        f.name = tag;
        rootFolder.order.push_back(f.slug);
        rootFolder.folders.push_back(std::move(f));
    }
    for (auto& p : pending) {
        core::Folder* target = p.tag.empty() ? &rootFolder : &rootFolder.folders[tagIndex[p.tag]];
        p.item.slug = childSlug(*target, p.item.name);
        target->order.push_back(p.item.slug);
        target->requests.push_back(std::move(p.item));
    }
    return result;
}

} // namespace mr::openapi
