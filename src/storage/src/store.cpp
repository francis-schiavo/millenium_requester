#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mr/storage/format.h>
#include <mr/storage/store.h>
#include <optional>
#include <random>
#include <system_error>
#include <thread>

namespace mr::storage {
namespace fs = std::filesystem;
namespace {

constexpr std::string_view kRequestSuffix = ".request.yaml";
constexpr std::string_view kPreSuffix = ".pre.js";
constexpr std::string_view kTestSuffix = ".test.js";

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

/// `<slug><suffix>` as a path.
fs::path withSuffix(const fs::path& dir, const std::string& slug, std::string_view suffix) {
    fs::path p = dir / pathFromUtf8(slug);
    p += pathFromUtf8(suffix);
    return p;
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

void fail(SaveResult& r, std::string message) {
    if (r.ok) {
        r.ok = false;
        r.error = std::move(message);
    }
}

// ---- loading ----------------------------------------------------------------------------

/// Where a load is happening: the result being built and the collection directory.
struct LoadCtx {
    LoadResult& result;
    const fs::path& root;
};

void skip(LoadCtx& ctx, const fs::path& file, const std::string& why) {
    const auto rel = relPath(ctx.root, file);
    ctx.result.unreadable.emplace_back(pathFromUtf8(rel));
    ctx.result.warnings.push_back("Skipped " + rel + ": " + why);
}

/// Reads a script next to a request. Returns false when it exists but cannot be read.
bool readScript(const fs::path& file, std::string& out) {
    if (!pathExists(file)) {
        return true;
    }
    return isRegularFile(file) && readFile(file, out);
}

/// Fills `folder` (name/order already set) from the directory `dir`.
void loadChildren(LoadCtx& ctx, const fs::path& dir, core::Folder& folder) {
    for (const auto& entry : listDir(dir)) {
        const auto& path = entry.path();
        const auto fname = utf8(path.filename());
        if (isDirectory(path)) {
            const auto yamlPath = path / "folder.yaml";
            if (!isRegularFile(yamlPath)) {
                continue;
            }
            std::string text;
            if (!readFile(yamlPath, text)) {
                skip(ctx, yamlPath, "cannot read file");
                continue;
            }
            auto parsed = parseFolderYaml(text, fname);
            if (!parsed.value) {
                skip(ctx, yamlPath, parsed.error);
                continue;
            }
            auto child = std::move(*parsed.value);
            child.slug = fname;
            loadChildren(ctx, path, child);
            folder.folders.push_back(std::move(child));
        } else if (endsWith(fname, kRequestSuffix) && isRegularFile(path)) {
            const auto slug = fname.substr(0, fname.size() - kRequestSuffix.size());
            if (slug.empty()) {
                continue;
            }
            std::string text;
            if (!readFile(path, text)) {
                skip(ctx, path, "cannot read file");
                continue;
            }
            auto parsed = parseRequestYaml(text, slug);
            if (!parsed.value) {
                skip(ctx, path, parsed.error);
                continue;
            }
            auto item = std::move(*parsed.value);
            item.slug = slug;
            bool scriptsOk = true;
            for (const auto& [suffix, target] : {std::pair{kPreSuffix, &item.preRequestScript},
                                                 std::pair{kTestSuffix, &item.testScript}}) {
                const auto script = withSuffix(dir, slug, suffix);
                if (!readScript(script, *target)) {
                    skip(ctx, path, "could not read " + relPath(ctx.root, script));
                    scriptsOk = false;
                    break;
                }
            }
            if (scriptsOk) {
                folder.requests.push_back(std::move(item));
            }
        }
    }
}

// ---- saving -----------------------------------------------------------------------------

/// Where a save is happening: the result being built and the collection directory.
struct SaveCtx {
    SaveResult& result;
    const fs::path& root;
};

void markSkipped(SaveCtx& ctx, const fs::path& file) {
    ctx.result.skipped.emplace_back(pathFromUtf8(relPath(ctx.root, file)));
}

/// True when `file` exists as a regular file whose bytes cannot be read (so leave it alone).
bool existsButUnreadable(const fs::path& file) {
    if (!pathExists(file)) {
        return false;
    }
    std::string ignored;
    return !isRegularFile(file) || !readFile(file, ignored);
}

/// Writes `contents` to `file` unless it already holds exactly that. Records it in `written`.
/// Writes `contents` to `file` unless the file already holds it. With `canonical` (parse the
/// existing text and write it back in our form; nullopt when it does not parse), a file whose
/// canonical form equals `contents` is also left alone, keeping hand-written comments and layout.
void writeIfChanged(
    SaveCtx& ctx, const fs::path& file, const std::string& contents,
    const std::function<std::optional<std::string>(const std::string&)>& canonical = {}) {
    std::string existing;
    if (pathExists(file)) {
        if (!isRegularFile(file) || !readFile(file, existing)) {
            markSkipped(ctx, file);
            return;
        }
        if (existing == contents) {
            return;
        }
        if (canonical && canonical(existing) == contents) {
            return;
        }
    }
    std::string error;
    if (!writeFileAtomically(file, contents, error)) {
        fail(ctx.result, error);
        return;
    }
    ctx.result.written.emplace_back(pathFromUtf8(relPath(ctx.root, file)));
}

/// Writes or removes a script file next to its request.
void syncScript(SaveCtx& ctx, const fs::path& file, const std::string& script) {
    if (!script.empty()) {
        writeIfChanged(ctx, file, script);
        return;
    }
    if (!pathExists(file)) {
        return;
    }
    if (existsButUnreadable(file)) {
        markSkipped(ctx, file);
        return;
    }
    std::error_code ec;
    fs::remove(file, ec);
    if (ec) {
        fail(ctx.result, "Cannot delete " + relPath(ctx.root, file) + ": " + ec.message());
    }
}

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

void saveFolder(SaveCtx& ctx, const fs::path& dir, const core::Folder& folder) {
    std::vector<std::string> requestFiles;
    std::vector<std::string> folderNames;
    requestFiles.reserve(folder.requests.size());
    folderNames.reserve(folder.folders.size());
    for (const auto& item : folder.requests) {
        requestFiles.push_back(item.slug + std::string(kRequestSuffix));
    }
    for (const auto& child : folder.folders) {
        folderNames.push_back(child.slug);
    }
    for (const auto* names : {&requestFiles, &folderNames}) {
        if (const auto clash = findClash(*names); !clash.empty()) {
            const auto rel = relPath(ctx.root, dir);
            fail(ctx.result, "Name clash in " + (rel.empty() ? "." : rel) + ": " + clash);
            return;
        }
    }
    for (const auto& item : folder.requests) {
        if (!safeSlug(item.slug)) {
            fail(ctx.result, "Invalid request name for a file: " + item.slug);
            continue;
        }
        const auto file = withSuffix(dir, item.slug, kRequestSuffix);
        if (existsButUnreadable(withSuffix(dir, item.slug, kPreSuffix)) ||
            existsButUnreadable(withSuffix(dir, item.slug, kTestSuffix))) {
            markSkipped(ctx, file);
            continue;
        }
        if (existingIsUnreadable(file, [&](const std::string& t) {
                return parseRequestYaml(t, item.slug).value.has_value();
            })) {
            markSkipped(ctx, file);
            continue;
        }
        writeIfChanged(ctx, file, writeRequestYaml(item),
                       [&](const std::string& t) -> std::optional<std::string> {
                           auto parsed = parseRequestYaml(t, item.slug);
                           if (!parsed.value) {
                               return std::nullopt;
                           }
                           return writeRequestYaml(*parsed.value);
                       });
        syncScript(ctx, withSuffix(dir, item.slug, kPreSuffix), item.preRequestScript);
        syncScript(ctx, withSuffix(dir, item.slug, kTestSuffix), item.testScript);
    }
    for (const auto& child : folder.folders) {
        if (!safeSlug(child.slug)) {
            fail(ctx.result, "Invalid folder name for a directory: " + child.slug);
            continue;
        }
        const auto childDir = dir / pathFromUtf8(child.slug);
        const auto yamlPath = childDir / "folder.yaml";
        if (isSymlink(childDir) || existingIsUnreadable(yamlPath, [&](const std::string& t) {
                return parseFolderYaml(t, child.slug).value.has_value();
            })) {
            markSkipped(ctx, isSymlink(childDir) ? childDir : yamlPath);
            continue;
        }
        std::error_code ec;
        fs::create_directories(childDir, ec);
        if (ec) {
            fail(ctx.result, "Cannot create " + relPath(ctx.root, childDir) + ": " + ec.message());
            continue;
        }
        writeIfChanged(ctx, yamlPath, writeFolderYaml(child),
                       [&](const std::string& t) -> std::optional<std::string> {
                           auto parsed = parseFolderYaml(t, child.slug);
                           if (!parsed.value) {
                               return std::nullopt;
                           }
                           return writeFolderYaml(*parsed.value);
                       });
        saveFolder(ctx, childDir, child);
    }
}

// ---- removing ---------------------------------------------------------------------------

bool isKnownFileName(const std::string& name) {
    return name == "folder.yaml" || endsWith(name, kRequestSuffix) || endsWith(name, kPreSuffix) ||
           endsWith(name, kTestSuffix);
}

/// Deletes the known files and folder-yaml sub-directories of `dir`; keeps and lists the rest.
void removeFolderTree(SaveCtx& ctx, const fs::path& dir) {
    std::error_code ec;
    for (const auto& entry : [&] {
             std::vector<fs::directory_entry> all;
             fs::directory_iterator it(dir, ec);
             for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
                 all.push_back(*it);
             }
             return all;
         }()) {
        const auto& path = entry.path();
        const auto name = utf8(path.filename());
        const bool plainFile = !isSymlink(path) && isRegularFile(path);
        const bool plainDir = !isSymlink(path) && isDirectory(path);
        if (plainDir && isRegularFile(path / "folder.yaml")) {
            removeFolderTree(ctx, path);
        } else if (plainFile && isKnownFileName(name)) {
            std::error_code rmEc;
            fs::remove(path, rmEc);
            if (rmEc) {
                fail(ctx.result,
                     "Cannot delete " + relPath(ctx.root, path) + ": " + rmEc.message());
            }
        } else {
            markSkipped(ctx, path);
        }
    }
    std::error_code emptyEc;
    if (fs::is_empty(dir, emptyEc) && !emptyEc) {
        fs::remove(dir, emptyEc);
    }
}

} // namespace

bool writeFileAtomically(const fs::path& file, std::string_view contents, std::string& error) {
    static constexpr std::string_view kHex = "0123456789abcdef";
    std::random_device rd;
    std::string suffix;
    for (int i = 0; i < 12; ++i) {
        suffix += kHex[rd() % 16];
    }
    fs::path temp = file.parent_path() / ".";
    temp += file.filename();
    temp += pathFromUtf8(".tmp-" + suffix);
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (out) {
            out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
            out.flush();
        }
        if (!out) {
            out.close();
            std::error_code ignored;
            fs::remove(temp, ignored);
            error = "Cannot write " + utf8(file);
            return false;
        }
    }
    std::error_code ec;
    std::error_code permEc;
    const auto status = fs::status(file, permEc);
    if (!permEc && fs::is_regular_file(status)) {
        fs::permissions(temp, status.permissions(), permEc); // best effort
    }
    fs::rename(temp, file, ec);
#ifdef _WIN32
    // On Windows, replacing a file fails with "access denied" while another process (a virus
    // scanner, the search indexer, a file watcher) briefly has it open without sharing delete.
    // That is transient, so retry a few times with a short backoff before giving up.
    constexpr int kRenameRetries = 5;
    constexpr std::chrono::milliseconds kRenameBackoff{20};
    for (int attempt = 1; ec && attempt <= kRenameRetries; ++attempt) {
        std::this_thread::sleep_for(kRenameBackoff * attempt);
        ec.clear();
        fs::rename(temp, file, ec);
    }
#endif
    if (ec) {
        std::error_code ignored;
        fs::remove(temp, ignored);
        error = "Cannot write " + utf8(file) + ": " + ec.message();
        return false;
    }
    return true;
}

LoadResult loadCollection(const fs::path& dir) {
    LoadResult r;
    const auto yamlPath = dir / "collection.yaml";
    if (!isRegularFile(yamlPath)) {
        r.error = "Not a collection: " + utf8(dir) + " has no collection.yaml";
        return r;
    }
    std::string text;
    if (!readFile(yamlPath, text)) {
        r.error = "Cannot read " + utf8(yamlPath);
        return r;
    }
    auto parsed = parseCollectionYaml(text);
    if (!parsed.value) {
        r.error = parsed.error;
        return r;
    }
    r.collection = std::move(*parsed.value);
    LoadCtx ctx{.result = r, .root = dir};
    loadChildren(ctx, dir, r.collection->root);
    return r;
}

SaveResult saveCollection(const fs::path& dir, const core::Collection& c) {
    SaveResult r;
    const auto yamlPath = dir / "collection.yaml";
    if (!isDirectory(dir) || !isRegularFile(yamlPath)) {
        fail(r, "Collection folder " + utf8(dir) + " is no longer available");
        return r;
    }
    if (existingIsUnreadable(yamlPath, [](const std::string& t) {
            return parseCollectionYaml(t).value.has_value();
        })) {
        fail(r, "Not saved: " + utf8(yamlPath) +
                    " cannot be read (broken or saved by a newer version)");
        return r;
    }
    SaveCtx ctx{.result = r, .root = dir};
    writeIfChanged(ctx, yamlPath, writeCollectionYaml(c),
                   [](const std::string& t) -> std::optional<std::string> {
                       auto parsed = parseCollectionYaml(t);
                       if (!parsed.value) {
                           return std::nullopt;
                       }
                       return writeCollectionYaml(*parsed.value);
                   });
    saveFolder(ctx, dir, c.root);
    if (!r.skipped.empty()) {
        fail(r, "Not saved: " + utf8(r.skipped.front()) + " could not be read on disk");
    }
    return r;
}

SaveResult createCollection(const fs::path& dir, const std::string& name) {
    SaveResult r;
    std::error_code ec;
    if (pathExists(dir)) {
        const bool empty = isDirectory(dir) && fs::is_empty(dir, ec) && !ec;
        if (!empty) {
            fail(r, "Folder is not empty: " + utf8(dir));
            return r;
        }
    } else {
        fs::create_directories(dir, ec);
        if (ec) {
            fail(r, "Cannot create " + utf8(dir) + ": " + ec.message());
            return r;
        }
    }
    core::Collection c;
    c.name = name;
    SaveCtx ctx{.result = r, .root = dir};
    writeIfChanged(ctx, dir / "collection.yaml", writeCollectionYaml(c));
    if (r.ok) {
        writeIfChanged(ctx, dir / ".gitignore", "*.local.yaml\n");
    }
    return r;
}

SaveResult removeItemFiles(const fs::path& dir, const core::ItemPath& path, bool isFolder) {
    SaveResult r;
    if (path.empty()) {
        fail(r, "Cannot remove the collection root");
        return r;
    }
    fs::path target = dir;
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (!safeSlug(path[i])) {
            fail(r, "Invalid path: " + path[i]);
            return r;
        }
        target /= pathFromUtf8(path[i]);
        if (i + 1 < path.size() && isSymlink(target)) {
            fail(r, "Refusing to delete through a symbolic link: " + relPath(dir, target));
            return r;
        }
    }
    SaveCtx ctx{.result = r, .root = dir};
    if (isFolder) {
        if (isSymlink(target) || !isRegularFile(target / "folder.yaml")) {
            fail(r, "Not a folder of this collection (no folder.yaml): " + relPath(dir, target));
            return r;
        }
        removeFolderTree(ctx, target);
        return r;
    }
    for (const auto suffix : {kRequestSuffix, kPreSuffix, kTestSuffix}) {
        fs::path file = target;
        file += pathFromUtf8(suffix);
        if (isSymlink(file) || !isRegularFile(file)) {
            continue;
        }
        std::error_code ec;
        fs::remove(file, ec);
        if (ec) {
            fail(r, "Cannot delete " + relPath(dir, file) + ": " + ec.message());
        }
    }
    return r;
}

} // namespace mr::storage
