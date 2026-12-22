#include "yaml_json.h"

#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>

namespace mr::openapi::detail {
namespace {

constexpr int kMaxDepth = 512;

bool isDigit(char c) { return c >= '0' && c <= '9'; }

bool allDigits(std::string_view s) {
    if (s.empty()) {
        return false;
    }
    for (const char c : s) {
        if (!isDigit(c)) {
            return false;
        }
    }
    return true;
}

/// Integer in base 10 (optional sign), `0o` octal or `0x` hex, per the YAML 1.2 core schema.
bool parseInt(std::string_view s, Json& out) {
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'o')) {
        std::uint64_t v = 0;
        const int base = s[1] == 'x' ? 16 : 8;
        const auto [p, ec] = std::from_chars(s.data() + 2, s.data() + s.size(), v, base);
        if (ec != std::errc{} || p != s.data() + s.size()) {
            return false;
        }
        out = v;
        return true;
    }
    bool negative = false;
    std::string_view digits = s;
    if (!digits.empty() && (digits[0] == '+' || digits[0] == '-')) {
        negative = digits[0] == '-';
        digits.remove_prefix(1);
    }
    if (!allDigits(digits)) {
        return false;
    }
    if (negative) {
        std::int64_t v = 0;
        const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
        if (ec == std::errc{} && p == s.data() + s.size()) {
            out = v;
            return true;
        }
    } else {
        std::uint64_t v = 0;
        const auto [p, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), v);
        if (ec == std::errc{} && p == digits.data() + digits.size()) {
            if (v <= static_cast<std::uint64_t>(INT64_MAX)) {
                out = static_cast<std::int64_t>(v);
            } else {
                out = v;
            }
            return true;
        }
    }
    return false; // out of 64-bit range: handled as a float by the caller
}

/// `[-+]? (digits ('.' digits*)? | '.' digits+) ([eE] [-+]? digits+)?`
bool parseFloat(std::string_view s, Json& out) {
    std::string_view t = s;
    if (!t.empty() && (t[0] == '+' || t[0] == '-')) {
        t.remove_prefix(1);
    }
    std::size_t i = 0;
    std::size_t intDigits = 0;
    while (i < t.size() && isDigit(t[i])) {
        ++i;
        ++intDigits;
    }
    std::size_t fracDigits = 0;
    if (i < t.size() && t[i] == '.') {
        ++i;
        while (i < t.size() && isDigit(t[i])) {
            ++i;
            ++fracDigits;
        }
    }
    if (intDigits == 0 && fracDigits == 0) {
        return false;
    }
    if (i < t.size() && (t[i] == 'e' || t[i] == 'E')) {
        ++i;
        if (i < t.size() && (t[i] == '+' || t[i] == '-')) {
            ++i;
        }
        std::size_t expDigits = 0;
        while (i < t.size() && isDigit(t[i])) {
            ++i;
            ++expDigits;
        }
        if (expDigits == 0) {
            return false;
        }
    }
    if (i != t.size()) {
        return false;
    }
    double v = 0;
    const char* begin = s.data() + (s[0] == '+' ? 1 : 0);
    const auto [p, ec] = std::from_chars(begin, s.data() + s.size(), v);
    if (p != s.data() + s.size() || (ec != std::errc{} && ec != std::errc::result_out_of_range)) {
        return false;
    }
    if (ec == std::errc::result_out_of_range || v > 1.7976931348623157e308 ||
        v < -1.7976931348623157e308) {
        return false; // not representable: keep the text
    }
    out = v;
    return true;
}

/// YAML 1.2 core schema resolution of a plain (unquoted) scalar.
Json plainScalar(const std::string& s) {
    if (s.empty() || s == "~" || s == "null" || s == "Null" || s == "NULL") {
        return nullptr;
    }
    if (s == "true" || s == "True" || s == "TRUE") {
        return true;
    }
    if (s == "false" || s == "False" || s == "FALSE") {
        return false;
    }
    Json v;
    if (parseInt(s, v) || parseFloat(s, v)) {
        return v;
    }
    return s; // includes .inf/.nan: JSON cannot hold them
}

Json scalarValue(const YAML::Node& n) {
    const std::string& text = n.Scalar();
    const std::string& tag = n.Tag();
    // "!" marks quoted and block scalars; an explicit !!str forces a string.
    if (tag == "!" || tag == "tag:yaml.org,2002:str" || tag == "!!str") {
        return text;
    }
    return plainScalar(text);
}

bool convert(const YAML::Node& n, Json& out, NodeBudget& budget, int depth) {
    if (++budget.used > budget.max || depth > kMaxDepth) {
        return false;
    }
    switch (n.Type()) {
    case YAML::NodeType::Scalar:
        out = scalarValue(n);
        return true;
    case YAML::NodeType::Sequence:
        out = Json::array();
        for (const auto& child : n) {
            out.emplace_back();
            if (!convert(child, out.back(), budget, depth + 1)) {
                return false;
            }
        }
        return true;
    case YAML::NodeType::Map:
        out = Json::object();
        for (const auto& kv : n) {
            std::string key;
            if (kv.first.IsScalar()) {
                key = kv.first.Scalar();
            } else if (!kv.first.IsNull()) {
                // Structured keys have no JSON form; keep one entry per distinct position.
                key = "<complex key " + std::to_string(out.size()) + ">";
            }
            if (!convert(kv.second, out[key], budget, depth + 1)) {
                return false;
            }
        }
        return true;
    case YAML::NodeType::Null:
    case YAML::NodeType::Undefined:
    default:
        out = nullptr;
        return true;
    }
}

} // namespace

bool yamlToJson(const YAML::Node& node, Json& out, NodeBudget& budget) {
    return convert(node, out, budget, 0);
}

} // namespace mr::openapi::detail
