#pragma once

#include <atomic>
#include <cstddef>
#include <mr/openapi/spec.h>
#include <string>

namespace mr::openapi::detail {

/// Test-only hook: when non-zero, the example generator throws `std::bad_alloc` on its n-th call
/// of `schema` (counted from 1 per generation), then the hook stays set. 0 (the default) is off.
/// Never set by production code.
inline std::atomic<std::size_t> throwBadAllocOnSchemaCall{0};

/// Test-only hook: when true, locating the schema for the out-of-memory warning also throws
/// `std::bad_alloc`, to prove the failure path never throws. Never set by production code.
inline std::atomic<bool> throwBadAllocInWhere{false};

/// `type` of schema @p s: the string, the first non-`"null"` entry of a type array, `"null"` for
/// `type: ["null"]`, `""` for `type: []`; without `type`, `"object"` when it has `properties`,
/// `"array"` when it has `items`, else `""`.
std::string typeOf(const Json& s);

} // namespace mr::openapi::detail
