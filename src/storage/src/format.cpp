#include "format_internal.h"
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/model.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <mr/storage/format.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yaml-cpp/yaml.h>

namespace mr::storage {
namespace {

using core::BodyKind;
using detail::emitAuth;
using detail::emitFormFields;
using detail::emitKey;
using detail::emitOptions;
using detail::emitOrder;
using detail::emitValues;
using detail::emitVariables;
using detail::FormatError;
using detail::problem;
using detail::readAuth;
using detail::readBool;
using detail::readContainer;
using detail::readFormFields;
using detail::readOptions;
using detail::readOrder;
using detail::readText;
using detail::readValues;
using detail::readVariables;

const char* kindName(BodyKind kind) {
    switch (kind) {
    case BodyKind::Json:
        return "json";
    case BodyKind::Raw:
        return "raw";
    case BodyKind::Form:
        return "form";
    case BodyKind::Multipart:
        return "multipart";
    case BodyKind::File:
        return "file";
    case BodyKind::None:
        break;
    }
    return "none";
}

// ---- reading ----------------------------------------------------------------------------

/// Accepts a missing version or a whole number from 1 to `kFormatVersion`; refuses larger
/// numbers of any size as "newer" and anything else as malformed.
void checkVersion(const YAML::Node& version) {
    if (!version.IsDefined() || version.IsNull()) {
        return;
    }
    const std::string malformed = "version: expected a positive whole number";
    if (!version.IsScalar()) {
        throw FormatError(malformed);
    }
    std::string digits = version.Scalar();
    if (digits.empty() ||
        !std::ranges::all_of(digits, [](unsigned char c) { return std::isdigit(c) != 0; })) {
        throw FormatError(malformed);
    }
    digits.erase(0, std::min(digits.find_first_not_of('0'), digits.size()));
    if (digits.empty()) {
        throw FormatError(malformed);
    }
    if (digits.size() > 9 || std::stoi(digits) > kFormatVersion) {
        throw FormatError("This collection was saved by a newer version of Millenium Requester");
    }
}

/// Parses `yaml` to a top-level map (an empty document is an empty map).
YAML::Node loadMap(std::string_view yaml) {
    const YAML::Node root = YAML::Load(std::string(yaml));
    if (root.IsNull()) {
        return YAML::Node(YAML::NodeType::Map);
    }
    if (!root.IsMap()) {
        throw FormatError("expected a map at the top level");
    }
    return root;
}

/// Runs `parse`, turning YAML and format errors into `Parsed::error`.
template <class T, class F> Parsed<T> guarded(F&& parse) {
    Parsed<T> result;
    try {
        result.value = parse();
    } catch (const YAML::Exception& e) {
        result.error =
            e.mark.is_null() ? e.msg : "line " + std::to_string(e.mark.line + 1) + ": " + e.msg;
    } catch (const FormatError& e) {
        result.error = e.what();
    }
    return result;
}

core::Header readHeader(const YAML::Node& n, std::size_t index) {
    const std::string where = "headers[" + std::to_string(index) + "]";
    if (!n.IsMap()) {
        throw FormatError(problem(where, "expected a map", n));
    }
    core::Header h;
    h.name = readText(n, "name", "", where + ".");
    h.value = readText(n, "value", "", where + ".");
    h.enabled = readBool(n, "enabled", where + ".").value_or(true);
    return h;
}

core::Body readBody(const YAML::Node& n) {
    core::Body b;
    const std::string kind = readText(n, "kind", "none", "body.");
    if (kind == "none") {
        b.kind = BodyKind::None;
    } else if (kind == "json") {
        b.kind = BodyKind::Json;
    } else if (kind == "raw") {
        b.kind = BodyKind::Raw;
    } else if (kind == "form") {
        b.kind = BodyKind::Form;
    } else if (kind == "multipart") {
        b.kind = BodyKind::Multipart;
    } else if (kind == "file") {
        b.kind = BodyKind::File;
    } else {
        throw FormatError(
            problem("body.kind", "expected none, json, raw, form, multipart or file", n["kind"]));
    }
    b.contentType = readText(n, "contentType", "", "body.");
    b.text = readText(n, "text", "", "body.");
    b.filePath = readText(n, "file", "", "body.");
    b.fields = readFormFields(n);
    return b;
}

} // namespace

std::string writeRequestYaml(const core::RequestItem& item) {
    std::string out;
    emitKey(out, 0, "name", item.name);
    emitKey(out, 0, "method", item.request.method);
    emitKey(out, 0, "url", item.request.url);
    if (!item.request.headers.empty()) {
        out += "headers:\n";
        for (const auto& h : item.request.headers) {
            out += "  - ";
            std::string entry;
            emitKey(entry, 4, "name", h.name);
            entry.erase(0, 4); // the "  - " prefix already occupies the key column
            emitKey(entry, 4, "value", h.value);
            out += entry;
            out += h.enabled ? "    enabled: true\n" : "    enabled: false\n";
        }
    }
    const auto& body = item.request.body;
    if (body.kind != BodyKind::None || !body.text.empty() || !body.contentType.empty() ||
        !body.filePath.empty() || !body.fields.empty()) {
        out += "body:\n  kind: ";
        out += kindName(body.kind);
        out += '\n';
        if (!body.contentType.empty()) {
            emitKey(out, 2, "contentType", body.contentType);
        }
        if (!body.filePath.empty()) {
            emitKey(out, 2, "file", detail::yamlPath(body.filePath));
        }
        if (!body.text.empty()) {
            emitKey(out, 2, "text", body.text);
        }
        emitFormFields(out, body.fields);
    }
    emitAuth(out, item.request.auth, core::AuthKind::Inherit);
    emitOptions(out, "options", item.request.options);
    return out;
}

Parsed<core::RequestItem> parseRequestYaml(std::string_view yaml, std::string slug) {
    return guarded<core::RequestItem>([&] {
        const YAML::Node root = loadMap(yaml);
        core::RequestItem item;
        item.name = readText(root, "name", slug);
        item.slug = std::move(slug);
        item.request.method = readText(root, "method", "GET");
        item.request.url = readText(root, "url", "");
        const YAML::Node headers = readContainer(root, "headers", YAML::NodeType::Sequence);
        if (headers.IsDefined()) {
            for (std::size_t i = 0; i < headers.size(); ++i) {
                item.request.headers.push_back(readHeader(headers[i], i));
            }
        }
        const YAML::Node body = readContainer(root, "body", YAML::NodeType::Map);
        if (body.IsDefined()) {
            item.request.body = readBody(body);
        }
        item.request.auth = readAuth(root, core::AuthKind::Inherit);
        item.request.options = readOptions(root, "options");
        return item;
    });
}

std::string writeFolderYaml(const core::Folder& folder) {
    std::string out;
    emitKey(out, 0, "name", folder.name);
    emitAuth(out, folder.auth, core::AuthKind::Inherit);
    emitOptions(out, "defaults", folder.defaults);
    emitVariables(out, folder.variables);
    emitOrder(out, folder.order);
    return out;
}

Parsed<core::Folder> parseFolderYaml(std::string_view yaml, std::string slug) {
    return guarded<core::Folder>([&] {
        const YAML::Node root = loadMap(yaml);
        core::Folder folder;
        folder.name = readText(root, "name", slug);
        folder.slug = std::move(slug);
        folder.auth = readAuth(root, core::AuthKind::Inherit);
        folder.defaults = readOptions(root, "defaults");
        folder.variables = readVariables(root, nullptr);
        folder.order = readOrder(root);
        return folder;
    });
}

std::string writeCollectionYaml(const core::Collection& collection) {
    std::string out = "version: " + std::to_string(kFormatVersion) + "\n";
    emitKey(out, 0, "name", collection.name);
    emitAuth(out, collection.auth, core::AuthKind::None);
    emitOptions(out, "defaults", collection.defaults);
    emitVariables(out, collection.variables);
    emitOrder(out, collection.root.order);
    return out;
}

Parsed<core::Collection> parseCollectionYaml(std::string_view yaml,
                                             std::vector<std::string>* ignoredSecrets) {
    return guarded<core::Collection>([&] {
        const YAML::Node root = loadMap(yaml);
        checkVersion(root["version"]);
        core::Collection c;
        c.name = readText(root, "name", "");
        c.auth = readAuth(root, core::AuthKind::None);
        c.defaults = readOptions(root, "defaults");
        c.variables = readVariables(root, ignoredSecrets);
        c.root.order = readOrder(root);
        return c;
    });
}

std::string writeEnvironmentYaml(const core::Environment& env) {
    std::string out = "version: " + std::to_string(kFormatVersion) + "\n";
    emitKey(out, 0, "name", env.name);
    emitVariables(out, env.variables);
    return out;
}

Parsed<core::Environment> parseEnvironmentYaml(std::string_view yaml, std::string slug,
                                               std::vector<std::string>* ignoredSecrets) {
    return guarded<core::Environment>([&] {
        const YAML::Node root = loadMap(yaml);
        checkVersion(root["version"]);
        core::Environment env;
        env.name = readText(root, "name", slug);
        env.slug = std::move(slug);
        env.variables = readVariables(root, ignoredSecrets);
        return env;
    });
}

std::string writeLocalYaml(const core::LocalValues& values) {
    std::string out = "version: " + std::to_string(kFormatVersion) + "\n";
    emitValues(out, "values", values);
    return out;
}

Parsed<core::LocalValues> parseLocalYaml(std::string_view yaml) {
    return guarded<core::LocalValues>([&] {
        const YAML::Node root = loadMap(yaml);
        checkVersion(root["version"]);
        return readValues(root, "values");
    });
}

std::string writeGlobalsYaml(const core::Globals& globals) {
    std::string out = "version: " + std::to_string(kFormatVersion) + "\n";
    emitVariables(out, globals.variables);
    emitValues(out, "values", globals.current);
    return out;
}

Parsed<core::Globals> parseGlobalsYaml(std::string_view yaml,
                                       std::vector<std::string>* ignoredSecrets) {
    return guarded<core::Globals>([&] {
        const YAML::Node root = loadMap(yaml);
        checkVersion(root["version"]);
        core::Globals globals;
        globals.variables = readVariables(root, ignoredSecrets);
        globals.current = readValues(root, "values");
        return globals;
    });
}

} // namespace mr::storage
