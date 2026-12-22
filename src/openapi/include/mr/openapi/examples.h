#pragma once

#include <cstddef>
#include <mr/openapi/spec.h>
#include <string>
#include <vector>

namespace mr::openapi {

/// Bounds on example generation so a hostile or recursive schema stays small.
struct ExampleLimits {
    /// Deepest structural nesting (objects and arrays) generated; deeper values become null.
    int maxDepth = 8;
    /// Most values generated for one example; past it the rest are null and a warning is added.
    std::size_t maxValues = 10'000;
};

/// Example for an OpenAPI media type object @p mediaType living in @p file: its `example`, else the
/// `value` of its first `examples` entry (a `$ref` is followed), else one generated from `schema`.
/// Null when there is nothing to go on. Problems are appended to @p warnings.
Json exampleForMedia(const Spec& spec, const Json& mediaType, const std::string& file,
                     std::vector<Problem>& warnings, const ExampleLimits& limits = {});

/// Example for @p schema living in @p file: `example`, first `examples`, `default`, `const`, first
/// `enum`, else generated from the types (`allOf` merged, first `oneOf`/`anyOf`). A `$ref` already
/// being expanded, or nesting past `limits.maxDepth`, gives null. Problems go to @p warnings.
Json exampleForSchema(const Spec& spec, const Json& schema, const std::string& file,
                      std::vector<Problem>& warnings, const ExampleLimits& limits = {});

} // namespace mr::openapi
