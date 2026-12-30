#include "yaml_json.h"

#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <yaml-cpp/yaml.h>

namespace mr::mcp {

namespace {

nlohmann::ordered_json scalar(const YAML::Node& node) {
    const std::string& text = node.Scalar();
    if (node.Tag() != "!") { // plain: may be a boolean or a number
        if (text == "true" || text == "false") {
            return text == "true";
        }
        std::int64_t n = 0;
        const char* end = text.data() + text.size();
        if (!text.empty() && std::from_chars(text.data(), end, n).ptr == end) {
            return n;
        }
    }
    return text;
}

nlohmann::ordered_json convert(const YAML::Node& node) {
    switch (node.Type()) {
    case YAML::NodeType::Map: {
        nlohmann::ordered_json out = nlohmann::ordered_json::object();
        for (const auto& kv : node) {
            out[kv.first.as<std::string>()] = convert(kv.second);
        }
        return out;
    }
    case YAML::NodeType::Sequence: {
        nlohmann::ordered_json out = nlohmann::ordered_json::array();
        for (const auto& item : node) {
            out.push_back(convert(item));
        }
        return out;
    }
    case YAML::NodeType::Scalar:
        return scalar(node);
    default:
        return nullptr;
    }
}

} // namespace

nlohmann::ordered_json yamlToJson(std::string_view yaml) {
    return convert(YAML::Load(std::string(yaml)));
}

} // namespace mr::mcp
