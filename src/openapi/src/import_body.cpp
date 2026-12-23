#include "import_internal.h"

#include <cstddef>
#include <mr/core/model.h>
#include <mr/openapi/examples.h>
#include <string>
#include <utility>
#include <vector>

namespace mr::openapi::detail {

namespace {

std::string baseType(const std::string& type) {
    std::string t = type.substr(0, type.find(';'));
    while (!t.empty() && (t.back() == ' ' || t.back() == '\t')) {
        t.pop_back();
    }
    for (auto& ch : t) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return t;
}

bool isJson(const std::string& t) {
    return t == "application/json" || (t.size() > 5 && t.ends_with("+json"));
}

int rank(const std::string& type) {
    const std::string t = baseType(type);
    if (t == "application/json") {
        return 0;
    }
    if (isJson(t)) {
        return 1;
    }
    if (t == "application/x-www-form-urlencoded") {
        return 2;
    }
    if (t == "multipart/form-data") {
        return 3;
    }
    return 4;
}

bool isBinary(const Json& schema) {
    const auto f = schema.find("format");
    return f != schema.end() && f->is_string() && f->get<std::string>() == "binary";
}

} // namespace

void applyBody(Context& ctx, const Json& operation, std::string_view where,
               core::Request& request) {
    const auto rbIt = operation.find("requestBody");
    if (rbIt == operation.end()) {
        return;
    }
    const Resolved rb = resolve(ctx.spec, *rbIt, ctx.file, ctx.warnings);
    if (rb.node == nullptr || !rb.node->is_object()) {
        return;
    }
    const auto content = rb.node->find("content");
    if (content == rb.node->end() || !content->is_object() || content->empty()) {
        return;
    }
    const std::string* chosen = nullptr;
    const Json* chosenMedia = nullptr;
    int best = 99;
    for (const auto& [type, mediaNode] : content->items()) {
        const int r = rank(type);
        if (r < best) {
            best = r;
            chosen = &type;
            chosenMedia = &mediaNode;
        }
    }
    if (chosen == nullptr || chosenMedia == nullptr || !chosenMedia->is_object()) {
        return;
    }
    const Json& media = *chosenMedia;
    if (!media.is_object()) {
        return;
    }
    const Json example = exampleForMedia(ctx.spec, media, rb.file, ctx.warnings);
    const std::string type = baseType(*chosen);
    core::Body body;

    if (isJson(type)) {
        body.kind = core::BodyKind::Json;
        if (type != "application/json") {
            body.contentType = type;
        }
        if (!example.is_null()) {
            body.text = example.dump(2, ' ', false, Json::error_handler_t::replace);
        }
    } else if (type == "application/x-www-form-urlencoded") {
        body.kind = core::BodyKind::Form;
        if (example.is_object()) {
            for (const auto& [k, v] : example.items()) {
                body.fields.push_back({k, valueText(v), true, false, ""});
            }
        }
    } else if (type == "multipart/form-data") {
        body.kind = core::BodyKind::Multipart;
        const Json* props = nullptr;
        std::string propsFile = rb.file;
        if (const auto s = media.find("schema"); s != media.end() && s->is_object()) {
            const Resolved sr = resolve(ctx.spec, *s, rb.file, ctx.warnings);
            if (sr.node != nullptr && sr.node->is_object()) {
                const auto p = sr.node->find("properties");
                if (p != sr.node->end() && p->is_object()) {
                    props = &*p;
                    propsFile = sr.file;
                }
            }
        }
        const auto exampleText = [&](const std::string& key) {
            if (example.is_object()) {
                const auto it = example.find(key);
                if (it != example.end()) {
                    return valueText(*it);
                }
            }
            return std::string();
        };
        if (props != nullptr) {
            for (const auto& [k, v] : props->items()) {
                const Resolved pr = resolve(ctx.spec, v, propsFile, ctx.warnings);
                if (pr.node != nullptr && pr.node->is_object() && isBinary(*pr.node)) {
                    body.fields.push_back({k, "", false, true, ""});
                } else {
                    body.fields.push_back({k, exampleText(k), true, false, ""});
                }
            }
        } else if (example.is_object()) {
            for (const auto& [k, v] : example.items()) {
                body.fields.push_back({k, valueText(v), true, false, ""});
            }
        }
    } else {
        body.kind = core::BodyKind::Raw;
        body.contentType = type;
        if (example.is_string()) {
            body.text = example.get<std::string>();
        } else if (!example.is_null()) {
            body.text = example.dump(-1, ' ', false, Json::error_handler_t::replace);
        }
    }
    (void)where;
    request.body = std::move(body);
}

} // namespace mr::openapi::detail
