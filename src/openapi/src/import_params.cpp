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

std::string lowerAscii(std::string s) {
    for (auto& ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return s;
}

bool ignoredHeader(const std::string& name) {
    const std::string n = lowerAscii(name);
    return n == "accept" || n == "content-type" || n == "authorization";
}

std::optional<Param> readParam(Context& ctx, const Json& raw, std::string_view where) {
    const Resolved r = resolve(ctx.spec, raw, ctx.file, ctx.warnings);
    if (r.node == nullptr || !r.node->is_object()) {
        return std::nullopt;
    }
    const Json& node = *r.node;
    Param p;
    const auto name = node.find("name");
    const auto in = node.find("in");
    if (name == node.end() || !name->is_string() || in == node.end() || !in->is_string()) {
        ctx.warnings.push_back(
            {std::string(where), "A parameter without name or location is not imported"});
        return std::nullopt;
    }
    p.name = name->get<std::string>();
    p.in = in->get<std::string>();
    const auto req = node.find("required");
    p.required = p.in == "path" || (req != node.end() && req->is_boolean() && req->get<bool>());

    if (const auto ex = node.find("example"); ex != node.end() && !ex->is_null()) {
        p.value = valueText(*ex);
    } else if (const auto exs = node.find("examples");
               exs != node.end() && exs->is_object() && !exs->empty()) {
        const Resolved e = resolve(ctx.spec, exs->begin().value(), r.file, ctx.warnings);
        if (e.node != nullptr && e.node->is_object()) {
            if (const auto v = e.node->find("value"); v != e.node->end() && !v->is_null()) {
                p.value = valueText(*v);
            }
        }
    }
    const auto schema = node.find("schema");
    if (schema != node.end() && schema->is_object()) {
        const Resolved s = resolve(ctx.spec, *schema, r.file, ctx.warnings);
        if (s.node != nullptr && s.node->is_object()) {
            if (!p.value) {
                for (const char* key : {"example", "default"}) {
                    const auto it = s.node->find(key);
                    if (it != s.node->end() && !it->is_null()) {
                        p.value = valueText(*it);
                        break;
                    }
                }
            }
            if (!p.value && p.required) {
                p.generated = valueText(exampleForSchema(ctx.spec, *s.node, s.file, ctx.warnings));
            }
        }
    }
    return p;
}

std::string storedValue(const Param& p) { return p.value ? *p.value : p.generated; }

} // namespace

void applyParameters(Context& ctx, const Json& pathItem, const Json& operation,
                     const std::string& path, std::string_view where, core::Request& request) {
    std::vector<Param> params;
    const auto add = [&](const Json& holder) {
        const auto list = holder.find("parameters");
        if (list == holder.end() || !list->is_array()) {
            return;
        }
        for (const auto& raw : *list) {
            auto p = readParam(ctx, raw, where);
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
    add(pathItem);
    add(operation);

    std::string url = "{{baseUrl}}";
    // Path template: {name} -> {{name}}; every name is declared, with the parameter's value if any.
    for (std::size_t i = 0; i < path.size(); ++i) {
        const char ch = path[i];
        const auto close = ch == '{' ? path.find('}', i) : std::string::npos;
        if (close == std::string::npos) {
            url += ch;
            continue;
        }
        const std::string name = path.substr(i + 1, close - i - 1);
        const std::string var = variableName(name);
        const auto p = std::ranges::find_if(
            params, [&](const Param& q) { return q.in == "path" && q.name == name; });
        declareVariable(ctx, var, p != params.end() ? storedValue(*p) : std::string(), false);
        url += "{{" + var + "}}";
        i = close;
    }

    std::vector<core::QueryParam> query;
    for (const auto& p : params) {
        if (p.in == "query") {
            if (p.required) {
                const std::string var = variableName(p.name);
                declareVariable(ctx, var, storedValue(p), false);
                query.push_back({p.name, "{{" + var + "}}", true});
            } else if (p.value) {
                query.push_back({p.name, *p.value, true});
            }
        } else if (p.in == "header") {
            if (ignoredHeader(p.name)) {
                continue;
            }
            if (p.required) {
                const std::string var = variableName(p.name);
                declareVariable(ctx, var, storedValue(p), false);
                request.headers.push_back({p.name, "{{" + var + "}}", true});
            } else {
                request.headers.push_back({p.name, p.value.value_or(""), false});
            }
        } else if (p.in == "cookie") {
            ctx.warnings.push_back(
                {std::string(where), "Cookie parameter \"" + p.name + "\" is not imported"});
        }
    }
    request.url = query.empty() ? url : core::withQuery(url, query);
}

} // namespace mr::openapi::detail
