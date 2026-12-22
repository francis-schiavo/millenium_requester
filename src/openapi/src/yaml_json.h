#pragma once

#include <cstddef>
#include <mr/openapi/spec.h>
#include <yaml-cpp/yaml.h>

namespace mr::openapi::detail {

/// Counts the JSON values produced so far against a limit.
struct NodeBudget {
    /// Values produced so far.
    std::size_t used = 0;
    /// Most values allowed.
    std::size_t max = 0;
};

/// Converts @p node to JSON, expanding aliases and charging every produced value to @p budget.
/// Returns false (output unspecified) when the budget or the nesting limit is exceeded.
bool yamlToJson(const YAML::Node& node, Json& out, NodeBudget& budget);

} // namespace mr::openapi::detail
