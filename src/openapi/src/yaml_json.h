#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mr/openapi/spec.h>
#include <string>

namespace YAML {
class Emitter;
}

namespace mr::openapi::detail {

/// Counts the JSON values produced so far against a limit.
struct NodeBudget {
    /// Values produced so far.
    std::size_t used = 0;
    /// Most values allowed.
    std::size_t max = 0;
    /// Bytes of string scalars and keys produced so far, alias expansions included.
    std::uintmax_t bytesUsed = 0;
    /// Most such bytes allowed.
    std::uintmax_t bytesMax = 0;
    /// When set, the parse stops with the error "Cancelled"; checked every 4,096 parse events.
    const std::atomic<bool>* cancel = nullptr;
};

/// The error text for a document that expands past @p bytesMax bytes of strings:
/// `The document expands to more than <N> MB`, with N = @p bytesMax / 1 MiB.
std::string expandLimitMessage(std::uintmax_t bytesMax);

/// Parses the first YAML (or JSON) document of @p text straight into @p out, charging every value
/// (aliases and anchored copies included) to @p budget as it is produced, so a hostile file stops
/// at the first value past the limit instead of after a full tree is built. Nesting beyond 1,000
/// levels counts as too large. Duplicate mapping keys: the last one wins, at the first one's place.
/// Mapping keys are not charged as values, only their bytes. A mapping key that is an alias or a
/// collection becomes `<complex key N>` (N counts from 1 in that mapping). A top-level `openapi`
/// number is kept as its source text (a string), so `3.10` stays `"3.10"`. Running out of memory is
/// reported as an error too; so is `budget.cancel` being set ("Cancelled"). Returns false with @p
/// error set (the user-facing text) on failure.
bool parseToJson(const std::string& text, Json& out, NodeBudget& budget, std::string& error);

/// Writes the string @p raw (invalid UTF-8 replaced) as a YAML scalar: plain when it reads back as
/// itself, else double-quoted. Non-characters (U+FDD0–U+FDEF and U+xFFFE, U+xFFFF), which yaml-cpp
/// would turn into U+FFFD, are written as `\u`/`\U` escapes: @p marker is a text that occurs in no
/// string of the document; each non-character is first written as @p marker plus 8 hex digits,
/// which `toYaml` rewrites to the escape.
void emitString(YAML::Emitter& out, const std::string& raw, const std::string& marker);

/// Writes @p v to @p out as block YAML (see `emitString` for @p marker).
void emitYaml(YAML::Emitter& out, const Json& v, const std::string& marker);

/// Test only: how many times `toYaml` has made a full JSON copy (a `dump`) of the document it
/// writes. Never set by production code.
inline std::atomic<std::size_t> toYamlDocumentDumps{0};

/// @p doc as YAML text without a final newline. Sets @p error to the emitter's message when it
/// failed (the text is then partial); leaves it empty otherwise. Every string survives a re-read
/// byte for byte, non-characters included.
std::string toYaml(const Json& doc, std::string& error);

} // namespace mr::openapi::detail
