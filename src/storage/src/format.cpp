#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <mr/storage/format.h>
#include <stdexcept>
#include <string_view>
#include <yaml-cpp/yaml.h>

namespace mr::storage {
namespace {

using core::BodyKind;

/// Thrown by the field readers; carries the user-facing message.
struct FormatError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// ---- writing ----------------------------------------------------------------------------
//
// A small hand-written emitter: the schema is fixed and tiny, and yaml-cpp cannot write block
// scalars with a chomping indicator (`|-`), which keeps bodies readable and diffable in git.

bool isControl(unsigned char c) { return c < 0x20 || c == 0x7f; }

/// Double-quoted scalar with escapes; always represents `text` exactly.
std::string doubleQuoted(const std::string& text) {
    std::string out = "\"";
    static constexpr std::string_view kHex = "0123456789ABCDEF";
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (isControl(c)) {
            out += "\\x";
            out += kHex[c >> 4];
            out += kHex[c & 0xF];
        } else if (c == 0xEF && text.compare(i, 3, "\xEF\xBB\xBF") == 0) {
            out += "\\uFEFF";
            i += 2;
        } else {
            out += static_cast<char>(c);
        }
    }
    out += '"';
    return out;
}

bool looksLikeNumberOrDate(const std::string& s) {
    if (s.find_first_not_of("0123456789+-.:_eExXoOabcdefABCDEF") == std::string::npos) {
        return true;
    }
    char* end = nullptr;
    std::strtod(s.c_str(), &end);
    return end == s.c_str() + s.size();
}

/// True when `s` can be written as a plain (unquoted) single-line scalar and read back as text.
bool isPlainSafe(const std::string& s) {
    if (s.empty() || s.front() == ' ' || s.back() == ' ' || s.back() == ':') {
        return false;
    }
    if (std::string_view("-?:,[]{}#&*!|>'\"%@`").find(s.front()) != std::string_view::npos) {
        return false;
    }
    if (std::ranges::any_of(s, [](char c) { return isControl(static_cast<unsigned char>(c)); }) ||
        s.find(": ") != std::string::npos || s.find(" #") != std::string::npos ||
        s.find("\xEF\xBB\xBF") != std::string::npos) {
        return false;
    }
    std::string lower = s;
    std::ranges::transform(lower, lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const char* word : {"true", "false", "null", "~", "yes", "no", "on", "off", "y", "n"}) {
        if (lower == word) {
            return false;
        }
    }
    const char first = s.front();
    const bool numeric =
        std::isdigit(static_cast<unsigned char>(first)) != 0 || first == '.' || first == '+';
    return !(numeric && looksLikeNumberOrDate(s));
}

/// Literal block scalar for `text` (which contains a newline), whose lines are indented by
/// `indent` spaces. The header is `|`, `|-` or `|+` by trailing newline count, with an
/// indentation indicator when the first non-empty line starts with a space.
std::string literalBlock(const std::string& text, int indent) {
    std::size_t end = text.size();
    while (end > 0 && text[end - 1] == '\n') {
        --end;
    }
    const std::size_t trailing = text.size() - end;
    const std::string body = text.substr(0, end);
    const std::string pad(static_cast<std::size_t>(indent), ' ');

    std::string out = "|";
    const auto firstContent = body.find_first_not_of('\n');
    if (firstContent != std::string::npos && body[firstContent] == ' ') {
        out += '2';
    }
    out += trailing == 0 ? "-" : (trailing == 1 ? "" : "+");
    out += '\n';
    std::size_t pos = 0;
    while (pos <= body.size()) {
        const auto nl = body.find('\n', pos);
        const auto lineEnd = nl == std::string::npos ? body.size() : nl;
        if (lineEnd > pos) {
            out += pad;
            out.append(body, pos, lineEnd - pos);
        }
        out += '\n';
        if (nl == std::string::npos) {
            break;
        }
        pos = nl + 1;
    }
    for (std::size_t i = 1; i < trailing; ++i) {
        out += '\n';
    }
    return out;
}

/// True when the literal block form of `text` parses back to exactly `text`.
bool blockRoundTrips(const std::string& text) {
    try {
        const YAML::Node n = YAML::Load("k: " + literalBlock(text, 2) + "z: 1\n")["k"];
        return n.IsScalar() && n.Scalar() == text;
    } catch (const YAML::Exception&) {
        return false;
    }
}

/// The scalar as written after `key:` (leading space included, trailing newline included).
/// `indent` is the column of the key; block content goes 2 columns deeper. The choice is
/// verified by parsing it back, falling back to a double-quoted scalar.
std::string scalarValue(const std::string& text, int indent) {
    const bool multiline = text.find('\n') != std::string::npos;
    const bool blockable =
        multiline && text.find("\xEF\xBB\xBF") == std::string::npos &&
        std::ranges::none_of(text, [](char c) {
            return c != '\n' && c != '\t' && isControl(static_cast<unsigned char>(c));
        });
    if (blockable && blockRoundTrips(text)) {
        return " " + literalBlock(text, indent + 2);
    }
    if (!multiline && isPlainSafe(text)) {
        return " " + text + "\n";
    }
    return " " + doubleQuoted(text) + "\n";
}

void emitKey(std::string& out, int indent, const char* key, const std::string& text) {
    out.append(static_cast<std::size_t>(indent), ' ');
    out += key;
    out += ':';
    out += scalarValue(text, indent);
}

void emitOrder(std::string& out, const std::vector<std::string>& order) {
    if (order.empty()) {
        return;
    }
    out += "order:\n";
    for (const auto& slug : order) {
        out += "  - ";
        out +=
            slug.find('\n') == std::string::npos && isPlainSafe(slug) ? slug : doubleQuoted(slug);
        out += '\n';
    }
}

const char* kindName(BodyKind kind) {
    switch (kind) {
    case BodyKind::Json:
        return "json";
    case BodyKind::Raw:
        return "raw";
    case BodyKind::None:
    case BodyKind::Form:
    case BodyKind::Multipart:
    case BodyKind::File:
        break;
    }
    return "none";
}

// ---- reading ----------------------------------------------------------------------------

/// " (line N)" for a node with a known position, else "".
std::string lineSuffix(const YAML::Node& n) {
    const YAML::Mark mark = n.Mark();
    return mark.is_null() ? "" : " (line " + std::to_string(mark.line + 1) + ")";
}

/// The text "<where>: <what> (line N)" of a format error; `where` names the parent key path.
std::string problem(const std::string& where, const char* what, const YAML::Node& at) {
    return where + ": " + what + lineSuffix(at);
}

/// Reads `key` as text; absent or null yields `fallback`. `parent` prefixes the key in errors
/// (for example `headers[1].`).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): `fallback` then `parent`, both text
std::string readText(const YAML::Node& map, const char* key, std::string fallback,
                     const std::string& parent = "") {
    const YAML::Node n = map[key];
    if (!n.IsDefined() || n.IsNull()) {
        return fallback;
    }
    if (!n.IsScalar()) {
        throw FormatError(problem(parent + key, "expected text", n));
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
        throw FormatError(problem(
            key, type == YAML::NodeType::Sequence ? "expected a list" : "expected a map", n));
    }
    return n;
}

std::vector<std::string> readOrder(const YAML::Node& map) {
    std::vector<std::string> order;
    const YAML::Node seq = readContainer(map, "order", YAML::NodeType::Sequence);
    if (seq.IsDefined()) {
        for (std::size_t i = 0; i < seq.size(); ++i) {
            const YAML::Node item = seq[i];
            if (!item.IsScalar()) {
                throw FormatError(
                    problem("order[" + std::to_string(i) + "]", "expected text", item));
            }
            order.push_back(item.Scalar());
        }
    }
    return order;
}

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
    const YAML::Node enabled = n["enabled"];
    if (enabled.IsDefined() && !enabled.IsNull()) {
        bool value = true;
        if (!enabled.IsScalar() || !YAML::convert<bool>::decode(enabled, value)) {
            throw FormatError(problem(where + ".enabled", "expected true or false", enabled));
        }
        h.enabled = value;
    }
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
    } else {
        throw FormatError(problem("body.kind", "expected none, json or raw", n["kind"]));
    }
    b.contentType = readText(n, "contentType", "", "body.");
    b.text = readText(n, "text", "", "body.");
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
    if (body.kind != BodyKind::None || !body.text.empty() || !body.contentType.empty()) {
        out += "body:\n  kind: ";
        out += kindName(body.kind);
        out += '\n';
        if (!body.contentType.empty()) {
            emitKey(out, 2, "contentType", body.contentType);
        }
        if (!body.text.empty()) {
            emitKey(out, 2, "text", body.text);
        }
    }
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
        return item;
    });
}

std::string writeFolderYaml(const core::Folder& folder) {
    std::string out;
    emitKey(out, 0, "name", folder.name);
    emitOrder(out, folder.order);
    return out;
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
    std::string out = "version: " + std::to_string(kFormatVersion) + "\n";
    emitKey(out, 0, "name", collection.name);
    emitOrder(out, collection.root.order);
    return out;
}

Parsed<core::Collection> parseCollectionYaml(std::string_view yaml) {
    return guarded<core::Collection>([&] {
        const YAML::Node root = loadMap(yaml);
        checkVersion(root["version"]);
        core::Collection c;
        c.name = readText(root, "name", "");
        c.root.order = readOrder(root);
        return c;
    });
}

} // namespace mr::storage
