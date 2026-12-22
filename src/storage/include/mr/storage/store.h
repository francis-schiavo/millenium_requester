#pragma once

#include <filesystem>
#include <mr/core/collection.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mr::storage {

/// Result of loading a collection directory.
struct LoadResult {
    /// The collection, or empty when `error` is set.
    std::optional<core::Collection> collection;
    /// One-line reason the collection could not be opened.
    std::string error;
    /// "Skipped <relative path>: <parse error>" for each file that was left out.
    std::vector<std::string> warnings;
    /// Files that failed to parse, relative to the collection directory (`/` separators).
    std::vector<std::filesystem::path> unreadable;
};

/// Loads the collection in `dir`. Fails when there is no `collection.yaml` or its version is
/// newer than `kFormatVersion`. A request file or `folder.yaml` that cannot be parsed is skipped
/// (a bad `folder.yaml` skips the whole folder), listed in `unreadable` and named in a warning.
/// Sub-directories without `folder.yaml` are ignored. Script files are read as raw bytes.
LoadResult loadCollection(const std::filesystem::path& dir);

/// Result of a write or delete operation.
struct SaveResult {
    /// False when something could not be written or deleted; see `error`.
    bool ok = true;
    /// One-line description of the first failure.
    std::string error;
    /// Files written (created or changed), relative to the directory, `/` separators.
    std::vector<std::filesystem::path> written;
};

/// Writes every file of `c` below `dir` whose content differs from what is on disk (unchanged
/// files keep their mtime). Scripts are written only when non-empty; an empty script deletes its
/// `.pre.js` / `.test.js`. Folder directories are created as needed. Nothing else is ever
/// deleted: files and folders the model does not know are left alone. A file that exists but
/// fails to parse with its parse function (hand-edited and broken, or `collection.yaml` of a
/// newer version) is never overwritten, and neither are its scripts; everything inside a folder
/// whose `folder.yaml` is unreadable is skipped. A skipped `collection.yaml` makes the whole
/// save fail with `ok == false`.
SaveResult saveCollection(const std::filesystem::path& dir, const core::Collection& c);

/// Creates a new collection named `name` in `dir` (which must not exist or be empty): writes
/// `collection.yaml` and a `.gitignore` containing `*.local.yaml`.
SaveResult createCollection(const std::filesystem::path& dir, const std::string& name);

/// Deletes the files of a request (`.request.yaml`, `.pre.js`, `.test.js`) or, for a folder, its
/// directory recursively, but only if it contains `folder.yaml`. `path` is relative to the root.
SaveResult removeItemFiles(const std::filesystem::path& dir, const core::ItemPath& path,
                           bool isFolder);

/// Writes `contents` to `.<name>.tmp-<random>` next to `file` and renames it over `file`.
/// The temp file is removed on failure; `error` is set and false returned.
bool writeFileAtomically(const std::filesystem::path& file, std::string_view contents,
                         std::string& error);

} // namespace mr::storage
