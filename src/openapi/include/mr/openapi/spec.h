#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mr::openapi {

/// Order-preserving JSON tree used for every spec file.
using Json = nlohmann::ordered_json;

/// A non-fatal finding while loading or resolving a spec.
struct Problem {
    /// `<file relative to the spec folder>#<JSON pointer>`, or empty when global. `resolve` only
    /// knows the file, so it reports the bare file name; callers that know the pointer may refine
    /// it.
    std::string where;
    /// Human-readable text.
    std::string message;

    /// Member-wise equality.
    bool operator==(const Problem&) const = default;
};

/// Limits that keep a hostile or broken spec from exhausting memory or time.
struct LoadLimits {
    /// Largest file read, in bytes.
    std::uintmax_t maxFileBytes = 64ULL * 1024 * 1024;
    /// Most JSON values produced across all files of one spec (aliases count each time expanded;
    /// mapping keys are not counted, only their bytes).
    std::size_t maxNodes = 2'000'000;
    /// Most bytes of string scalars and keys produced across all files of one load, aliases
    /// expanded each time (refused with "The document expands to more than 512 MB").
    std::uintmax_t maxExpandedBytes = 512ULL * 1024 * 1024;
    /// Most bytes read across all files of one spec.
    std::uintmax_t maxTotalBytes = 256ULL * 1024 * 1024;
    /// Most files loaded (the main file included).
    std::size_t maxFiles = 256;
    /// When set (by another thread) the load stops: checked every 4,096 parse events and between
    /// files; `loadSpec` then returns the error "Cancelled". Must outlive the load.
    const std::atomic<bool>* cancel = nullptr;
};

/// A loaded spec: the main file and every relative file it references.
struct Spec {
    /// Folder of the main file; relative `$ref` files must stay inside it.
    std::filesystem::path folder;
    /// Main file name, a key of `files`.
    std::string mainFile;
    /// Parsed files keyed by path relative to `folder` (generic `/` separators).
    std::map<std::string, Json, std::less<>> files;
    /// The `openapi` value (`3.0.x` or `3.1.x`).
    std::string version;
    /// Accepted file keys of the file `$ref`s met while loading, by (referring file, ref file);
    /// nullopt: refused. Lets `resolve` skip the file system for known refs.
    std::map<std::pair<std::string, std::string>, std::optional<std::string>> refKeys;
    /// For a key of `files`, the path as the first `$ref` to it wrote it (relative to `folder`,
    /// `/` separators). It differs from the key only on Windows, where keys are ASCII lower-cased
    /// so that names differing only in letter case load once; warnings show this name.
    std::map<std::string, std::string, std::less<>> writtenNames;
};

/// The name of the file with key @p key as the spec wrote it (`Spec::writtenNames`), or @p key
/// itself when it has none (the main file, or a key not met while loading).
const std::string& writtenName(const Spec& spec, const std::string& key);

/// Outcome of `loadSpec`.
struct LoadResult {
    /// The spec, or nullopt when `error` is set.
    std::optional<Spec> spec;
    /// Why the main file was refused; empty on success.
    std::string error;
    /// Problems with referenced files; the spec is still usable.
    std::vector<Problem> warnings;
};

/// Reads @p file (YAML or JSON) and, eagerly, every relative file referenced by a `$ref`
/// (transitively, up to `limits.maxFiles`). A referenced file that cannot be loaded is a warning.
/// URL refs, absolute paths, paths escaping the spec folder and symlinks are never opened.
/// When `limits.cancel` is set meanwhile, the load stops and the error is "Cancelled".
LoadResult loadSpec(const std::filesystem::path& file, const LoadLimits& limits = {});

/// A resolved node and the file (key of `Spec::files`) it lives in.
struct Resolved {
    /// The target node; nullptr when it cannot be resolved.
    const Json* node = nullptr;
    /// File holding `node`.
    std::string file;
};

/// Follows `$ref` chains from @p node (which lives in @p file) up to 64 hops. Returns
/// `{&node, file}` when @p node has no `$ref`; `node == nullptr` plus a warning in @p warnings when
/// the ref is a URL, leaves the spec folder, is not found, or is part of a cycle.
Resolved resolve(const Spec& spec, const Json& node, const std::string& file,
                 std::vector<Problem>& warnings);

} // namespace mr::openapi
