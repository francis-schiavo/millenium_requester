#include "ascii.h"
#include "import_internal.h"
#include "mr/openapi/spec.h"

#include <algorithm>
#include <cstddef>
#include <mr/core/model.h>
#include <mr/openapi/examples.h>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace mr::openapi::detail {

namespace {

std::string baseType(const std::string& type) {
    std::string t = type.substr(0, type.find(';'));
    while (!t.empty() && (t.back() == ' ' || t.back() == '\t')) {
        t.pop_back();
    }
    return lowerAscii(std::move(t));
}

bool isJson(const std::string& t) {
    return t == "application/json" || (t.size() > 5 && t.ends_with("+json"));
}

/// The node the example of media type @p media (in @p file) is built from, the way
/// `exampleForMedia` picks it: its `example`, the `value` of its first `examples` entry, else its
/// resolved schema. Refs are followed, so operations sharing an example give the same node.
const Json* exampleSourceOf(const Spec& spec, const Json& media, const std::string& file) {
    std::vector<Problem> ignored; // exampleForMedia reports these
    const Resolved m = resolve(spec, media, file, ignored);
    if (m.node == nullptr || !m.node->is_object()) {
        return nullptr;
    }
    if (const auto it = m.node->find("example"); it != m.node->end()) {
        return &*it;
    }
    if (const auto it = m.node->find("examples");
        it != m.node->end() && it->is_object() && !it->empty()) {
        const Resolved ex = resolve(spec, *it->begin(), m.file, ignored);
        if (ex.node != nullptr && ex.node->is_object()) {
            if (const auto v = ex.node->find("value"); v != ex.node->end()) {
                return &*v;
            }
        }
        return nullptr;
    }
    if (const auto it = m.node->find("schema"); it != m.node->end()) {
        return resolve(spec, *it, m.file, ignored).node;
    }
    return nullptr;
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

/// Field value from an example; spec text with `{{` is never used.
std::string fieldValue(Context& ctx, const Operation& op, const std::string& name,
                       const Json& value) {
    std::string text = valueText(value);
    if (text.find("{{") != std::string::npos) {
        ctx.warnings.push_back({op.where, bracesNotUsed(name)});
        return {};
    }
    return takeExample(ctx, std::move(text));
}

/// Dumped JSON with every `{{` inside strings written as `{\u007b` (same JSON value).
std::string jsonText(const Json& example) {
    std::string text = example.dump(2, ' ', false, Json::error_handler_t::replace);
    for (auto pos = text.find("{{"); pos != std::string::npos; pos = text.find("{{", pos + 1)) {
        text.replace(pos + 1, 1, "\\u007b");
    }
    return text;
}

bool plainToken(const std::string& type) {
    return std::ranges::none_of(
        type, [](char ch) { return static_cast<unsigned char>(ch) < 0x20 || ch == 0x7f; });
}

} // namespace

void applyBody(Context& ctx, const Operation& op, core::Request& request) {
    const auto rbIt = op.node->find("requestBody");
    if (rbIt == op.node->end()) {
        return;
    }
    const Resolved rb = resolve(ctx.spec, *rbIt, op.file, ctx.warnings);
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
    // A `$ref`'d request body is shared by many operations: build it once, charge each use.
    if (const auto cached = ctx.bodies.find(chosenMedia); cached != ctx.bodies.end()) {
        core::Body body = cached->second;
        std::size_t bytes = body.text.size();
        for (const auto& f : body.fields) {
            bytes += f.value.size();
        }
        if (bytes > 0 && !chargeBytes(ctx, bytes)) {
            body.text.clear();
            for (auto& f : body.fields) {
                f.value.clear();
            }
        }
        request.body = std::move(body);
        return;
    }
    std::string type = baseType(*chosen);
    // An example refused once (larger than 1 MB) as JSON or raw text is neither built nor charged
    // again for the same rendering. Form and multipart bodies never refuse, so never skip.
    const bool isForm =
        type == "application/x-www-form-urlencoded" || type == "multipart/form-data";
    const ExampleRendering rendering =
        isJson(type) ? ExampleRendering::JsonText : ExampleRendering::RawText;
    const Json* source = isForm ? nullptr : exampleSourceOf(ctx.spec, media, rb.file);
    const bool refusedBefore =
        source != nullptr && ctx.refusedExamples.contains({source, rendering});
    const auto refuse = [&](std::size_t bytes) {
        std::ignore = chargeBytes(ctx, bytes);
        ctx.warnings.push_back(
            {op.where, "Example body of \"" + op.name + "\" is larger than 1 MB; not used"});
        if (source != nullptr) {
            ctx.refusedExamples.insert({source, rendering});
        }
    };
    const Json example = ctx.budgetCut || refusedBefore
                             ? Json()
                             : exampleForMedia(ctx.spec, media, rb.file, ctx.warnings);
    core::Body body;

    if (isJson(type)) {
        body.kind = core::BodyKind::Json;
        if (type != "application/json" && plainToken(type)) {
            body.contentType = type;
        }
        if (!example.is_null()) {
            std::string text = jsonText(example);
            if (text.size() > kMaxBodyTextBytes) {
                refuse(text.size());
            } else {
                body.text = takeExample(ctx, std::move(text));
            }
        }
    } else if (type == "application/x-www-form-urlencoded") {
        body.kind = core::BodyKind::Form;
        if (example.is_object()) {
            for (const auto& [k, v] : example.items()) {
                if (k.find("{{") != std::string::npos) {
                    ctx.warnings.push_back({op.where, bracesSkipped(k)});
                    continue;
                }
                body.fields.push_back({k, fieldValue(ctx, op, k, v), true, false, ""});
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
                    return *it;
                }
            }
            return Json();
        };
        if (props != nullptr) {
            for (const auto& [k, v] : props->items()) {
                if (k.find("{{") != std::string::npos) {
                    ctx.warnings.push_back({op.where, bracesSkipped(k)});
                    continue;
                }
                const Resolved pr = resolve(ctx.spec, v, propsFile, ctx.warnings);
                if (pr.node != nullptr && pr.node->is_object() && isBinary(*pr.node)) {
                    body.fields.push_back({k, "", false, true, ""});
                } else {
                    body.fields.push_back(
                        {k, fieldValue(ctx, op, k, exampleText(k)), true, false, ""});
                }
            }
        } else if (example.is_object()) {
            for (const auto& [k, v] : example.items()) {
                if (k.find("{{") != std::string::npos) {
                    ctx.warnings.push_back({op.where, bracesSkipped(k)});
                    continue;
                }
                body.fields.push_back({k, fieldValue(ctx, op, k, v), true, false, ""});
            }
        }
    } else {
        body.kind = core::BodyKind::Raw;
        body.contentType = plainToken(type) ? type : "text/plain";
        std::string text;
        if (example.is_string()) {
            text = example.get<std::string>();
        } else if (!example.is_null()) {
            text = example.dump(-1, ' ', false, Json::error_handler_t::replace);
        }
        if (text.size() > kMaxBodyTextBytes) {
            refuse(text.size());
        } else {
            body.text = fieldValue(ctx, op, op.name, Json(std::move(text)));
        }
    }
    ctx.bodies.emplace(chosenMedia, body);
    request.body = std::move(body);
}

} // namespace mr::openapi::detail
