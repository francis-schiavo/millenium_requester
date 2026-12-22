#include <mr/core/json_format.h>
#include <nlohmann/json.hpp>

namespace mr::core {

std::optional<std::string> prettyPrintJson(std::string_view text) {
    return prettyPrintJson(text, kMaxPrettyPrintBytes);
}

std::optional<std::string> prettyPrintJson(std::string_view text, std::size_t maxBytes) {
    if (text.size() > maxBytes) {
        return std::nullopt;
    }
    const auto parsed = nlohmann::ordered_json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (parsed.is_discarded()) {
        return std::nullopt;
    }
    return parsed.dump(2);
}

} // namespace mr::core
