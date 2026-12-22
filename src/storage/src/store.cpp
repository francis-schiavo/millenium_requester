#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <functional>
#include <initializer_list>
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
    const auto folderDirs = folderDirsOf(dir);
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
            // A request and a folder of one name (a git merge can do that) would share every
            // operation on that path: the folder wins, the request is left alone.
            if (const auto clash = folderDirs.find(asciiLower(slug)); clash != folderDirs.end()) {
                skip(ctx, path, "name clash with folder " + clash->second);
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

/// Writes or removes a script file next to its request. An empty script deletes the file only
/// when the request file existed before this save: a script next to a request we have not
/// written yet is the user's own file.
void syncScript(SaveCtx& ctx, const fs::path& file, const std::string& script,
                bool requestExisted) {
    if (!script.empty()) {
        writeIfChanged(ctx, file, script);
        return;
    }
    if (!requestExisted || !pathExists(file)) {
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
        const auto pre = withSuffix(dir, item.slug, kPreSuffix);
        const auto test = withSuffix(dir, item.slug, kTestSuffix);
        if (existsButUnreadable(pre) || existsButUnreadable(test)) {
            markSkipped(ctx, existsButUnreadable(pre) ? pre : test);
            continue;
        }
        if (existingIsUnreadable(file, [&](const std::string& t) {
                return parseRequestYaml(t, item.slug).value.has_value();
            })) {
            markSkipped(ctx, file);
            continue;
        }
        const bool existed = pathExists(file);
        writeIfChanged(ctx, file, writeRequestYaml(item),
                       [&](const std::string& t) -> std::optional<std::string> {
                           auto parsed = parseRequestYaml(t, item.slug);
                           if (!parsed.value) {
                               return std::nullopt;
                           }
                           return writeRequestYaml(*parsed.value);
                       });
        syncScript(ctx, withSuffix(dir, item.slug, kPreSuffix), item.preRequestScript, existed);
        syncScript(ctx, withSuffix(dir, item.slug, kTestSuffix), item.testScript, existed);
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
        if (std::error_code emptyEc; isDirectory(childDir) && !pathExists(yamlPath) &&
                                     !(fs::is_empty(childDir, emptyEc) && !emptyEc)) {
            // A directory of someone else's files: writing folder.yaml would adopt them.
            fail(ctx.result, relPath(ctx.root, childDir) +
                                 " is not a folder of this collection any more; restore its "
                                 "folder.yaml to save its requests");
            markSkipped(ctx, childDir);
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

/// Removes `file`, failing the result on error.
void removeFile(SaveCtx& ctx, const fs::path& file) {
    std::error_code ec;
    fs::remove(file, ec);
    if (ec) {
        fail(ctx.result, "Cannot delete " + relPath(ctx.root, file) + ": " + ec.message());
    }
}

/// True when `<slug>.request.yaml` in `dir` is a request the loader takes in: it parses, its
/// scripts can be read and no sibling folder has the same name.
bool isOurRequest(const fs::path& dir, const std::string& slug,
                  const std::map<std::string, std::string>& folderDirs) {
    const auto file = withSuffix(dir, slug, kRequestSuffix);
    if (slug.empty() || isSymlink(file) || !isRegularFile(file) ||
        folderDirs.contains(asciiLower(slug))) {
        return false;
    }
    std::string text;
    if (!readFile(file, text) || !parseRequestYaml(text, slug).value) {
        return false;
    }
    return !existsButUnreadable(withSuffix(dir, slug, kPreSuffix)) &&
           !existsButUnreadable(withSuffix(dir, slug, kTestSuffix));
}

/// True when `dir/folder.yaml` is a regular file that parses.
bool hasReadableFolderYaml(const fs::path& dir) {
    const auto yamlPath = dir / "folder.yaml";
    std::string text;
    return !isSymlink(yamlPath) && isRegularFile(yamlPath) && readFile(yamlPath, text) &&
           parseFolderYaml(text, utf8(dir.filename())).value.has_value();
}

/// The slug of `name` if it ends in one of `suffixes`, else empty.
std::string stemOf(const std::string& name, std::initializer_list<std::string_view> suffixes) {
    for (const auto suffix : suffixes) {
        if (endsWith(name, suffix)) {
            return name.substr(0, name.size() - suffix.size());
        }
    }
    return {};
}

/// What `removeFolderTree` will do, decided before anything is deleted.
struct RemovalPlan {
    std::vector<fs::path> files;   ///< Files to delete.
    std::vector<fs::path> dirs;    ///< Directories to remove if empty, deepest first.
    std::vector<fs::path> skipped; ///< Entries kept.
};

/// Classifies everything below `dir` (whose folder.yaml parses) without touching the disk:
/// folder.yaml, the requests the loader takes in with their scripts, and sub-folders under the
/// same rule are ours; everything else (files that do not parse, stray scripts, notes, plain
/// directories, symlinks) is kept. Deciding first keeps the result independent of the order
/// in which the file system lists entries.
void planRemoval(const fs::path& dir, RemovalPlan& plan) {
    const auto folderDirs = folderDirsOf(dir);
    std::vector<fs::path> all;
    {
        std::error_code ec;
        fs::directory_iterator it(dir, ec);
        for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
            all.push_back(it->path());
        }
    }
    std::ranges::sort(all);
    for (const auto& path : all) {
        const auto name = utf8(path.filename());
        const bool plainFile = !isSymlink(path) && isRegularFile(path);
        const bool plainDir = !isSymlink(path) && isDirectory(path);
        const bool ours =
            plainFile && (name == "folder.yaml" ||
                          isOurRequest(dir, stemOf(name, {kRequestSuffix, kPreSuffix, kTestSuffix}),
                                       folderDirs));
        if (plainDir && isRegularFile(path / "folder.yaml") && hasReadableFolderYaml(path)) {
            planRemoval(path, plan);
        } else if (ours) {
            plan.files.push_back(path);
        } else {
            plan.skipped.push_back(path);
        }
    }
    plan.dirs.push_back(dir); // after its sub-directories: deepest first
}

/// Deletes what the loader would take in from `dir` (see `planRemoval`); keeps and lists the
/// rest. Each directory is removed only if it ends up empty.
void removeFolderTree(SaveCtx& ctx, const fs::path& dir) {
    RemovalPlan plan;
    planRemoval(dir, plan);
    for (const auto& path : plan.skipped) {
        markSkipped(ctx, path);
    }
    for (const auto& file : plan.files) {
        removeFile(ctx, file);
    }
    for (const auto& d : plan.dirs) {
        std::error_code emptyEc;
        if (fs::is_empty(d, emptyEc) && !emptyEc) {
            fs::remove(d, emptyEc);
        }
    }
}

/// Renames `from` to `to`; a change of ASCII case only goes through a temporary name.
bool renamePath(const fs::path& from, const fs::path& to, std::string& error) {
    std::error_code ec;
    if (asciiLower(utf8(from.filename())) == asciiLower(utf8(to.filename()))) {
        fs::path temp = from;
        temp += pathFromUtf8(".rename-tmp");
        fs::rename(from, temp, ec);
        if (!ec) {
            fs::rename(temp, to, ec);
            if (ec) {
                std::error_code ignored;
                fs::rename(temp, from, ignored);
            }
        }
    } else {
        fs::rename(from, to, ec);
    }
    if (ec) {
        error = "Cannot rename " + utf8(from.filename()) + " to " + utf8(to.filename()) + ": " +
                ec.message();
        return false;
    }
    return true;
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
        if (!hasReadableFolderYaml(target)) {
            fail(r, "Not deleted: " + relPath(dir, target / "folder.yaml") +
                        " could not be read on disk");
            return r;
        }
        removeFolderTree(ctx, target);
        return r;
    }
    const fs::path parent = target.parent_path();
    const std::string& slug = path.back();
    if (!isOurRequest(parent, slug, folderDirsOf(parent))) {
        // Missing, broken or clashing: its files (and any stray scripts) are not ours to delete.
        for (const auto suffix : {kRequestSuffix, kPreSuffix, kTestSuffix}) {
            if (const auto file = withSuffix(parent, slug, suffix); pathExists(file)) {
                markSkipped(ctx, file);
            }
        }
        return r;
    }
    for (const auto suffix : {kRequestSuffix, kPreSuffix, kTestSuffix}) {
        if (const auto file = withSuffix(parent, slug, suffix);
            !isSymlink(file) && isRegularFile(file)) {
            removeFile(ctx, file);
        }
    }
    return r;
}

std::vector<std::string> namesInUse(const fs::path& folderDir, std::string_view except) {
    std::vector<std::string> names;
    std::error_code ec;
    fs::directory_iterator it(folderDir, ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const auto name = utf8(it->path().filename());
        const bool isDir = isDirectory(it->path());
        const auto stem =
            isDir ? std::string{} : stemOf(name, {kRequestSuffix, kPreSuffix, kTestSuffix});
        if (!except.empty() && (isDir ? name == except : stem == except)) {
            continue;
        }
        names.push_back(asciiLower(stem.empty() ? name : stem));
    }
    std::ranges::sort(names);
    const auto [first, last] = std::ranges::unique(names);
    names.erase(first, last);
    return names;
}

SaveResult renameItemOnDisk(const fs::path& dir, const core::ItemPath& path,
                            const std::string& newSlug, bool isFolder) {
    SaveResult r;
    if (path.empty() || !safeSlug(newSlug)) {
        fail(r, "Invalid name for a file: " + newSlug);
        return r;
    }
    fs::path parent = dir;
    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        if (!safeSlug(path[i])) {
            fail(r, "Invalid path: " + path[i]);
            return r;
        }
        parent /= pathFromUtf8(path[i]);
        if (isSymlink(parent)) {
            fail(r, "Refusing to rename through a symbolic link: " + relPath(dir, parent));
            return r;
        }
    }
    const std::string& oldSlug = path.back();
    if (!safeSlug(oldSlug)) {
        fail(r, "Invalid path: " + oldSlug);
        return r;
    }
    if (std::ranges::binary_search(namesInUse(parent, oldSlug), asciiLower(newSlug))) {
        fail(r, "Cannot rename " + oldSlug + ": " + newSlug + " already exists");
        return r;
    }
    SaveCtx ctx{.result = r, .root = dir};
    std::string error;
    if (isFolder) {
        const auto from = parent / pathFromUtf8(oldSlug);
        if (isSymlink(from) || !isDirectory(from)) {
            fail(r, "Not a folder of this collection: " + relPath(dir, from));
            return r;
        }
        if (!renamePath(from, parent / pathFromUtf8(newSlug), error)) {
            fail(r, error);
        }
        return r;
    }
    for (const auto suffix : {kRequestSuffix, kPreSuffix, kTestSuffix}) {
        const auto from = withSuffix(parent, oldSlug, suffix);
        if (!pathExists(from)) {
            continue;
        }
        if (!renamePath(from, withSuffix(parent, newSlug, suffix), error)) {
            fail(r, error);
            return r;
        }
        ctx.result.written.emplace_back(
            pathFromUtf8(relPath(dir, withSuffix(parent, newSlug, suffix))));
    }
    return r;
}

} // namespace mr::storage
