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
/// (a bad `folder.yaml` skips the whole folder), listed in `unreadable` and named in a warning;
/// so is a request whose slug equals a sibling folder's, ASCII case-insensitively ("Skipped
/// <file>: name clash with folder <slug>").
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
/// `.pre.js` / `.test.js` if the request file existed before this save (a script next to a new
/// request is the user's). Folder directories are created as needed, but `folder.yaml` is never
/// written into an existing non-empty directory that has none ("<dir> is not a folder of this
/// collection any more; restore its folder.yaml to save its requests", listed in `skipped`).
/// Nothing else is ever deleted: files and folders the model does not know are left alone. A file
/// that exists but fails to parse with its parse function (hand-edited and broken, or
/// `collection.yaml` of a newer version) or cannot be read (a script) is never overwritten or
/// deleted, and neither are the scripts of an unreadable request; everything inside a folder whose
/// `folder.yaml` is unreadable is skipped. Every such skip is listed in `skipped` and makes the
/// result `ok == false` ("Not saved: <path> could not be read on disk"); everything else is still
/// written. A broken or newer `collection.yaml` fails the whole save without writing anything.
/// Two items of one folder whose file names differ only in ASCII case refuse that folder
/// ("Name clash in ...", the folder's own `folder.yaml` / `collection.yaml` is still written).
/// The directory and its `collection.yaml` must already exist (else
/// "Collection folder <dir> is no longer available"); this never creates a collection.
SaveResult saveCollection(const std::filesystem::path& dir, const core::Collection& c);

/// Creates a new collection named `name` in `dir` (which must not exist or be empty): writes
/// `collection.yaml` and a `.gitignore` containing `*.local.yaml`.
SaveResult createCollection(const std::filesystem::path& dir, const std::string& name);

/// Deletes what `loadCollection` takes in for a request or a folder, nothing else. A request:
/// its `.request.yaml`, `.pre.js` and `.test.js`, only if the request file parses, its scripts
/// can be read and no sibling folder has its name (else all are kept and listed). A folder must
/// contain a `folder.yaml` that parses (else an error); then its `folder.yaml`, the requests it
/// loads with their scripts, and sub-folders under the same rule are deleted, and each directory
/// is removed only if it ends up empty. Anything else (files that do not parse, stray scripts,
/// notes, `*.local.yaml`, plain sub-directories, sub-folders whose `folder.yaml` does not parse,
/// symlinks) is kept and listed in `skipped`; that is not an error. `path` is relative to the
/// root.
SaveResult removeItemFiles(const std::filesystem::path& dir, const core::ItemPath& path,
                           bool isFolder);

/// Every name in use in `folderDir`, ASCII lower-cased: the slug of each `*.request.yaml`,
/// `*.pre.js` and `*.test.js`, and the full name of every other entry (directories, notes,
/// `folder.yaml`, ...). The entries of `except` (its request and script files and a directory
/// of that exact name) are left out, so an item being renamed does not block itself. Empty
/// when the folder does not exist. A new slug must avoid all of these, so the app never adopts
/// or overwrites a file it did not write.
std::vector<std::string> namesInUse(const std::filesystem::path& folderDir,
                                    std::string_view except = {});

/// Renames the folder or request at `path` (relative to `dir`) to `newSlug` in the same parent
/// by renaming on disk: a folder's directory with everything in it, a request's
/// `.request.yaml`, `.pre.js` and `.test.js`. Refused when `newSlug` is in use in the parent
/// (see `namesInUse`). A rename that only changes ASCII case goes through a temporary name, so
/// it also works on case-insensitive file systems. Contents are not rewritten.
SaveResult renameItemOnDisk(const std::filesystem::path& dir, const core::ItemPath& path,
                            const std::string& newSlug, bool isFolder);

/// Writes `contents` to `.<name>.tmp-<random>` next to `file` and renames it over `file`.
/// The permissions of an existing `file` are copied to the temp file first. The temp file is
/// removed on failure; `error` is set and false returned. On Windows a failed rename is retried
/// up to 5 times (20, 40, ... ms apart): another process briefly holding the target open makes
/// replacing it fail with "access denied".
bool writeFileAtomically(const std::filesystem::path& file, std::string_view contents,
                         std::string& error);

} // namespace mr::storage
