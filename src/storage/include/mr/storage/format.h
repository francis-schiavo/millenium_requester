#pragma once

#include <mr/core/collection.h>
#include <mr/core/environment.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mr::storage {

/// Version of the on-disk format written to `collection.yaml`.
inline constexpr int kFormatVersion = 1;

/// Result of parsing a file: a value, or a one-line `error` when `value` is empty.
template <class T> struct Parsed {
    std::optional<T> value;
    std::string error;
};

/// Serialises a request (name, method, url, headers, body, auth, options; not scripts) as YAML.
/// Keys at their default are omitted.
/// The output is deterministic, uses `\n` only and ends with a newline.
std::string writeRequestYaml(const core::RequestItem& item);

/// Parses a request file. A missing `name` becomes `slug`, a missing `method` becomes `GET`,
/// unknown keys are ignored. Syntax errors and wrong types set `error` (with "line N: " when
/// the position is known).
Parsed<core::RequestItem> parseRequestYaml(std::string_view yaml, std::string slug);

/// Serialises a folder's `name`, `auth`, `defaults` and `order` (not its children) as YAML.
std::string writeFolderYaml(const core::Folder& folder);

/// Parses a `folder.yaml`; the returned folder has no children, only name, auth, defaults and
/// order.
Parsed<core::Folder> parseFolderYaml(std::string_view yaml, std::string slug);

/// Serialises `version`, `name`, `auth`, `defaults`, `variables` and the root `order` of a
/// collection as YAML. A secret variable is written without a value.
std::string writeCollectionYaml(const core::Collection& collection);

/// Parses a `collection.yaml`. A missing `version` means 1; a version above `kFormatVersion`
/// is refused with "This collection was saved by a newer version of Millenium Requester".
/// Variables are read as in `parseEnvironmentYaml`, including `ignoredSecrets`.
Parsed<core::Collection> parseCollectionYaml(std::string_view yaml,
                                             std::vector<std::string>* ignoredSecrets = nullptr);

/// Serialises `version`, `name` and `variables` of an environment (not its slug) as YAML. A
/// secret variable has no `value`; `value` is also omitted when empty.
std::string writeEnvironmentYaml(const core::Environment& env);

/// Parses `environments/<slug>.yaml`; a missing `name` becomes `slug`. A `value` on a secret
/// variable is ignored and the variable's name appended to `ignoredSecrets` when not null.
Parsed<core::Environment> parseEnvironmentYaml(std::string_view yaml, std::string slug,
                                               std::vector<std::string>* ignoredSecrets = nullptr);

/// Serialises a local file (`collection.local.yaml`, `environments/<slug>.local.yaml`):
/// `version` and `values`, sorted by name; `values` is omitted when empty.
std::string writeLocalYaml(const core::LocalValues& values);

/// Parses a local file. Scalar values of any type are read as their text.
Parsed<core::LocalValues> parseLocalYaml(std::string_view yaml);

/// Serialises `globals.yaml`: `version`, `variables` and `values` (current values).
std::string writeGlobalsYaml(const core::Globals& globals);

/// Parses `globals.yaml`; secrets are handled as in `parseEnvironmentYaml`.
Parsed<core::Globals> parseGlobalsYaml(std::string_view yaml,
                                       std::vector<std::string>* ignoredSecrets = nullptr);

} // namespace mr::storage
