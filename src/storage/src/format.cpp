#include <mr/storage/format.h>
#include <stdexcept>
#include <yaml-cpp/yaml.h>

namespace mr::storage {
namespace {

using core::BodyKind;

/// Thrown by the field readers; carries the user-facing message.
struct FormatError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// ---- writing ----------------------------------------------------------------------------

/// True when `text`, emitted with `style`, parses back to exactly `text`.
bool roundTrips(const std::string& text, YAML::EMITTER_MANIP style) {
    // Probe inside a map with a following key: a block scalar at the very end of a document
    // is chomped differently from one followed by more content.
    YAML::Emitter probe;
    probe << YAML::BeginMap << YAML::Key << "k" << YAML::Value << style << text << YAML::Key << "z"
          << YAML::Value << 1 << YAML::EndMap;
    if (!probe.good()) {
        return false;
    }
    try {
        const YAML::Node node = YAML::Load(probe.c_str())["k"];
        return node.IsScalar() && node.Scalar() == text;
    } catch (const YAML::Exception&) {
        return false;
    }
}

/// Emits `text` as a literal block when it is multi-line and survives one, otherwise as a
/// plain/quoted scalar when that survives, otherwise as a double-quoted scalar.
void emitText(YAML::Emitter& out, const std::string& text) {
    if (text.find('\n') != std::string::npos && roundTrips(text, YAML::Literal)) {
        out << YAML::Literal << text;
    } else if (text.find_first_of("\n\r\t") == std::string::npos && roundTrips(text, YAML::Auto)) {
        out << text;
    } else {
        out << YAML::DoubleQuoted << text;
    }
}

void emitKey(YAML::Emitter& out, const char* key, const std::string& text) {
    out << YAML::Key << key << YAML::Value;
    emitText(out, text);
}

void emitOrder(YAML::Emitter& out, const std::vector<std::string>& order) {
    if (order.empty()) {
        return;
    }
    out << YAML::Key << "order" << YAML::Value << YAML::BeginSeq;
    for (const auto& slug : order) {
        emitText(out, slug);
    }
    out << YAML::EndSeq;
}

const char* kindName(BodyKind kind) {
    switch (kind) {
    case BodyKind::Json:
        return "json";
    case BodyKind::Raw:
        return "raw";
    case BodyKind::None:
        break;
    }
    return "none";
}

std::string finish(const YAML::Emitter& out) {
    std::string text = out.c_str();
    text += '\n';
    return text;
}

// ---- reading ----------------------------------------------------------------------------

/// Reads `key` as text; absent or null yields `fallback`.
std::string readText(const YAML::Node& map, const char* key, std::string fallback) {
    const YAML::Node n = map[key];
    if (!n.IsDefined() || n.IsNull()) {
        return fallback;
    }
    if (!n.IsScalar()) {
        throw FormatError(std::string(key) + ": expected text");
    }
    return n.Scalar();
}

/// Returns the node for `key` if present and non-null, checking it is a map or a list.
YAML::Node readContainer(const YAML::Node& map, const char* key, YAML::NodeType::value type) {
    const YAML::Node n = map[key];
    if (!n.IsDefined() || n.IsNull()) {
        return {};
    }
    if (n.Type() != type) {
        throw FormatError(std::string(key) + (type == YAML::NodeType::Sequence
                                                  ? ": expected a list"
                                                  : ": expected a map"));
    }
    return n;
}

std::vector<std::string> readOrder(const YAML::Node& map) {
    std::vector<std::string> order;
    const YAML::Node seq = readContainer(map, "order", YAML::NodeType::Sequence);
    if (seq.IsDefined()) {
        for (const auto& item : seq) {
            if (!item.IsScalar()) {
                throw FormatError("order: expected a list of text");
            }
            order.push_back(item.Scalar());
        }
    }
    return order;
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

core::Header readHeader(const YAML::Node& n) {
    if (!n.IsMap()) {
        throw FormatError("headers: expected a list of maps");
    }
    core::Header h;
    h.name = readText(n, "name", "");
    h.value = readText(n, "value", "");
    const YAML::Node enabled = n["enabled"];
    if (enabled.IsDefined() && !enabled.IsNull()) {
        bool value = true;
        if (!enabled.IsScalar() || !YAML::convert<bool>::decode(enabled, value)) {
            throw FormatError("headers: enabled: expected true or false");
        }
        h.enabled = value;
    }
    return h;
}

core::Body readBody(const YAML::Node& n) {
    core::Body b;
    const std::string kind = readText(n, "kind", "none");
    if (kind == "none") {
        b.kind = BodyKind::None;
    } else if (kind == "json") {
        b.kind = BodyKind::Json;
    } else if (kind == "raw") {
        b.kind = BodyKind::Raw;
    } else {
        throw FormatError("body: kind: expected none, json or raw");
    }
    b.contentType = readText(n, "contentType", "");
    b.text = readText(n, "text", "");
    return b;
}

} // namespace

std::string writeRequestYaml(const core::RequestItem& item) {
    YAML::Emitter out;
    out << YAML::BeginMap;
    emitKey(out, "name", item.name);
    emitKey(out, "method", item.request.method);
    emitKey(out, "url", item.request.url);
    if (!item.request.headers.empty()) {
        out << YAML::Key << "headers" << YAML::Value << YAML::BeginSeq;
        for (const auto& h : item.request.headers) {
            out << YAML::BeginMap;
            emitKey(out, "name", h.name);
            emitKey(out, "value", h.value);
            out << YAML::Key << "enabled" << YAML::Value << h.enabled;
            out << YAML::EndMap;
        }
        out << YAML::EndSeq;
    }
    const auto& body = item.request.body;
    if (body.kind != BodyKind::None || !body.text.empty() || !body.contentType.empty()) {
        out << YAML::Key << "body" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "kind" << YAML::Value << kindName(body.kind);
        if (!body.contentType.empty()) {
            emitKey(out, "contentType", body.contentType);
        }
        if (!body.text.empty()) {
            emitKey(out, "text", body.text);
        }
        out << YAML::EndMap;
    }
    out << YAML::EndMap;
    return finish(out);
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
            for (const auto& h : headers) {
                item.request.headers.push_back(readHeader(h));
            }
        }
        const YAML::Node body = readContainer(root, "body", YAML::NodeType::Map);
        if (body.IsDefined()) {
            item.request.body = readBody(body);
        }
        return item;
    });
}

std::string writeFolderYaml(const core::Folder& folder) {
    YAML::Emitter out;
    out << YAML::BeginMap;
    emitKey(out, "name", folder.name);
    emitOrder(out, folder.order);
    out << YAML::EndMap;
    return finish(out);
}

Parsed<core::Folder> parseFolderYaml(std::string_view yaml, std::string slug) {
    return guarded<core::Folder>([&] {
        const YAML::Node root = loadMap(yaml);
        core::Folder folder;
        folder.name = readText(root, "name", slug);
        folder.slug = std::move(slug);
        folder.order = readOrder(root);
        return folder;
    });
}

std::string writeCollectionYaml(const core::Collection& collection) {
    YAML::Emitter out;
    out << YAML::BeginMap;
    out << YAML::Key << "version" << YAML::Value << kFormatVersion;
    emitKey(out, "name", collection.name);
    emitOrder(out, collection.root.order);
    out << YAML::EndMap;
    return finish(out);
}

Parsed<core::Collection> parseCollectionYaml(std::string_view yaml) {
    return guarded<core::Collection>([&] {
        const YAML::Node root = loadMap(yaml);
        const YAML::Node version = root["version"];
        if (version.IsDefined() && !version.IsNull()) {
            int v = 0;
            if (!version.IsScalar() || !YAML::convert<int>::decode(version, v)) {
                throw FormatError("version: expected a number");
            }
            if (v > kFormatVersion) {
                throw FormatError(
                    "This collection was saved by a newer version of Millenium Requester");
            }
        }
        core::Collection c;
        c.name = readText(root, "name", "");
        c.root.order = readOrder(root);
        return c;
    });
}

} // namespace mr::storage
