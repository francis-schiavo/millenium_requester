#pragma once

#include <cstddef>
#include <mr/core/collection.h>
#include <mr/openapi/spec.h>
#include <vector>

namespace mr::openapi {

/// A collection built from a spec, with what could not be mapped.
struct ImportResult {
    /// The collection: folders per tag, requests per operation, variables and environments.
    core::Collection collection;
    /// Parameters, schemes or references that were skipped or only partly mapped.
    std::vector<Problem> warnings;
    /// Number of operations turned into requests.
    std::size_t operations = 0;
};

/// Maps a loaded OpenAPI 3.0/3.1 @p spec to a collection: one folder per first tag, one request
/// per operation, `{{variable}}` placeholders for parameters and credentials (secret variables
/// without stored value), `servers` as `base_url` and environments. Never runs scripts and leaves
/// every script empty. `collection.name` is `info.title`, else the main file stem.
ImportResult importSpec(const Spec& spec);

} // namespace mr::openapi
