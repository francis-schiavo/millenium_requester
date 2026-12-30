/// @file
/// Internal: the app's own YAML files as JSON, so tools speak the file format of
/// `docs/file-format.md`.
#pragma once

#include <nlohmann/json.hpp> // IWYU pragma: keep (json_fwd is ignored by the include check)
#include <string_view>

namespace mr::mcp {

/// Converts the YAML text the app wrote (`storage::write*Yaml`) to JSON, keys in order: a plain
/// `true`/`false` becomes a boolean and a plain integer a number; every other scalar is a string.
nlohmann::ordered_json yamlToJson(std::string_view yaml);

} // namespace mr::mcp
