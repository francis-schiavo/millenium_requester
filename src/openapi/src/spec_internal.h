#pragma once

#include <atomic>
#include <cstddef>

namespace mr::openapi::detail {

/// Test-only counter: how many times the loader computed the file key of a `$ref` (`safeKey`).
/// Each distinct (referring file, ref text) pair must cost exactly one call, in `loadSpec` and
/// again zero in `resolve`. Never read by production code.
inline std::atomic<std::size_t> safeKeyCalls{0};

} // namespace mr::openapi::detail
