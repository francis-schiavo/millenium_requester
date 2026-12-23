#include "format_internal.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string_view>

namespace mr::storage::detail {
namespace {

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
    // Appending to " " (not `" " + std::string&&`) avoids a GCC 12 -O3 -Wrestrict false positive.
    std::string result(" ");
    if (blockable && blockRoundTrips(text)) {
        result += literalBlock(text, indent + 2);
        return result;
    }
    result += (!multiline && isPlainSafe(text)) ? text : doubleQuoted(text);
    result += '\n';
    return result;
}

/// " (line N)" for a node with a known position, else "".
std::string lineSuffix(const YAML::Node& n) {
    const YAML::Mark mark = n.Mark();
    return mark.is_null() ? "" : " (line " + std::to_string(mark.line + 1) + ")";
}

} // namespace

void emitKey(std::string& out, int indent, const char* key, const std::string& text) {
    out.append(static_cast<std::size_t>(indent), ' ');
    out += key;
    out += ':';
    out += scalarValue(text, indent);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): `key` then `text`, both text
void emitKeyText(std::string& out, int indent, const std::string& key, const std::string& text) {
    out.append(static_cast<std::size_t>(indent), ' ');
    out += isPlainSafe(key) && key.find(':') == std::string::npos ? key : doubleQuoted(key);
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

/// The text "<where>: <what> (line N)" of a format error; `where` names the parent key path.
std::string problem(const std::string& where, const char* what, const YAML::Node& at) {
    return where + ": " + what + lineSuffix(at);
}

/// Reads `key` as text; absent or null yields `fallback`. `parent` prefixes the key in errors
/// (for example `headers[1].`).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): `fallback` then `parent`, both text
std::string readText(const YAML::Node& map, const char* key, std::string fallback,
                     const std::string& parent) {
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

} // namespace mr::storage::detail
