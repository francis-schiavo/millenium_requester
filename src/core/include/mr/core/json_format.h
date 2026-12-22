#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace mr::core {

/// Largest input, in bytes, that `prettyPrintJson` will attempt to format.
inline constexpr std::size_t kMaxPrettyPrintBytes = std::size_t{2} * 1024 * 1024;

/// Pretty prints `text` as JSON with 2-space indentation, preserving key
/// order. Returns `std::nullopt` when `text` is not valid JSON or is larger
/// than `kMaxPrettyPrintBytes`.
std::optional<std::string> prettyPrintJson(std::string_view text);

/// Like `prettyPrintJson(text)` with another size limit: returns `std::nullopt` when `text` is
/// larger than `maxBytes`. For callers that run it off the UI thread after the user asked for it.
std::optional<std::string> prettyPrintJson(std::string_view text, std::size_t maxBytes);

} // namespace mr::core
