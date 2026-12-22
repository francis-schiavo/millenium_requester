#pragma once

#include <cstddef>
#include <mr/openapi/spec.h>
#include <string>

namespace mr::openapi::detail {

/// Counts the JSON values produced so far against a limit.
struct NodeBudget {
    /// Values produced so far.
    std::size_t used = 0;
    /// Most values allowed.
    std::size_t max = 0;
};

/// Parses the first YAML (or JSON) document of @p text straight into @p out, charging every value
/// (aliases and anchored copies included) to @p budget as it is produced, so a hostile file stops
/// at the first value past the limit instead of after a full tree is built. Nesting beyond 1,000
/// levels counts as too large. Duplicate mapping keys: the last one wins, at the first one's place.
/// Returns false with @p error set (the user-facing text) on failure.
bool parseToJson(const std::string& text, Json& out, NodeBudget& budget, std::string& error);

} // namespace mr::openapi::detail
