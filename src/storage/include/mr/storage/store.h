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
    /// Files or folders not touched because the file on disk is unreadable (broken YAML, an
    /// unreadable script, a folder whose `folder.yaml` is broken, a symlinked folder), or, for
    /// `removeItemFiles` on a folder, files kept because they are not ours to delete. Relative
    /// to the directory, `/` separators.
    std::vector<std::filesystem::path> skipped;
};

/// Writes every file of `c` below `dir` whose content differs from what is on disk (unchanged
/// files keep their mtime). A YAML file that parses to exactly what would be written is left
/// untouched even if its text differs, so hand-written comments and layout survive until its
/// content changes. Scripts are written only when non-empty; an empty script deletes its
/// `.pre.js` / `.test.js`. Folder directories are created as needed. Nothing else is ever
/// deleted: files and folders the model does not know are left alone. A file that exists but
/// fails to parse with its parse function (hand-edited and broken, or `collection.yaml` of a
/// newer version) or cannot be read (a script) is never overwritten or deleted, and neither are
/// the scripts of an unreadable request; everything inside a folder whose `folder.yaml` is
/// unreadable is skipped. Every such skip is listed in `skipped` and makes the result
/// `ok == false` ("Not saved: <path> could not be read on disk"); everything else is still
/// written. A broken or newer `collection.yaml` fails the whole save without writing anything.
/// Two items of one folder whose file names differ only in ASCII case refuse that folder
/// ("Name clash in ...", the folder's own `folder.yaml` / `collection.yaml` is still written).
/// The directory and its `collection.yaml` must already exist (else
/// "Collection folder <dir> is no longer available"); this never creates a collection.
SaveResult saveCollection(const std::filesystem::path& dir, const core::Collection& c);

/// Creates a new collection named `name` in `dir` (which must not exist or be empty): writes
/// `collection.yaml` and a `.gitignore` containing `*.local.yaml`.
SaveResult createCollection(const std::filesystem::path& dir, const std::string& name);

/// Deletes the files of a request (`.request.yaml`, `.pre.js`, `.test.js`) or a folder. A folder
/// must contain `folder.yaml` (else an error); then only known files (`folder.yaml`,
/// `*.request.yaml`, `*.pre.js`, `*.test.js`) and sub-directories that themselves contain
/// `folder.yaml` are deleted, recursively under the same rule, and each directory is removed only
/// if it ends up empty. Anything else (notes, `*.local.yaml`, plain sub-directories, symlinks) is
/// kept and listed in `skipped`; that is not an error. `path` is relative to the root.
SaveResult removeItemFiles(const std::filesystem::path& dir, const core::ItemPath& path,
                           bool isFolder);

/// Writes `contents` to `.<name>.tmp-<random>` next to `file` and renames it over `file`.
/// The permissions of an existing `file` are copied to the temp file first. The temp file is
/// removed on failure; `error` is set and false returned. On Windows a failed rename is retried
/// up to 5 times (20, 40, ... ms apart): another process briefly holding the target open makes
/// replacing it fail with "access denied".
bool writeFileAtomically(const std::filesystem::path& file, std::string_view contents,
                         std::string& error);

} // namespace mr::storage
