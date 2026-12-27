#include "format_internal.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace mr::storage::detail {
namespace {

bool isControl(unsigned char c) { return c < 0x20 || c == 0x7f; }

/// Length of the well-formed UTF-8 sequence starting at `text[i]` (1 to 4) with its code point
/// in `cp`, or 0 when the bytes there are not valid UTF-8 (overlong forms, surrogates and code
/// points above U+10FFFF included).
std::size_t utf8Sequence(std::string_view text, std::size_t i, char32_t& cp) {
    const auto c = static_cast<unsigned char>(text[i]);
    std::size_t len = 0;
    if (c < 0x80) {
        cp = c;
        return 1;
    }
    if ((c & 0xE0) == 0xC0) {
        len = 2;
        cp = c & 0x1FU;
    } else if ((c & 0xF0) == 0xE0) {
        len = 3;
        cp = c & 0x0FU;
    } else if ((c & 0xF8) == 0xF0) {
        len = 4;
        cp = c & 0x07U;
    } else {
        return 0;
    }
    if (i + len > text.size()) {
        return 0;
    }
    for (std::size_t k = 1; k < len; ++k) {
        const auto cc = static_cast<unsigned char>(text[i + k]);
        if ((cc & 0xC0) != 0x80) {
            return 0;
        }
        cp = (cp << 6U) | (cc & 0x3FU);
    }
    const char32_t minimum = len == 2 ? 0x80 : (len == 3 ? 0x800 : 0x10000);
    if (cp < minimum || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        return 0;
    }
    return len;
}

/// Code points written as `\uXXXX` in a double-quoted scalar: NEL, LINE SEPARATOR and PARAGRAPH
/// SEPARATOR (YAML 1.1 tools read them as line breaks) and the byte-order mark.
bool isEscapedCodePoint(char32_t cp) {
    return cp == 0x85 || cp == 0x2028 || cp == 0x2029 || cp == 0xFEFF;
}

/// True when `text` is valid UTF-8 and holds none of the code points of `isEscapedCodePoint`:
/// only then may it be written as a plain or block scalar. No save warning is given for the
/// other case, because text that comes from the UI is always valid UTF-8; invalid bytes only
/// come from hand-edited or generated files and are written as U+FFFD.
bool isCleanUtf8(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        char32_t cp = 0;
        const std::size_t len = utf8Sequence(text, i, cp);
        if (len == 0 || isEscapedCodePoint(cp)) {
            return false;
        }
        i += len;
    }
    return true;
}

/// Double-quoted scalar with escapes. Represents valid UTF-8 `text` exactly; each byte that is
/// not part of a valid UTF-8 sequence is written as U+FFFD, so the output is always valid UTF-8.
/// The replacement is per byte (a truncated `\xE2\x80` gives two U+FFFD, an overlong `\xC0\xAF`
/// two, a surrogate `\xED\xA0\x80` three), not Unicode's "maximal subpart" practice: decided to
/// keep it, as `docs/file-format.md` documents.
std::string doubleQuoted(const std::string& text) {
    std::string out = "\"";
    static constexpr std::string_view kHex = "0123456789ABCDEF";
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c >= 0x80) {
            char32_t cp = 0;
            const std::size_t len = utf8Sequence(text, i, cp);
            if (len == 0) {
                out += "\xEF\xBF\xBD"; // U+FFFD REPLACEMENT CHARACTER
                ++i;
            } else if (isEscapedCodePoint(cp)) {
                out += "\\u";
                for (int shift = 12; shift >= 0; shift -= 4) {
                    out += kHex[(cp >> static_cast<unsigned>(shift)) & 0xFU];
                }
                i += len;
            } else {
                out.append(text, i, len);
                i += len;
            }
            continue;
        }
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
        } else {
            out += static_cast<char>(c);
        }
        ++i;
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
        s.find(": ") != std::string::npos || s.find(" #") != std::string::npos || !isCleanUtf8(s)) {
        return false;
    }
    std::string lower = s;
    std::ranges::transform(lower, lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    // `y`, `n`, `on`, `off`, `yes` and `no` stay quoted even though yaml-cpp (YAML 1.2) reads
    // them as text: YAML 1.1 tools read them as booleans (decision 1 of the bug sweep design).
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
        multiline && isCleanUtf8(text) && std::ranges::none_of(text, [](char c) {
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
