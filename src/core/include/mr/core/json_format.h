#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace mr::core {

/// Largest input, in bytes, that `prettyPrintJson` will attempt to format.
inline constexpr std::size_t kMaxPrettyPrintBytes = std::size_t{2} * 1024 * 1024;

/// Deepest nesting of arrays and objects that `prettyPrintJson` (and every other parse of JSON
/// from outside the app) accepts. nlohmann/json parses, copies and dumps recursively, so deeper
/// input could overflow the stack; real data never comes near it.
inline constexpr int kMaxJsonDepth = 256;

/// Whether the arrays and objects in @p text nest at most @p maxDepth levels (`[]` is one level).
/// Brackets inside strings (escaped quotes included) do not count; nothing else is checked, so
/// call it before handing untrusted text to nlohmann/json. One pass, no recursion.
bool jsonNestingWithin(std::string_view text, int maxDepth);

/// Pretty prints `text` as JSON with 2-space indentation, preserving key
/// order. Returns `std::nullopt` when `text` is not valid JSON, nests deeper than
/// `kMaxJsonDepth` or is larger than `kMaxPrettyPrintBytes`.
std::optional<std::string> prettyPrintJson(std::string_view text);

/// Like `prettyPrintJson(text)` with another size limit: returns `std::nullopt` when `text` is
/// larger than `maxBytes`. For callers that run it off the UI thread after the user asked for it.
std::optional<std::string> prettyPrintJson(std::string_view text, std::size_t maxBytes);

} // namespace mr::core
