#include "import_internal.h"

#include <algorithm>
#include <cstddef>
#include <mr/core/model.h>
#include <mr/core/url.h>
#include <mr/openapi/examples.h>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::openapi::detail {

namespace {

struct Param {
    std::string name;
    std::string in;
    bool required = false;
    std::optional<std::string> value; ///< explicit example or default
    std::string generated;            ///< schema-generated example text
};

bool ignoredHeader(const std::string& name) {
    const std::string n = lowerAscii(name);
    return n == "accept" || n == "content-type" || n == "authorization";
}

/// Text of @p value, or nullopt (with a warning) when it is longer than 4 KB. Large containers are
/// refused before they are copied.
std::optional<std::string> boundedText(Context& ctx, const Json& value, const std::string& name,
                                       const std::string& where) {
    const bool tooBig =
        (value.is_string() && value.get_ref<const std::string&>().size() > kMaxParamTextBytes) ||
        (value.is_structured() && value.size() > kMaxParamTextBytes / 2);
    std::string text = tooBig ? std::string() : valueText(value);
    if (tooBig || text.size() > kMaxParamTextBytes) {
        ctx.warnings.push_back(
            {where, "Example of parameter \"" + name + "\" is longer than 4 KB; not used"});
        return std::nullopt;
    }
    return text;
}

std::optional<Param> readParam(Context& ctx, const Operation& op, const Json& raw) {
    const Resolved r = resolve(ctx.spec, raw, op.file, ctx.warnings);
    if (r.node == nullptr || !r.node->is_object()) {
        return std::nullopt;
    }
    const Json& node = *r.node;
    Param p;
    const auto name = node.find("name");
    const auto in = node.find("in");
    if (name == node.end() || !name->is_string() || in == node.end() || !in->is_string()) {
        ctx.warnings.push_back({op.where, "A parameter without name or location is not imported"});
        return std::nullopt;
    }
    p.name = name->get<std::string>();
    p.in = in->get<std::string>();
    const auto req = node.find("required");
    p.required = p.in == "path" || (req != node.end() && req->is_boolean() && req->get<bool>());

    bool refused = false;
    const auto take = [&](const Json& value) {
        p.value = boundedText(ctx, value, p.name, op.where);
        refused = !p.value;
    };
    if (const auto ex = node.find("example"); ex != node.end() && !ex->is_null()) {
        take(*ex);
    } else if (const auto exs = node.find("examples");
               exs != node.end() && exs->is_object() && !exs->empty()) {
        const Resolved e = resolve(ctx.spec, exs->begin().value(), r.file, ctx.warnings);
        if (e.node != nullptr && e.node->is_object()) {
            if (const auto v = e.node->find("value"); v != e.node->end() && !v->is_null()) {
                take(*v);
            }
        }
    }
    const auto schema = node.find("schema");
    if (!refused && schema != node.end() && schema->is_object()) {
        const Resolved s = resolve(ctx.spec, *schema, r.file, ctx.warnings);
        if (s.node != nullptr && s.node->is_object()) {
            if (!p.value) {
                for (const char* key : {"example", "default"}) {
                    const auto it = s.node->find(key);
                    if (it != s.node->end() && !it->is_null()) {
                        take(*it);
                        break;
                    }
                }
            }
            // Required parameters without an explicit value get a type-generated example, so a
            // send needs no typing (accepted deviation from "empty when none").
            if (!p.value && !refused && p.required) {
                p.generated =
                    boundedText(ctx, exampleForSchema(ctx.spec, *s.node, s.file, ctx.warnings),
                                p.name, op.where)
                        .value_or("");
            }
        }
    }
    return p;
}

std::string storedValue(const Param& p) { return p.value ? *p.value : p.generated; }

bool hasControlChar(const std::string& text) {
    return std::ranges::any_of(text,
                               [](char ch) { return ch == '\r' || ch == '\n' || ch == '\0'; });
}

} // namespace

void applyParameters(Context& ctx, const Operation& op, core::Request& request) {
    std::vector<Param> params;
    const auto add = [&](const Json& holder) {
        const auto list = holder.find("parameters");
        if (list == holder.end() || !list->is_array()) {
            return;
        }
        for (const auto& raw : *list) {
            auto p = readParam(ctx, op, raw);
            if (!p) {
                continue;
            }
            const auto same = std::ranges::find_if(
                params, [&](const Param& q) { return q.name == p->name && q.in == p->in; });
            if (same != params.end()) {
                *same = std::move(*p);
            } else {
                params.push_back(std::move(*p));
            }
        }
    };
    add(*op.pathItem);
    add(*op.node);

    std::string url = "{{baseUrl}}";
    // Path template: {name} -> {{name}}; every name is declared, with the parameter's value if any.
    const std::string& path = op.path;
    for (std::size_t i = 0; i < path.size(); ++i) {
        const char ch = path[i];
        const auto close = ch == '{' ? path.find('}', i) : std::string::npos;
        const std::string name =
            close == std::string::npos ? std::string() : path.substr(i + 1, close - i - 1);
        if (ch == '{' &&
            (close == std::string::npos || name.empty() || name.find('{') != std::string::npos)) {
            url += "%7B";
            continue;
        }
        if (close == std::string::npos) {
            url += ch;
            continue;
        }
        const auto p = std::ranges::find_if(
            params, [&](const Param& q) { return q.in == "path" && q.name == name; });
        if (p == params.end()) {
            ctx.warnings.push_back({op.where, "Path parameter \"" + name + "\" is not declared"});
        }
        const std::string var = paramVariable(ctx, name);
        declareVariable(ctx, {.name = var,
                              .value = p != params.end() ? storedValue(*p) : std::string(),
                              .secret = false});
        url += "{{" + var + "}}";
        i = close;
    }

    std::vector<std::string> query;
    for (const auto& p : params) {
        if (p.name.find("{{") != std::string::npos && p.in != "path" && p.in != "cookie") {
            ctx.warnings.push_back({op.where, bracesSkipped(p.name)});
            continue;
        }
        if (p.in == "query") {
            if (p.required) {
                const std::string var = paramVariable(ctx, p.name);
                declareVariable(ctx, {.name = var, .value = storedValue(p), .secret = false});
                query.push_back(core::percentEncode(p.name) + "={{" + var + "}}");
            } else if (p.value) {
                if (p.value->find("{{") != std::string::npos) {
                    ctx.warnings.push_back({op.where, bracesNotUsed(p.name)});
                } else {
                    query.push_back(core::percentEncode(p.name) + "=" +
                                    core::percentEncode(takeExample(ctx, *p.value)));
                }
            }
        } else if (p.in == "header") {
            if (!isHeaderToken(p.name)) {
                ctx.warnings.push_back({op.where, "Header parameter \"" + p.name +
                                                      "\" is not a valid header name; skipped"});
                continue;
            }
            if (ignoredHeader(p.name)) {
                continue;
            }
            std::string value = storedValue(p);
            if (hasControlChar(value)) {
                ctx.warnings.push_back(
                    {op.where, "Example of \"" + p.name + "\" contains a line break; not used"});
                value.clear();
            }
            if (p.required) {
                const std::string var = paramVariable(ctx, p.name);
                declareVariable(ctx, {.name = var, .value = value, .secret = false});
                request.headers.push_back({p.name, "{{" + var + "}}", true});
            } else {
                if (value.find("{{") != std::string::npos) {
                    ctx.warnings.push_back({op.where, bracesNotUsed(p.name)});
                    value.clear();
                }
                request.headers.push_back({p.name, takeExample(ctx, std::move(value)), false});
            }
        } else if (p.in == "cookie") {
            ctx.warnings.push_back(
                {op.where, "Cookie parameter \"" + p.name + "\" is not imported"});
        }
    }
    if (!query.empty()) {
        url += '?';
        for (std::size_t i = 0; i < query.size(); ++i) {
            url += (i == 0 ? "" : "&") + query[i];
        }
    }
    request.url = std::move(url);
}

} // namespace mr::openapi::detail
