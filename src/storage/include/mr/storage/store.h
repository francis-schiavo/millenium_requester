#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mr/core/collection.h>
#include <mr/core/environment.h>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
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
    /// Current values from `collection.local.yaml` and `environments/*.local.yaml`, including
    /// those of environments that no longer exist (orphans, kept so they are not lost), and from
    /// each loaded folder's `folder.local.yaml` (keyed by `core::folderKey`).
    core::LocalState local;
};

/// Loads the collection in `dir`, with its variables, `environments/*.yaml` (sorted by name,
/// ASCII case-insensitively) and local files. An environment file or local file that cannot be
/// parsed is skipped like a request (listed in `unreadable`, named in a warning). A `value:` on a
/// secret variable is ignored and reported once per variable in `warnings`:
/// `<file>: secret variable "<name>" has a value in a tracked file; it was ignored`. A directory
/// `environments` that has a `folder.yaml` is an ordinary user folder, not an environment store.
/// Fails when there is no `collection.yaml` or its version is
/// newer than `kFormatVersion`. A request file or `folder.yaml` that cannot be parsed is skipped
/// (a bad `folder.yaml` skips the whole folder), listed in `unreadable` and named in a warning;
/// so is a request whose slug equals a sibling folder's, ASCII case-insensitively ("Skipped
/// <file>: name clash with folder <slug>").
/// Sub-directories without `folder.yaml` are ignored. Script files are read as raw bytes.
/// Fails (no collection, nothing written) when a variable name is not snake_case
/// (`core::isValidVariableName`): names declared in `collection.yaml` and
/// `environments/<slug>.yaml` and current-value keys of the local files (orphans included);
/// `error` = "Variable names must be snake_case (lowercase letters, digits and _, starting with a
/// letter; one namespace before a colon is allowed): <name> (<file>), ...", each name once per
/// file, files relative with `/`, in the order
/// collection.yaml, collection.local.yaml, then each environment slug in order (stored file
/// before local file). The save functions treat such a file like one that cannot be parsed.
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
    /// Set (and `ok` stays true) when `saveLocal` created a local file in a collection whose
    /// `.gitignore` does not exclude `*.local.yaml`: "<path>: .gitignore does not exclude
    /// *.local.yaml; current and secret values may be committed". Empty otherwise.
    std::string warning;
};

namespace detail {
/// Files above this size keep a digest in the save cache instead of their bytes.
inline constexpr std::uintmax_t kSaveCacheKeepBytesMax = std::uintmax_t{64} * 1024;

/// What a save saw of one file: its size, modification time and bytes (or their digest), and
/// what is known about them (they parse; their canonical form, as written back by this app).
/// Internal.
struct SaveCacheEntry {
    /// File size in bytes when it was read or written.
    std::uintmax_t size = 0;
    /// Modification time when it was read or written.
    std::filesystem::file_time_type mtime;
    /// The bytes of the file when they are at most `kSaveCacheKeepBytesMax`; else empty.
    std::string contents{};
    /// The SHA-256 of the bytes when they are not kept in `contents`; else empty.
    std::string digest{};
    /// Whether the bytes parse (with the parse check of the save); unknown when empty.
    std::optional<bool> parses{};
    /// The bytes parsed and written back in this app's form, when that differs from the bytes;
    /// unknown when empty (see `canonicalIsContents`).
    std::optional<std::string> canonical{};
    /// The canonical form is the bytes themselves (`canonical` is then empty).
    bool canonicalIsContents = false;
    /// The request whose YAML is the canonical form, so an unchanged request is not written out
    /// again to be compared; unknown when empty.
    std::optional<core::RequestItem> request{};
    /// Set by `SaveCache::forget`: the next save reads the file again; what is known about the
    /// contents is kept and reused if the bytes read are the same.
    bool stale = false;
};
/// Gives the save code access to a `SaveCache`. Internal.
struct SaveCacheAccess;
} // namespace detail

/// The key under which a path is kept in lookups: `p` lexically normal (on Windows with `\`
/// separators) and without a trailing separator, as native text. Two spellings of one path ("a/b/",
/// "a//b", on Windows "a/b" and "a\b") give one key.
[[nodiscard]] std::filesystem::path::string_type pathKey(const std::filesystem::path& p);

/// Test only: how many times `pathKey` has run in this process (all threads).
[[nodiscard]] std::size_t pathKeyCallsForTest();

/// What saves saw on disk, per file: size, modification time and contents. A save skips
/// reading (and parsing) a file whose size and time still match. Not thread-safe; one per
/// open collection.
///
/// Paths are keys as given, never normalised here: pass paths in `pathKey` form. The save builds
/// its paths from its directory, so give `saveCollection` a directory in `pathKey` form (as
/// `fs::path(pathKey(dir))`) and normalise only paths that come from elsewhere (a file watcher). It
/// holds each file's bytes (a SHA-256 digest instead for a file above 64 KB), its canonical form
/// only when that differs from the bytes and, for a request, a copy of the request: about twice
/// the bytes of the small files plus about once those of the large ones (a large file whose
/// canonical form differs from its bytes, such as a hand-formatted request file, also keeps that
/// canonical form).
class SaveCache {
  public:
    /// Forgets every file (call after a rename, move or delete on disk).
    void clear();
    /// Forgets `file` (call when the file watcher reports a change of that file): the next save
    /// reads it again; if its bytes are unchanged, what was derived from them (parse result,
    /// canonical form) is reused.
    void forget(const std::filesystem::path& file);
    /// Forgets, as `forget` does, every file directly in `dir` (call when the file watcher reports
    /// a change of that directory: an entry was added, removed or replaced by a rename).
    void forgetIn(const std::filesystem::path& dir);
    /// Undoes `forget` for `file` when the size and modification time the cache recorded still
    /// match the file (call only after checking that the watcher's report was the app's own
    /// write). Reads nothing.
    void confirm(const std::filesystem::path& file);
    /// True when the cache holds bytes for `file` (read or written by a save, stale or not).
    [[nodiscard]] bool knows(const std::filesystem::path& file) const;
    /// True when the bytes the cache last saw in `file` (read by a save or written by one, also
    /// after `forget`) are exactly `bytes`: a watcher report of that file is then the app's own
    /// write.
    [[nodiscard]] bool holds(const std::filesystem::path& file, std::string_view bytes) const;
    /// How many files the last save that used this cache read from disk.
    [[nodiscard]] std::size_t filesReadLastSave() const;
    /// Test only: about how many bytes the cache holds (file bytes, canonical forms, digests and
    /// the requests it keeps, the latter counted as their YAML and script sizes).
    [[nodiscard]] std::size_t bytesHeldForTesting() const;

  private:
    friend struct detail::SaveCacheAccess;
    /// Keyed by the native text of the path (cheaper to compare than a path).
    std::unordered_map<std::filesystem::path::string_type, detail::SaveCacheEntry> files_;
    std::size_t readsLastSave_ = 0;
};

/// Writes every file of `c` (including `environments/<slug>.yaml`, never `*.local.yaml`; an
/// environment file that cannot be parsed is skipped like a request file) below `dir` whose
/// content differs from what is on disk (unchanged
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
/// With a `cache` (kept by the caller between saves of one collection), a file whose size and
/// modification time are those the cache last saw is not read again; an edit that keeps both
/// is seen only after `SaveCache::clear`. With a cache, `dir` must be in `pathKey` form (the cache
/// keys are the paths built from it).
SaveResult saveCollection(const std::filesystem::path& dir, const core::Collection& c,
                          SaveCache* cache = nullptr);

/// Writes the local (untracked) files of `local` below `dir`: `collection.local.yaml`,
/// `environments/<slug>.local.yaml` for every entry and `<folder>/folder.local.yaml` for every
/// folder entry whose directory still has a `folder.yaml` (others are skipped), only when their
/// meaning changed and never as a new empty file. Before it creates a local file it makes sure git
/// will not see it: a missing `<dir>/.gitignore` is created with `*.local.yaml`; an existing one is
/// never edited and, if no line covers the file (`*.local.yaml`, `**/*.local.yaml` or its exact
/// path), `warning` is set. A local file that cannot be parsed is not touched (listed in `skipped`,
/// `ok == false`). `saveCollection` never writes local files, and nothing is ever deleted.
SaveResult saveLocal(const std::filesystem::path& dir, const core::LocalState& local);

/// Every name in use in `<dir>/environments`, ASCII lower-cased: the stem of each `*.yaml`,
/// `*.local.yaml` and `*.request.yaml` and the full name of every other entry, plus `folder`
/// (`folder.yaml` is not an environment). A new environment slug must avoid all of these.
std::vector<std::string> environmentNamesInUse(const std::filesystem::path& dir);

/// Deletes `environments/<slug>.yaml` and `environments/<slug>.local.yaml`, nothing else (notes,
/// other environments and unknown files stay). A file is deleted only if it parses; one that
/// does not, or is not a regular file, is kept and listed in `skipped` (not an error). A missing
/// file is fine. Fails for a slug that cannot name an environment file.
SaveResult removeEnvironmentFiles(const std::filesystem::path& dir, const std::string& slug);

/// Renames `environments/<oldSlug>.yaml` and `environments/<oldSlug>.local.yaml` (when present)
/// to `<newSlug>`. Refused when `newSlug` is in use in `environments` (see
/// `environmentNamesInUse`) unless it differs from `oldSlug` only in ASCII case; such a rename
/// goes through a temporary name. If the second file cannot be renamed the first is renamed
/// back. Contents are not rewritten.
SaveResult renameEnvironmentOnDisk(const std::filesystem::path& dir, const std::string& oldSlug,
                                   const std::string& newSlug);

/// Creates a new collection named `name` in `dir` (which must not exist or be empty): writes
/// `collection.yaml` and a `.gitignore` containing `*.local.yaml`.
SaveResult createCollection(const std::filesystem::path& dir, const std::string& name);

/// The error of `writeNewCollection` when `dir` exists and is not an empty folder (nothing is
/// written then).
inline constexpr std::string_view kChooseEmptyFolder =
    "Choose an empty folder for the new collection";

/// Writes a brand-new collection `c` into `dir`: `createCollection(dir, c.name)` (so `dir` must
/// not exist or be empty, else `kChooseEmptyFolder`), then
/// `saveCollection(dir, c)` with its variables, environments, folders and requests. Secret
/// variables have no stored value on disk and no `*.local.yaml` is written. Touches no session,
/// so it is safe off the UI thread. A failed write leaves nothing behind: when `dir` does not
/// exist, everything is written into a temporary `.mr-new-<random>` folder next to it (missing
/// parents are created) that is renamed to `dir` at the end and removed on failure (the error
/// names `dir`, not the temporary folder); when `dir` is an existing empty folder, the files
/// written and the directories created are removed (each directory only if empty), never `dir`
/// itself. After a failure `written` is empty, unless a file could not be removed: it then
/// stays listed and the error adds `; could not remove <path>: <reason>`.
SaveResult writeNewCollection(const std::filesystem::path& dir, const core::Collection& c);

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
/// or overwrites a file it did not write. The collection root (the folder holding a
/// `collection.yaml`) always includes `environments`, a reserved name.
std::vector<std::string> namesInUse(const std::filesystem::path& folderDir,
                                    std::string_view except = {});

/// Renames the folder or request at `path` (relative to `dir`) to `newSlug` in the same parent
/// by renaming on disk: a folder's directory with everything in it, a request's
/// `.request.yaml`, `.pre.js` and `.test.js`. Refused when `newSlug` is in use in the parent
/// (see `namesInUse`). A rename that only changes ASCII case goes through a temporary name, so
/// it also works on case-insensitive file systems. Contents are not rewritten. If one of a
/// request's renames fails, those already done are renamed back and the error returned (it names
/// the file that failed); a rename back that fails too adds `; could not move back <path>:
/// <reason>`, nothing is deleted, and `written` then lists exactly the files left under the new
/// slug (as `moveItemOnDisk`). On success `written` lists the request's new files.
SaveResult renameItemOnDisk(const std::filesystem::path& dir, const core::ItemPath& path,
                            const std::string& newSlug, bool isFolder);

/// Moves the folder or request at `path` (relative to `dir`) into the folder `newParent` (empty:
/// the collection root) under `newSlug`, by renaming on disk: a folder's directory with
/// everything in it; a request's `.pre.js` and `.test.js` (those that exist) first, its
/// `.request.yaml` last. If a rename fails, what moved is renamed back and the error returned;
/// if a rename back fails too, the error also says `; could not move back <path>: <reason>` for
/// each such file, and `written` then lists exactly the files that stayed in the target.
/// Refused when `newSlug` is in use in the target (see `namesInUse`; the error reads `Cannot
/// move <old>: <new> already exists in <folder or "the collection">`), when the target is not a
/// folder, when a folder would move into itself, or through a symbolic link. `written` lists the
/// new files of a request. Contents are not rewritten.
SaveResult moveItemOnDisk(const std::filesystem::path& dir, const core::ItemPath& path,
                          const core::ItemPath& newParent, const std::string& newSlug,
                          bool isFolder);

/// Writes `contents` to `.<name>.tmp-<random>` next to `file` and renames it over `file`.
/// The permissions of an existing `file` are copied to the temp file first. The temp file is
/// removed on failure; `error` is set and false returned. On Windows a rename that fails with
/// access denied, a sharing violation or a lock violation is retried up to 5 times (20, 40, ... ms
/// apart): another process briefly holding the target open causes those. Other errors fail at
/// once.
bool writeFileAtomically(const std::filesystem::path& file, std::string_view contents,
                         std::string& error);

} // namespace mr::storage
