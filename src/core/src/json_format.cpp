#include <cstddef>
#include <mr/core/json_format.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace mr::core {

bool jsonNestingWithin(std::string_view text, int maxDepth) {
    int depth = 0;
    bool inString = false;
    bool escaped = false;
    for (const char ch : text) {
        if (inString) {
            if (escaped) {
                escaped = false;
            } else if (ch == '\\') {
                escaped = true;
            } else if (ch == '"') {
                inString = false;
            }
        } else if (ch == '"') {
            inString = true;
        } else if (ch == '[' || ch == '{') {
            if (++depth > maxDepth) {
                return false;
            }
        } else if ((ch == ']' || ch == '}') && depth > 0) {
            --depth;
        }
    }
    return true;
}

std::optional<std::string> prettyPrintJson(std::string_view text) {
    return prettyPrintJson(text, kMaxPrettyPrintBytes);
}

std::optional<std::string> prettyPrintJson(std::string_view text, std::size_t maxBytes) {
    if (text.size() > maxBytes || !jsonNestingWithin(text, kMaxJsonDepth)) {
        return std::nullopt;
    }
    const auto parsed = nlohmann::ordered_json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (parsed.is_discarded()) {
        return std::nullopt;
    }
    return parsed.dump(2);
}

} // namespace mr::core
