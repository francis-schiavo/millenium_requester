#include "mr/storage/store.h"
#include "store_internal.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono> // IWYU pragma: keep (used under _WIN32)
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <map>
#include <mr/core/digest.h>
#include <mr/storage/format.h>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <thread> // IWYU pragma: keep (used under _WIN32)
#include <utility>
#include <vector>

namespace mr::storage::detail {

/// Path from UTF-8 text on every platform.
fs::path pathFromUtf8(std::string_view text) {
    const std::u8string u8(text.begin(), text.end());
    return {u8};
}

/// UTF-8, `/`-separated text of a path on every platform.
std::string utf8(const fs::path& p) {
    const auto u8 = p.generic_u8string();
    return {u8.begin(), u8.end()};
}

bool readFile(const fs::path& file, std::string& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

bool isRegularFile(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

bool isDirectory(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

bool isSymlink(const fs::path& p) {
    std::error_code ec;
    return fs::is_symlink(fs::symlink_status(p, ec));
}

bool pathExists(const fs::path& p) {
    std::error_code ec;
    return fs::exists(fs::symlink_status(p, ec));
}

std::string relPath(const fs::path& root, const fs::path& p) {
    return utf8(p.lexically_relative(root));
}

bool endsWith(const std::string& s, std::string_view suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string asciiLower(std::string s) {
    std::ranges::transform(s, s.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return s;
}

/// A slug is used as a file name: refuse anything that could leave the folder.
bool safeSlug(const std::string& slug) {
    return !slug.empty() && slug != "." && slug != ".." &&
           slug.find_first_of("/\\") == std::string::npos && slug.find('\0') == std::string::npos;
}

/// Sorted directory entries, symlinks left out; empty on error.
std::vector<fs::directory_entry> listDir(const fs::path& dir) {
    std::vector<fs::directory_entry> entries;
    std::error_code ec;
    fs::directory_iterator it(dir, ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        if (!isSymlink(it->path())) {
            entries.push_back(*it);
        }
    }
    std::ranges::sort(entries, [](const auto& a, const auto& b) {
        return a.path().filename() < b.path().filename();
    });
    return entries;
}

/// The sub-directories of `dir` that hold a `folder.yaml` (symlinks left out), keyed by their
/// ASCII lower-cased name.
std::map<std::string, std::string> folderDirsOf(const fs::path& dir) {
    std::map<std::string, std::string> result;
    for (const auto& entry : listDir(dir)) {
        if (isDirectory(entry.path()) && isRegularFile(entry.path() / "folder.yaml")) {
            const auto name = utf8(entry.path().filename());
            result.emplace(asciiLower(name), name);
        }
    }
    return result;
}

} // namespace mr::storage::detail

namespace mr::storage {

namespace {
/// How many times `pathKey` ran (`pathKeyCallsForTest`).
std::atomic<std::size_t> pathKeyCalls{0};
} // namespace

std::size_t pathKeyCallsForTest() { return pathKeyCalls.load(std::memory_order_relaxed); }

std::filesystem::path::string_type pathKey(const std::filesystem::path& p) {
    pathKeyCalls.fetch_add(1, std::memory_order_relaxed);
    auto n = p.lexically_normal();
    if (!n.has_filename() && n.has_parent_path() && n != n.root_path()) {
        n = n.parent_path(); // "a/b/" -> "a/b"
    }
    return n.native();
}

} // namespace mr::storage

namespace mr::storage::detail {

// The save builds every path from its (normal) root, so its paths are keys already: nothing is
// normalised here (`SaveCache`).
SaveCacheEntry* SaveCacheAccess::find(SaveCache& cache, const fs::path& file) {
    const auto it = cache.files_.find(file.native());
    return it == cache.files_.end() ? nullptr : &it->second;
}

SaveCacheEntry& SaveCacheAccess::put(SaveCache& cache, const fs::path& file, SaveCacheEntry entry) {
    return cache.files_.insert_or_assign(file.native(), std::move(entry)).first->second;
}

void SaveCacheAccess::forget(SaveCache& cache, const fs::path& file) {
    cache.files_.erase(file.native());
}

void SaveCacheAccess::startSave(SaveCache& cache) { cache.readsLastSave_ = 0; }

void SaveCacheAccess::countRead(SaveCache& cache) { ++cache.readsLastSave_; }

namespace {
/// Size and modification time of the regular file `file`; false when either cannot be read.
bool fileStamp(const fs::path& file, std::uintmax_t& size, fs::file_time_type& mtime) {
    std::error_code ec;
    size = fs::file_size(file, ec);
    if (ec) {
        return false;
    }
    mtime = fs::last_write_time(file, ec);
    return !ec;
}
} // namespace

bool fileStampOf(const fs::path& file, std::uintmax_t& size, fs::file_time_type& mtime) {
    return fileStamp(file, size, mtime);
}

namespace {
/// The SHA-256 of `bytes`, raw.
std::string sha256(std::string_view bytes) { return core::digest(core::Algorithm::Sha256, bytes); }
} // namespace

void keepBytes(SaveCacheEntry& entry, std::string_view bytes) {
    if (bytes.size() <= kSaveCacheKeepBytesMax) {
        entry.contents.assign(bytes);
        entry.digest.clear();
    } else {
        entry.contents.clear();
        entry.contents.shrink_to_fit();
        entry.digest = sha256(bytes);
    }
}

bool sameBytes(const SaveCacheEntry& entry, std::string_view bytes) {
    if (entry.digest.empty()) {
        return entry.contents == bytes;
    }
    return bytes.size() > kSaveCacheKeepBytesMax && sha256(bytes) == entry.digest;
}

bool canonicalIs(const SaveCacheEntry& entry, std::string_view text) {
    if (entry.canonical) {
        return *entry.canonical == text;
    }
    return entry.canonicalIsContents && sameBytes(entry, text);
}

void setCanonical(SaveCacheEntry& entry, std::string ours, std::string_view bytes) {
    entry.canonicalIsContents = ours == bytes;
    if (entry.canonicalIsContents) {
        entry.canonical.reset();
    } else {
        entry.canonical = std::move(ours);
    }
}

std::optional<std::string> canonicalText(const SaveCacheEntry& entry) {
    if (entry.canonical) {
        return entry.canonical;
    }
    if (entry.canonicalIsContents && entry.digest.empty()) {
        return entry.contents;
    }
    return std::nullopt;
}

bool readForSave(SaveCtx& ctx, const fs::path& file, std::string& out, SaveCacheEntry** entry,
                 bool* gotBytes) {
    if (entry != nullptr) {
        *entry = nullptr;
    }
    if (gotBytes != nullptr) {
        *gotBytes = true;
    }
    if (ctx.cache == nullptr) {
        return readFile(file, out);
    }
    std::uintmax_t size = 0;
    fs::file_time_type mtime;
    // The stamp is taken before reading: if the file changes in between, the next save sees a
    // stamp that differs and reads it again.
    const bool stamped = fileStamp(file, size, mtime);
    if (stamped) {
        if (auto* hit = SaveCacheAccess::find(*ctx.cache, file);
            hit != nullptr && !hit->stale && hit->size == size && hit->mtime == mtime &&
            (hit->digest.empty() || gotBytes != nullptr)) {
            if (hit->digest.empty()) {
                out = hit->contents;
            } else {
                out.clear(); // the bytes are not kept: the caller uses the entry
                *gotBytes = false;
            }
            if (entry != nullptr) {
                *entry = hit;
            }
            return true;
        }
    }
    SaveCacheAccess::countRead(*ctx.cache);
    if (!stamped || !readFile(file, out)) {
        SaveCacheAccess::forget(*ctx.cache, file);
        return stamped ? false : readFile(file, out);
    }
    auto* known = SaveCacheAccess::find(*ctx.cache, file);
    if (known != nullptr && sameBytes(*known, out)) {
        // Forgotten (or touched) but the same bytes: keep what was derived from them.
        known->size = size;
        known->mtime = mtime;
        known->stale = false;
    } else {
        SaveCacheEntry fresh{.size = size, .mtime = mtime};
        keepBytes(fresh, out);
        known = &SaveCacheAccess::put(*ctx.cache, file, std::move(fresh));
    }
    auto& stored = *known;
    if (entry != nullptr) {
        *entry = &stored;
    }
    return true;
}

SaveCacheEntry* cachedEntry(SaveCtx& ctx, const fs::path& file) {
    return ctx.cache == nullptr ? nullptr : SaveCacheAccess::find(*ctx.cache, file);
}

void rememberWritten(SaveCtx& ctx, const fs::path& file, const std::string& contents,
                     const WrittenStamp& stamp) {
    if (ctx.cache == nullptr) {
        return;
    }
    if (!stamp.ok) {
        SaveCacheAccess::forget(*ctx.cache, file);
        return;
    }
    // What this app writes parses and is already in canonical form. The stamp is the temporary
    // file's, taken before the rename: a program writing the file right after the rename changes
    // the stamp, so the next save reads its bytes instead of trusting ours.
    SaveCacheEntry written{.size = stamp.size, .mtime = stamp.mtime};
    keepBytes(written, contents);
    written.parses = true;
    written.canonicalIsContents = true;
    SaveCacheAccess::put(*ctx.cache, file, std::move(written));
}

bool createDirectoryFor(SaveCtx& ctx, const fs::path& dir) {
    const bool existed = isDirectory(dir);
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        fail(ctx.result, "Cannot create " + relPath(ctx.root, dir) + ": " + ec.message());
        return false;
    }
    if (!existed && ctx.createdDirs != nullptr) {
        ctx.createdDirs->push_back(dir);
    }
    return true;
}

void fail(SaveResult& r, std::string message) {
    if (r.ok) {
        r.ok = false;
        r.error = std::move(message);
    }
}

void skip(LoadCtx& ctx, const fs::path& file, const std::string& why) {
    const auto rel = relPath(ctx.root, file);
    ctx.result.unreadable.emplace_back(pathFromUtf8(rel));
    ctx.result.warnings.push_back("Skipped " + rel + ": " + why);
}

void markSkipped(SaveCtx& ctx, const fs::path& file) {
    ctx.result.skipped.emplace_back(pathFromUtf8(relPath(ctx.root, file)));
}

/// True when `file` exists as a regular file whose bytes cannot be read (so leave it alone).
bool existsButUnreadable(const fs::path& file) {
    if (!pathExists(file)) {
        return false;
    }
    std::string ignored;
    return isSymlink(file) || !isRegularFile(file) || !readFile(file, ignored);
}

bool existsButUnreadable(SaveCtx& ctx, const fs::path& file) {
    std::error_code ec;
    const auto status = fs::symlink_status(file, ec);
    if (!fs::exists(status)) {
        return false;
    }
    std::string ignored;
    // Readability only: a cache hit on a large file needs no bytes, so it reads nothing.
    bool gotBytes = true;
    return !fs::is_regular_file(status) || !readForSave(ctx, file, ignored, nullptr, &gotBytes);
}

namespace {
/// The hook set by `setBeforeCompareHookForTesting` (empty: none).
std::function<void(const fs::path&)>& beforeCompareHook() {
    static std::function<void(const fs::path&)> hook;
    return hook;
}
} // namespace

void setBeforeCompareHookForTesting(std::function<void(const fs::path&)> hook) {
    beforeCompareHook() = std::move(hook);
}

/// Writes `contents` to `file` unless the file already holds it. With `canonical` (parse the
/// existing text and write it back in our form; nullopt when it does not parse), a file whose
/// canonical form equals `contents` is also left alone, keeping hand-written comments and layout,
/// and an existing file that differs and does not parse is listed in `skipped` and left alone.
void writeIfChanged(
    SaveCtx& ctx, const fs::path& file, const std::string& contents,
    const std::function<std::optional<std::string>(const std::string&)>& canonical) {
    if (const auto& hook = beforeCompareHook()) {
        hook(file);
    }
    std::string existing;
    if (pathExists(file)) {
        SaveCacheEntry* entry = nullptr;
        bool gotBytes = true;
        if (!isRegularFile(file) || !readForSave(ctx, file, existing, &entry, &gotBytes)) {
            markSkipped(ctx, file);
            return;
        }
        if (gotBytes ? existing == contents : sameBytes(*entry, contents)) {
            if (canonical && entry != nullptr) {
                // What this app writes is its canonical form.
                entry->canonical.reset();
                entry->canonicalIsContents = true;
            }
            return;
        }
        // When the canonical form is the file's own bytes, it differs from `contents` (checked
        // just above): write.
        if (canonical && (entry == nullptr || !entry->canonicalIsContents)) {
            std::optional<std::string> ours;
            if (entry != nullptr && entry->canonical) {
                ours = entry->canonical;
            } else {
                if (!gotBytes && !readForSave(ctx, file, existing, &entry)) {
                    markSkipped(ctx, file);
                    return;
                }
                ours = canonical(existing);
                if (ours && entry != nullptr) {
                    setCanonical(*entry, *ours, existing);
                }
            }
            if (!ours) {
                // It parsed when the caller read it but not now (a hand edit in between): the
                // user's file is never overwritten.
                markSkipped(ctx, file);
                return;
            }
            if (*ours == contents) {
                return;
            }
        }
    }
    if (isSymlink(file)) {
        // Unchanged content was left alone above; a change never replaces a link this app did
        // not create, nor writes through it.
        fail(ctx.result, "Refusing to write through a symbolic link: " + relPath(ctx.root, file));
        return;
    }
    std::string error;
    WrittenStamp stamp;
    if (!writeFileAtomicallyStamped(file, contents, error, stamp)) {
        fail(ctx.result, error);
        return;
    }
    rememberWritten(ctx, file, contents, stamp);
    ctx.result.written.emplace_back(pathFromUtf8(relPath(ctx.root, file)));
}

namespace {
/// The hook set by `setBeforeRenameHookForTesting` (empty: none).
std::function<void(const fs::path&, const fs::path&)>& beforeRenameHook() {
    static std::function<void(const fs::path&, const fs::path&)> hook;
    return hook;
}
} // namespace

void setBeforeRenameHookForTesting(std::function<void(const fs::path&, const fs::path&)> hook) {
    beforeRenameHook() = std::move(hook);
}

void callBeforeRenameHook(const fs::path& from, const fs::path& to) {
    if (const auto& hook = beforeRenameHook()) {
        hook(from, to);
    }
}

bool isTransientRenameError(const std::error_code& ec) {
#ifdef _WIN32
    constexpr int kAccessDenied = 5;
    constexpr int kSharingViolation = 32;
    constexpr int kLockViolation = 33;
    return ec.category() == std::system_category() &&
           (ec.value() == kAccessDenied || ec.value() == kSharingViolation ||
            ec.value() == kLockViolation);
#else
    (void)ec;
    return false;
#endif
}

bool renamePath(const fs::path& from, const fs::path& to, std::string& error,
                bool* targetAppeared) {
    const auto renameOnce = [targetAppeared](const fs::path& a, const fs::path& b) {
        callBeforeRenameHook(a, b);
        std::error_code ec;
        if (targetAppeared != nullptr && pathExists(b)) {
            *targetAppeared = true;
            return std::make_error_code(std::errc::file_exists);
        }
        fs::rename(a, b, ec);
#ifdef _WIN32
        // Another process (a virus scanner, the indexer, a file watcher) may briefly hold the file
        // open without sharing delete; that is transient, so retry with a short backoff. Other
        // errors (a name too long, a missing folder) fail at once.
        constexpr int kRetries = 5;
        constexpr std::chrono::milliseconds kBackoff{20};
        for (int attempt = 1; isTransientRenameError(ec) && attempt <= kRetries; ++attempt) {
            std::this_thread::sleep_for(kBackoff * attempt);
            ec.clear();
            fs::rename(a, b, ec);
        }
#endif
        return ec;
    };
    std::error_code ec;
    if (asciiLower(utf8(from.filename())) == asciiLower(utf8(to.filename()))) {
        fs::path temp = from;
        temp += pathFromUtf8(".rename-tmp");
        ec = renameOnce(from, temp);
        if (!ec) {
            ec = renameOnce(temp, to);
            if (ec) {
                std::error_code ignored;
                fs::rename(temp, from, ignored);
            }
        }
    } else {
        ec = renameOnce(from, to);
    }
    if (ec) {
        error = "Cannot rename " + utf8(from.filename()) + " to " + utf8(to.filename()) + ": " +
                ec.message();
        return false;
    }
    return true;
}

bool renameAllOrUndo(const fs::path& root, const std::vector<std::pair<fs::path, fs::path>>& steps,
                     SaveResult& r) {
    std::vector<std::pair<fs::path, fs::path>> done;
    for (const auto& [from, to] : steps) {
        std::string error;
        if (!renamePath(from, to, error)) {
            // Undo in reverse; a failed undo is reported and its file stays listed in `written`.
            std::vector<fs::path> stranded;
            for (const auto& [movedFrom, movedTo] : std::views::reverse(done)) {
                std::string undoError;
                if (!renamePath(movedTo, movedFrom, undoError)) {
                    error += "; could not move back " + relPath(root, movedTo) + ": " + undoError;
                    stranded.push_back(pathFromUtf8(relPath(root, movedTo)));
                }
            }
            r.written = std::move(stranded);
            fail(r, error);
            return false;
        }
        done.emplace_back(from, to);
        r.written.emplace_back(pathFromUtf8(relPath(root, to)));
    }
    return true;
}

std::string findClash(const std::vector<std::string>& names) {
    std::map<std::string, std::string> seen;
    for (const auto& name : names) {
        const auto [it, inserted] = seen.emplace(asciiLower(name), name);
        if (!inserted) {
            return it->second + " and " + name;
        }
    }
    return {};
}

} // namespace mr::storage::detail

namespace mr::storage {

void SaveCache::clear() {
    files_.clear();
    readsLastSave_ = 0;
}

namespace {
/// True for `/`, and for `\` on Windows.
bool isSeparator(std::filesystem::path::value_type c) {
    return c == '/' || c == std::filesystem::path::preferred_separator;
}

/// True when the native text `key` names an entry directly in the native directory `dir`.
bool directlyIn(const std::filesystem::path::string_type& key,
                const std::filesystem::path::string_type& dir) {
    if (key.size() <= dir.size() + 1 || !key.starts_with(dir) || !isSeparator(key[dir.size()])) {
        return false;
    }
    return std::none_of(key.begin() + static_cast<std::ptrdiff_t>(dir.size()) + 1, key.end(),
                        isSeparator);
}

} // namespace

/// The entry of `file` in `files`, or nullptr. `file` is a key already (`SaveCache`): it is not
/// normalised.
template <class Files> static auto lookupIn(Files& files, const std::filesystem::path& file) {
    const auto it = files.find(file.native());
    return it == files.end() ? nullptr : &it->second;
}

void SaveCache::forget(const std::filesystem::path& file) {
    if (auto* entry = lookupIn(files_, file)) {
        entry->stale = true;
    }
}

void SaveCache::forgetIn(const std::filesystem::path& dir) {
    const auto& wanted = dir.native();
    for (auto& [native, entry] : files_) {
        if (directlyIn(native, wanted)) {
            entry.stale = true;
        }
    }
}

void SaveCache::confirm(const std::filesystem::path& file) {
    auto* entry = lookupIn(files_, file);
    if (entry == nullptr || !entry->stale) {
        return;
    }
    std::uintmax_t size = 0;
    std::filesystem::file_time_type mtime;
    if (detail::fileStampOf(file, size, mtime) && size == entry->size && mtime == entry->mtime) {
        entry->stale = false;
    }
}

bool SaveCache::knows(const std::filesystem::path& file) const {
    return lookupIn(files_, file) != nullptr;
}

bool SaveCache::holds(const std::filesystem::path& file, std::string_view bytes) const {
    const auto* entry = lookupIn(files_, file);
    return entry != nullptr && detail::sameBytes(*entry, bytes);
}

std::size_t SaveCache::filesReadLastSave() const { return readsLastSave_; }

std::size_t SaveCache::bytesHeldForTesting() const {
    std::size_t bytes = 0;
    for (const auto& [key, entry] : files_) {
        bytes += entry.contents.size() + entry.digest.size();
        if (entry.canonical) {
            bytes += entry.canonical->size();
        }
        if (entry.request) {
            bytes += writeRequestYaml(*entry.request).size() +
                     entry.request->preRequestScript.size() + entry.request->testScript.size();
        }
    }
    return bytes;
}

} // namespace mr::storage
