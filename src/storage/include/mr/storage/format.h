#pragma once

#include <mr/core/collection.h>
#include <optional>
#include <string>
#include <string_view>

namespace mr::storage {

/// Version of the on-disk format written to `collection.yaml`.
inline constexpr int kFormatVersion = 1;

/// Result of parsing a file: a value, or a one-line `error` when `value` is empty.
template <class T> struct Parsed {
    std::optional<T> value;
    std::string error;
};

/// Serialises a request (name, method, url, headers, body; not scripts) as YAML.
/// The output is deterministic, uses `\n` only and ends with a newline.
std::string writeRequestYaml(const core::RequestItem& item);

/// Parses a request file. A missing `name` becomes `slug`, a missing `method` becomes `GET`,
/// unknown keys are ignored. Syntax errors and wrong types set `error` (with "line N: " when
/// the position is known).
Parsed<core::RequestItem> parseRequestYaml(std::string_view yaml, std::string slug);

/// Serialises a folder's `name` and `order` (not its children) as YAML.
std::string writeFolderYaml(const core::Folder& folder);

/// Parses a `folder.yaml`; the returned folder has no children, only name and order.
Parsed<core::Folder> parseFolderYaml(std::string_view yaml, std::string slug);

/// Serialises `version`, `name` and the root `order` of a collection as YAML.
std::string writeCollectionYaml(const core::Collection& collection);

/// Parses a `collection.yaml`. A missing `version` means 1; a version above `kFormatVersion`
/// is refused with "This collection was saved by a newer version of Millenium Requester".
Parsed<core::Collection> parseCollectionYaml(std::string_view yaml);

} // namespace mr::storage
