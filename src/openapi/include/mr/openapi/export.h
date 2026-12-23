#pragma once

#include <cstdint>
#include <mr/core/collection.h>
#include <mr/openapi/spec.h>
#include <string>
#include <vector>

namespace mr::openapi {

// GCC's -Wshadow flags the scoped enumerator `Format::Json` as shadowing the `Json` alias of
// spec.h, though it is only ever named as `Format::Json`; Clang and MSVC do not warn.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wshadow"
#endif
/// Text format of an exported document.
enum class Format : std::uint8_t { Yaml, Json };
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

/// An exported OpenAPI document and what could not be mapped.
struct ExportResult {
    /// The document: YAML (block style) or JSON (2-space indent).
    std::string text;
    /// Requests skipped or only partly exported.
    std::vector<Problem> warnings;
};

/// Maps @p c (or the folder at @p folder; empty means the whole collection) to an OpenAPI 3.1
/// document. Folders become tags (nested folders flatten into their top-level folder), requests
/// become operations, `{{v}}` in a path becomes a path parameter, enabled query and header values
/// become examples, bodies become `requestBody` examples and the effective auth becomes
/// `securitySchemes` plus `security`. No credential, secret or current value is ever written, only
/// stored non-secret values as examples. A request whose method is not an OpenAPI one, or whose
/// path and method repeat, is skipped with a warning.
ExportResult exportSpec(const core::Collection& c, const core::ItemPath& folder, Format format);

} // namespace mr::openapi
