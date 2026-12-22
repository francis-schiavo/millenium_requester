#pragma once

// Helpers shared by the files of `mr_storage` that read and write collection directories
// (`store.cpp`, `store_env.cpp`). Not part of the public API.

#include <filesystem>
#include <functional>
#include <map>
#include <mr/storage/store.h>
#include <optional>
#include <string>
#include <string_view>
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
/// a failed rename is retried a few times (another process may briefly hold the file open).
/// False with `error` set on failure.
bool renamePath(const fs::path& from, const fs::path& to, std::string& error);
/// Marks `r` failed with `message` unless it already failed.
void fail(SaveResult& r, std::string message);

/// Where a load is happening: the result being built and the collection directory.
struct LoadCtx {
    LoadResult& result;
    const fs::path& root;
};

/// Lists `file` as unreadable and adds a "Skipped <path>: <why>" warning.
void skip(LoadCtx& ctx, const fs::path& file, const std::string& why);

/// Where a save is happening: the result being built and the collection directory.
struct SaveCtx {
    SaveResult& result;
    const fs::path& root;
};

/// Lists `file` as not touched.
void markSkipped(SaveCtx& ctx, const fs::path& file);
/// True when `file` exists but its bytes cannot be read (so leave it alone).
bool existsButUnreadable(const fs::path& file);

/// Writes `contents` to `file` unless the file already holds it. With `canonical` (parse the
/// existing text and write it back in our form; nullopt when it does not parse), a file whose
/// canonical form equals `contents` is also left alone, keeping hand-written comments and layout.
void writeIfChanged(
    SaveCtx& ctx, const fs::path& file, const std::string& contents,
    const std::function<std::optional<std::string>(const std::string&)>& canonical = {});

/// True when `file` exists but `parse` rejects its content (so it must not be touched).
template <class Parse> bool existingIsUnreadable(const fs::path& file, Parse parse) {
    if (!pathExists(file)) {
        return false;
    }
    std::string text;
    if (!isRegularFile(file) || !readFile(file, text)) {
        return true;
    }
    return !parse(text);
}

/// Returns the clash message if two names differ only in ASCII case, else empty.
std::string findClash(const std::vector<std::string>& names);

/// Loads `environments/*.yaml`, `*.local.yaml` and `collection.local.yaml` into `ctx.result`
/// (its collection must be set).
void loadEnvironments(LoadCtx& ctx);

/// Writes `environments/<slug>.yaml` for every environment of `c`.
void saveEnvironments(SaveCtx& ctx, const core::Collection& c);

} // namespace mr::storage::detail
