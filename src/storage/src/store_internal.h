#pragma once

// Helpers shared by the files of `mr_storage` that read and write collection directories
// (`store.cpp`, `store_env.cpp`). Not part of the public API.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mr/storage/store.h>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mr::storage::detail {
namespace fs = std::filesystem;

/// Path from UTF-8 text on every platform.
fs::path pathFromUtf8(std::string_view text);
/// UTF-8, `/`-separated text of a path on every platform.
std::string utf8(const fs::path& p);
/// Reads the whole file; false when it cannot be read.
bool readFile(const fs::path& file, std::string& out);
/// Status helpers that never throw.
bool isRegularFile(const fs::path& p);
bool isDirectory(const fs::path& p);
bool isSymlink(const fs::path& p);
bool pathExists(const fs::path& p);
/// `p` relative to `root`, UTF-8, `/` separators.
std::string relPath(const fs::path& root, const fs::path& p);
bool endsWith(const std::string& s, std::string_view suffix);
std::string asciiLower(std::string s);
/// A slug is used as a file name: refuse anything that could leave the folder.
bool safeSlug(const std::string& slug);
/// Sorted directory entries, symlinks left out; empty on error.
std::vector<fs::directory_entry> listDir(const fs::path& dir);
/// The sub-directories of `dir` that hold a `folder.yaml`, keyed by ASCII lower-cased name.
std::map<std::string, std::string> folderDirsOf(const fs::path& dir);
/// Renames `from` to `to`; a change of ASCII case only goes through a temporary name. On Windows
/// a rename that fails with a transient error (`isTransientRenameError`) is retried a few times
/// (another process may briefly hold the file open).
/// With `targetAppeared`, `to` must not exist: it is checked again just before each rename, and
/// when it exists nothing is renamed, `*targetAppeared` is set and the call fails (on POSIX a
/// directory renamed onto an empty directory would replace it).
/// False with `error` set on failure.
bool renamePath(const fs::path& from, const fs::path& to, std::string& error,
                bool* targetAppeared = nullptr);
/// True for a rename error that another process may cause for a moment and that is worth
/// retrying: on Windows `ERROR_ACCESS_DENIED` (5), `ERROR_SHARING_VIOLATION` (32) and
/// `ERROR_LOCK_VIOLATION` (33) of `std::system_category()`; on every other platform never.
bool isTransientRenameError(const std::error_code& ec);
/// Sets a hook that renamePath calls with both paths just before each rename it tries, and
/// `writeFileAtomically` with the temporary file and the target.
/// Test only: set while no save runs (read by every save, also on the token-save thread).
void setBeforeRenameHookForTesting(std::function<void(const fs::path&, const fs::path&)> hook);
/// Calls the hook of `setBeforeRenameHookForTesting`, if one is set.
void callBeforeRenameHook(const fs::path& from, const fs::path& to);
/// Renames each `{from, to}` of `steps` in order, adding `to` (relative to `root`) to
/// `r.written`. If one fails, those done are renamed back in reverse order and `r` fails with the
/// rename error, followed by `; could not move back <to>: <error>` for each undo that fails too;
/// `r.written` then lists exactly the files left at their new name. False on failure.
[[nodiscard]] bool renameAllOrUndo(const fs::path& root,
                                   const std::vector<std::pair<fs::path, fs::path>>& steps,
                                   SaveResult& r);
/// Marks `r` failed with `message` unless it already failed.
void fail(SaveResult& r, std::string message);

/// Where a load is happening: the result being built and the collection directory.
struct LoadCtx {
    LoadResult& result;
    const fs::path& root;
};

/// Lists `file` as unreadable and adds a "Skipped <path>: <why>" warning.
void skip(LoadCtx& ctx, const fs::path& file, const std::string& why);

/// Where a save is happening: the result being built, the collection directory and, when the
/// caller keeps one, the cache of what earlier saves saw on disk.
struct SaveCtx {
    SaveResult& result;
    const fs::path& root;
    SaveCache* cache = nullptr;
    /// When set, every directory the save creates is appended (parents before children).
    std::vector<fs::path>* createdDirs = nullptr;
};

/// `fs::create_directories(dir)`, recording `dir` in `ctx.createdDirs` when it did not exist.
/// Fails the result ("Cannot create <dir>: <reason>") and returns false on error.
bool createDirectoryFor(SaveCtx& ctx, const fs::path& dir);

/// Gives the save code access to the entries of a `SaveCache`.
struct SaveCacheAccess {
    /// The entry of `file`, or nullptr.
    static SaveCacheEntry* find(SaveCache& cache, const fs::path& file);
    /// Stores `entry` for `file` (replacing any) and returns it.
    static SaveCacheEntry& put(SaveCache& cache, const fs::path& file, SaveCacheEntry entry);
    /// Forgets `file`.
    static void forget(SaveCache& cache, const fs::path& file);
    /// Starts counting the reads of a new save.
    static void startSave(SaveCache& cache);
    /// Counts one read from disk.
    static void countRead(SaveCache& cache);
};

/// Size and modification time of the regular file `file`; false when either cannot be read.
bool fileStampOf(const fs::path& file, std::uintmax_t& size, fs::file_time_type& mtime);

/// Size and modification time of a file as this app wrote it.
struct WrittenStamp {
    /// False when the temporary file could not be stat'ed (the cache then forgets the file).
    bool ok = false;
    /// Size in bytes.
    std::uintmax_t size = 0;
    /// Modification time.
    fs::file_time_type mtime;
};

/// `writeFileAtomically`, also returning in `stamp` the size and modification time of the
/// temporary file taken just before it is renamed over `file`. The rename keeps both, so the
/// stamp belongs to `contents` even when another program writes `file` right after the rename.
bool writeFileAtomicallyStamped(const fs::path& file, std::string_view contents, std::string& error,
                                WrittenStamp& stamp);

/// Stores `bytes` in `entry`: as `contents` up to `kSaveCacheKeepBytesMax`, else as `digest`.
void keepBytes(SaveCacheEntry& entry, std::string_view bytes);
/// True when the bytes `entry` saw are exactly `bytes` (compared by digest for a large file).
bool sameBytes(const SaveCacheEntry& entry, std::string_view bytes);
/// True when `entry`'s canonical form is known and is exactly `text`.
bool canonicalIs(const SaveCacheEntry& entry, std::string_view text);
/// Records `ours` as the canonical form of `bytes`, the bytes `entry` saw.
void setCanonical(SaveCacheEntry& entry, std::string ours, std::string_view bytes);
/// The canonical text of `entry`, when it is known and its bytes are kept; else nullopt.
std::optional<std::string> canonicalText(const SaveCacheEntry& entry);

/// Reads `file` for a save. With `ctx.cache`, a file whose size and modification time match the
/// cache's entry is not read: its cached contents are returned; else it is read from disk
/// (counted in `SaveCache::filesReadLastSave`) and remembered. `entry` (when given) receives the
/// cache entry, or nullptr when there is none. False when the file cannot be read.
/// With `gotBytes`, a cache hit on a file whose bytes the cache does not keep (above
/// `kSaveCacheKeepBytesMax`) reads nothing: `out` is left empty and `*gotBytes` false (use the
/// entry). Without it the file is then read from disk. `*gotBytes` is true in every other case.
bool readForSave(SaveCtx& ctx, const fs::path& file, std::string& out,
                 SaveCacheEntry** entry = nullptr, bool* gotBytes = nullptr);
/// The cache entry of `file` in `ctx.cache`, or nullptr. Looks at nothing on disk: the entry
/// may be stale (use it only for what does not depend on the file, such as `request`).
SaveCacheEntry* cachedEntry(SaveCtx& ctx, const fs::path& file);
/// Records in `ctx.cache` (if any) that this save wrote `contents` to `file`, with the `stamp`
/// taken before the rename.
void rememberWritten(SaveCtx& ctx, const fs::path& file, const std::string& contents,
                     const WrittenStamp& stamp);

/// Lists `file` as not touched.
void markSkipped(SaveCtx& ctx, const fs::path& file);
/// True when `file` exists but its bytes cannot be read (so leave it alone).
bool existsButUnreadable(const fs::path& file);
/// The same during a save: reads through `readForSave`.
bool existsButUnreadable(SaveCtx& ctx, const fs::path& file);

/// Writes `contents` to `file` unless the file already holds it. With `canonical` (parse the
/// existing text and write it back in our form; nullopt when it does not parse), a file whose
/// canonical form equals `contents` is also left alone, keeping hand-written comments and layout,
/// and an existing file that differs and does not parse is listed in `skipped` and left alone.
void writeIfChanged(
    SaveCtx& ctx, const fs::path& file, const std::string& contents,
    const std::function<std::optional<std::string>(const std::string&)>& canonical = {});

/// Sets a hook that writeIfChanged calls with the file just before it reads it.
/// Test only: set while no save runs (read by every save, also on the token-save thread).
void setBeforeCompareHookForTesting(std::function<void(const fs::path&)> hook);

/// True when `file` exists but `parse` rejects its content (so it must not be touched). Reads
/// through `readForSave`; a cached result of `parse` is reused while the file is unchanged.
template <class Parse> bool existingIsUnreadable(SaveCtx& ctx, const fs::path& file, Parse parse) {
    if (!pathExists(file)) {
        return false;
    }
    std::string text;
    SaveCacheEntry* entry = nullptr;
    bool gotBytes = true;
    if (!isRegularFile(file) || !readForSave(ctx, file, text, &entry, &gotBytes)) {
        return true;
    }
    if (entry != nullptr && entry->parses) {
        return !*entry->parses;
    }
    if (!gotBytes && !readForSave(ctx, file, text, &entry)) {
        return true;
    }
    const bool parses = parse(text);
    if (entry != nullptr) {
        entry->parses = parses;
    }
    return !parses;
}

/// Returns the clash message if two names differ only in ASCII case, else empty.
std::string findClash(const std::vector<std::string>& names);

/// Before a local file is created: writes `<root>/.gitignore` (`*.local.yaml`) when there is
/// none, otherwise leaves it alone and sets the result's warning when it does not cover `file`.
/// False when the `.gitignore` could not be written (the result is then failed).
bool ensureLocalIgnored(SaveCtx& ctx, const fs::path& file);

/// Loads `environments/*.yaml`, `*.local.yaml` and `collection.local.yaml` into `ctx.result`
/// (its collection must be set).
void loadEnvironments(LoadCtx& ctx);

/// Name of a folder's local file (current values of its variables).
inline constexpr std::string_view kFolderLocal = "folder.local.yaml";

/// Reads `dir/folder.local.yaml`, when present, into `ctx.result.local.folders[key]`; an
/// unreadable file is reported and loads as no values.
void loadFolderLocal(LoadCtx& ctx, const fs::path& dir, const std::string& key);

/// Writes `folder.local.yaml` of every folder in `local.folders` whose directory still has a
/// `folder.yaml`; others are left alone.
void saveFolderLocals(SaveCtx& ctx, const core::LocalState& local);

/// True when `file` holds a local file that parses.
bool isReadableLocalFile(const fs::path& file);

/// Writes `environments/<slug>.yaml` for every environment of `c`.
void saveEnvironments(SaveCtx& ctx, const core::Collection& c);

inline constexpr std::string_view kRequestSuffix = ".request.yaml";
inline constexpr std::string_view kPreSuffix = ".pre.js";
inline constexpr std::string_view kTestSuffix = ".test.js";
/// Stem of a folder's scripts (`_folder.pre.js`, `_folder.test.js`).
inline constexpr std::string_view kFolderScriptStem = "_folder";
/// Stem of the collection's scripts (`_collection.pre.js`, `_collection.test.js`).
inline constexpr std::string_view kCollectionScriptStem = "_collection";

/// `<slug><suffix>` as a path.
fs::path withSuffix(const fs::path& dir, const std::string& slug, std::string_view suffix);
/// Reads a script file as raw bytes. True when it is absent or was read; false when it exists
/// but cannot be read.
bool readScript(const fs::path& file, std::string& out);
/// Writes or removes a script file. An empty script deletes the file only when its owner
/// (request file, folder.yaml) existed before this save; a file that cannot be read is never
/// written or deleted.
void syncScript(SaveCtx& ctx, const fs::path& file, const std::string& script, bool ownerExisted);
/// True for `_folder` and `_collection` (ASCII case ignored): a request with that stem owns no
/// `.pre.js`/`.test.js`.
bool isReservedScriptStem(std::string_view stem);
/// True for `_folder.pre.js` and `_folder.test.js`: the scripts of a non-root folder.
bool isFolderScriptName(std::string_view fileName);

/// True when @p file (in a non-root folder whose entries are @p siblings) is what loading reads
/// as the folder's script: its name is exactly `_folder.pre.js` / `_folder.test.js`, or differs
/// only in ASCII case, no entry has the exact name, it is not a symlink, and opening the exact
/// name reaches this very file (the file system ignores case).
bool isFolderScriptFile(const fs::path& file, const std::vector<fs::path>& siblings);
/// The file suffixes a request owns: all three, or only the request file for a reserved stem.
std::vector<std::string_view> requestFileSuffixes(std::string_view slug);
/// Reads `dir`'s folder scripts into `folder` (`_collection.*` for the collection root, which
/// is `ctx.root`). One that cannot be read is reported and left empty.
void loadFolderScripts(LoadCtx& ctx, const fs::path& dir, core::Folder& folder);
/// Writes or removes the folder scripts of `folder` in `dir`. `folderExisted`: its
/// `folder.yaml` (or the collection) existed before this save.
void saveFolderScripts(SaveCtx& ctx, const fs::path& dir, const core::Folder& folder,
                       bool folderExisted);

} // namespace mr::storage::detail
