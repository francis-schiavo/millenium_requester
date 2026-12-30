#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "store_internal.h"
#include "variable_names.h"

#include <algorithm>
#include <cctype>
#include <chrono> // IWYU pragma: keep (used under _WIN32)
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <ios>
#include <map>
#include <mr/storage/format.h>
#include <mr/storage/store.h>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <system_error>
#include <thread> // IWYU pragma: keep (used under _WIN32)
#include <utility>
#include <vector>

namespace mr::storage {
using namespace detail;
namespace fs = std::filesystem;
namespace {

// ---- loading ----------------------------------------------------------------------------

/// Fills `folder` (name/order already set) from the directory `dir`.
void loadChildren(LoadCtx& ctx, const fs::path& dir, core::Folder& folder) {
    const auto folderDirs = folderDirsOf(dir);
    loadFolderScripts(ctx, dir, folder);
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
            loadFolderLocal(ctx, path, relPath(ctx.root, path));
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
            // `_folder.pre.js` is the folder's script, not that of a request called `_folder`.
            if (!isReservedScriptStem(slug)) {
                for (const auto& [suffix, target] : {std::pair{kPreSuffix, &item.preRequestScript},
                                                     std::pair{kTestSuffix, &item.testScript}}) {
                    const auto script = withSuffix(dir, slug, suffix);
                    if (!readScript(script, *target)) {
                        const auto rel = relPath(ctx.root, script);
                        skip(ctx, path,
                             (isSymlink(script) ? rel + " is a symbolic link (not followed)"
                                                : "could not read " + rel) +
                                 "; the request is not loaded and its files are kept");
                        scriptsOk = false;
                        break;
                    }
                }
            }
            if (scriptsOk) {
                folder.requests.push_back(std::move(item));
            }
        }
    }
}

// ---- saving -----------------------------------------------------------------------------

void saveFolder(SaveCtx& ctx, const fs::path& dir, const core::Folder& folder, bool folderExisted) {
    saveFolderScripts(ctx, dir, folder, folderExisted);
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
        const bool ownScripts = !isReservedScriptStem(item.slug);
        if (ownScripts) {
            const fs::path* unreadable = existsButUnreadable(ctx, pre)    ? &pre
                                         : existsButUnreadable(ctx, test) ? &test
                                                                          : nullptr;
            if (unreadable != nullptr) {
                markSkipped(ctx, *unreadable);
                continue;
            }
        }
        if (existingIsUnreadable(ctx, file, [&](const std::string& t) {
                return parseRequestYaml(t, item.slug).value.has_value();
            })) {
            markSkipped(ctx, file);
            continue;
        }
        const bool existed = pathExists(file);
        // The YAML of a request is remembered with the request it came from, so an unchanged
        // request is not written out again just to be compared.
        const SaveCacheEntry* known = cachedEntry(ctx, file);
        const bool sameRequest = known != nullptr && known->request && *known->request == item;
        if (sameRequest && known->canonicalIsContents && !known->digest.empty()) {
            // A large file holding exactly this request's YAML, whose bytes the cache does not
            // keep: unchanged while its stamp still matches (no need to write it out to compare).
            std::string ignored;
            SaveCacheEntry* hit = nullptr;
            bool gotBytes = true;
            if (readForSave(ctx, file, ignored, &hit, &gotBytes) && !gotBytes) {
                if (ownScripts) {
                    syncScript(ctx, pre, item.preRequestScript, existed);
                    syncScript(ctx, test, item.testScript, existed);
                }
                continue;
            }
        }
        const auto canonicalKnown = sameRequest ? canonicalText(*known) : std::nullopt;
        const std::string contents = canonicalKnown ? *canonicalKnown : writeRequestYaml(item);
        writeIfChanged(ctx, file, contents,
                       [&](const std::string& t) -> std::optional<std::string> {
                           auto parsed = parseRequestYaml(t, item.slug);
                           if (!parsed.value) {
                               return std::nullopt;
                           }
                           return writeRequestYaml(*parsed.value);
                       });
        if (auto* seen = cachedEntry(ctx, file); seen != nullptr && canonicalIs(*seen, contents)) {
            seen->request = item;
        }
        if (ownScripts) {
            syncScript(ctx, pre, item.preRequestScript, existed);
            syncScript(ctx, test, item.testScript, existed);
        }
    }
    for (const auto& child : folder.folders) {
        if (!safeSlug(child.slug)) {
            fail(ctx.result, "Invalid folder name for a directory: " + child.slug);
            continue;
        }
        const auto childDir = dir / pathFromUtf8(child.slug);
        const auto yamlPath = childDir / "folder.yaml";
        if (isSymlink(childDir) || existingIsUnreadable(ctx, yamlPath, [&](const std::string& t) {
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
        const bool childExisted = pathExists(yamlPath);
        if (!createDirectoryFor(ctx, childDir)) {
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
        saveFolder(ctx, childDir, child, childExisted);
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
    if (isReservedScriptStem(slug)) {
        return true; // it owns no scripts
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
        const auto stem = stemOf(name, {kRequestSuffix, kPreSuffix, kTestSuffix});
        // `_collection.pre.js` and friends belong to no request (and, below the root, to nobody).
        const bool reservedScript = isReservedScriptStem(stem) && !endsWith(name, kRequestSuffix);
        const bool ours =
            plainFile &&
            (name == "folder.yaml" || (name == kFolderLocal && isReadableLocalFile(path)) ||
             (isFolderScriptFile(path, all) && !existsButUnreadable(path)) ||
             (!reservedScript && isOurRequest(dir, stem, folderDirs)));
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

} // namespace

bool writeFileAtomically(const fs::path& file, std::string_view contents, std::string& error) {
    WrittenStamp ignored;
    return writeFileAtomicallyStamped(file, contents, error, ignored);
}

bool detail::writeFileAtomicallyStamped(const fs::path& file, std::string_view contents,
                                        std::string& error, WrittenStamp& stamp) {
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
    // The stamp of our bytes, before the rename (which keeps it): stat'ing the target after the
    // rename could record the stamp of another program's write that came in between.
    stamp.ok = fileStampOf(temp, stamp.size, stamp.mtime);
    callBeforeRenameHook(temp, file);
    fs::rename(temp, file, ec);
#ifdef _WIN32
    // On Windows, replacing a file fails with "access denied" while another process (a virus
    // scanner, the search indexer, a file watcher) briefly has it open without sharing delete.
    // That is transient, so retry a few times with a short backoff before giving up; any other
    // error fails at once.
    constexpr int kRenameRetries = 5;
    constexpr std::chrono::milliseconds kRenameBackoff{20};
    for (int attempt = 1; isTransientRenameError(ec) && attempt <= kRenameRetries; ++attempt) {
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

namespace {

/// The refusal text for the variable names of `c` and `local` that are not snake_case, or empty:
/// names declared in collection.yaml and environments/<slug>.yaml and keys of the local files, in
/// file order (collection.yaml, collection.local.yaml, then each environment slug in order, its
/// stored file before its local file; orphan local files count too).
std::string badVariableNamesOf(const core::Collection& c, const core::LocalState& local) {
    detail::BadNames bad;
    bad.addDeclared(c.variables, "collection.yaml");
    bad.addCurrent(local.collection, "collection.local.yaml");
    std::map<std::string, const core::Environment*, std::less<>> slugs;
    for (const auto& env : c.environments) {
        slugs.emplace(env.slug, &env);
    }
    for (const auto& entry : local.environments) {
        slugs.emplace(entry.first, nullptr);
    }
    for (const auto& [slug, env] : slugs) {
        if (env != nullptr) {
            bad.addDeclared(env->variables, "environments/" + slug + ".yaml");
        }
        if (const auto it = local.environments.find(slug); it != local.environments.end()) {
            bad.addCurrent(it->second, "environments/" + slug + ".local.yaml");
        }
    }
    return bad.error();
}

/// Adds the bad names of the folders below `folder` (at `prefix`, '/'-joined): each folder's
/// `folder.yaml`, then its `folder.local.yaml`, then its sub-folders, in model order.
void addFolderBadNames(detail::BadNames& bad, const core::Folder& folder,
                       const core::LocalState& local, const std::string& prefix) {
    for (const core::Folder& child : folder.folders) {
        const std::string key = prefix.empty() ? child.slug : prefix + "/" + child.slug;
        bad.addDeclared(child.variables, key + "/folder.yaml");
        if (const auto it = local.folders.find(key); it != local.folders.end()) {
            bad.addCurrent(it->second, key + "/folder.local.yaml");
        }
        addFolderBadNames(bad, child, local, key);
    }
}

std::string badFolderVariableNamesOf(const core::Collection& c, const core::LocalState& local) {
    detail::BadNames bad;
    addFolderBadNames(bad, c.root, local, "");
    return bad.error();
}

} // namespace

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
    std::vector<std::string> ignoredSecrets;
    auto parsed = parseCollectionYaml(text, &ignoredSecrets);
    if (!parsed.value) {
        r.error = parsed.error;
        return r;
    }
    r.collection = std::move(*parsed.value);
    for (const auto& name : ignoredSecrets) {
        r.warnings.push_back("collection.yaml: secret variable \"" + name +
                             "\" has a value in a tracked file; it was ignored");
    }
    LoadCtx ctx{.result = r, .root = dir};
    loadEnvironments(ctx);
    if (std::string bad = badVariableNamesOf(*r.collection, r.local); !bad.empty()) {
        LoadResult refused;
        refused.error = std::move(bad);
        return refused;
    }
    loadChildren(ctx, dir, r.collection->root);
    if (std::string bad = badFolderVariableNamesOf(*r.collection, r.local); !bad.empty()) {
        LoadResult refused;
        refused.error = std::move(bad);
        return refused;
    }
    return r;
}

namespace {

/// `saveCollection`, recording the directories it creates in `createdDirs` (when set).
SaveResult saveCollectionImpl(const fs::path& dir, const core::Collection& c, SaveCache* cache,
                              std::vector<fs::path>* createdDirs) {
    SaveResult r;
    if (cache != nullptr) {
        SaveCacheAccess::startSave(*cache);
    }
    const auto yamlPath = dir / "collection.yaml";
    if (!isDirectory(dir) || !isRegularFile(yamlPath)) {
        fail(r, "Collection folder " + utf8(dir) + " is no longer available");
        return r;
    }
    SaveCtx ctx{.result = r, .root = dir, .cache = cache, .createdDirs = createdDirs};
    if (existingIsUnreadable(ctx, yamlPath, [](const std::string& t) {
            const auto parsed = parseCollectionYaml(t);
            return parsed.value && allSnakeCase(parsed.value->variables);
        })) {
        std::string text;
        std::optional<core::Collection> parsedOk;
        if (readFile(yamlPath, text)) {
            parsedOk = parseCollectionYaml(text).value;
        }
        if (parsedOk) {
            // It parses, so the only reason left is a variable name that is not snake_case.
            BadNames bad;
            bad.addDeclared(parsedOk->variables, "collection.yaml");
            fail(r, "Not saved: " + bad.error());
        } else {
            fail(r, "Not saved: " + utf8(yamlPath) +
                        " cannot be read (broken or saved by a newer version)");
        }
        return r;
    }
    writeIfChanged(ctx, yamlPath, writeCollectionYaml(c),
                   [](const std::string& t) -> std::optional<std::string> {
                       auto parsed = parseCollectionYaml(t);
                       if (!parsed.value) {
                           return std::nullopt;
                       }
                       return writeCollectionYaml(*parsed.value);
                   });
    saveFolder(ctx, dir, c.root, true);
    saveEnvironments(ctx, c);
    if (!r.skipped.empty()) {
        fail(r, "Not saved: " + utf8(r.skipped.front()) + " could not be read on disk");
    }
    return r;
}

} // namespace

SaveResult saveCollection(const fs::path& dir, const core::Collection& c, SaveCache* cache) {
    return saveCollectionImpl(dir, c, cache, nullptr);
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

namespace {

/// `text` with every occurrence of `from` replaced by `to`.
std::string replaceAll(std::string text, const std::string& from, const std::string& to) {
    if (from.empty()) {
        return text;
    }
    for (auto pos = text.find(from); pos != std::string::npos;
         pos = text.find(from, pos + to.size())) {
        text.replace(pos, from.size(), to);
    }
    return text;
}

/// Removes each of `dirs` that is empty, last first (they were created parents first).
void removeEmptyDirs(const std::vector<fs::path>& dirs) {
    for (const auto& d : std::views::reverse(dirs)) {
        std::error_code ec;
        if (fs::is_empty(d, ec) && !ec) {
            fs::remove(d, ec);
        }
    }
}

/// A name for a temporary folder: `.mr-new-<12 hex digits>`.
std::string temporaryFolderName() {
    static constexpr std::string_view kHex = "0123456789abcdef";
    std::random_device rd;
    std::string name = ".mr-new-";
    for (int i = 0; i < 12; ++i) {
        name += kHex[rd() % 16];
    }
    return name;
}

/// createCollection + saveCollection of `c` into `dir` (missing or empty), recording the
/// directories created below `dir` in `createdDirs`. `written` lists both steps' files.
SaveResult writeCollectionFiles(const fs::path& dir, const core::Collection& c,
                                std::vector<fs::path>& createdDirs) {
    SaveResult created = createCollection(dir, c.name);
    if (!created.ok) {
        return created;
    }
    SaveResult saved = saveCollectionImpl(dir, c, nullptr, &createdDirs);
    saved.written.insert(saved.written.begin(), created.written.begin(), created.written.end());
    return saved;
}

/// `dir` does not exist: writes everything into a temporary folder next to it and renames that
/// to `dir` at the end, so a failure leaves nothing (the temporary folder is all ours).
SaveResult writeThroughTemporaryFolder(const fs::path& dir, const core::Collection& c) {
    SaveResult r;
    fs::path parent = dir.parent_path();
    if (parent.empty()) {
        parent = ".";
    }
    // Missing parents are created; on failure those still empty are removed again.
    std::vector<fs::path> createdParents;
    for (fs::path up = parent; !up.empty() && !pathExists(up); up = up.parent_path()) {
        createdParents.insert(createdParents.begin(), up);
        if (up == up.parent_path()) {
            break;
        }
    }
    std::error_code ec;
    fs::create_directories(parent, ec);
    if (ec) {
        removeEmptyDirs(createdParents);
        fail(r, "Cannot create " + utf8(parent) + ": " + ec.message());
        return r;
    }
    const fs::path temp = parent / pathFromUtf8(temporaryFolderName());
    std::vector<fs::path> createdDirs;
    SaveResult saved = writeCollectionFiles(temp, c, createdDirs);
    if (saved.ok) {
        // renamePath retries the transient errors of Windows (a virus scanner or the indexer
        // holding a file just written), so a complete write is not thrown away for them.
        // `dir` is checked again just before the rename: on POSIX the rename would replace an
        // empty directory created there since the check of writeNewCollection.
        bool appeared = false;
        if (std::string error; !renamePath(temp, dir, error, &appeared)) {
            const std::string prefix =
                "Cannot rename " + utf8(temp.filename()) + " to " + utf8(dir.filename()) + ": ";
            fail(saved,
                 appeared ? std::string(kChooseEmptyFolder)
                          : "Cannot create " + utf8(dir) + ": " +
                                (error.starts_with(prefix) ? error.substr(prefix.size()) : error));
        }
    }
    if (!saved.ok) {
        fs::remove_all(temp, ec);
        removeEmptyDirs(createdParents);
        saved.error = replaceAll(saved.error, utf8(temp), utf8(dir));
        saved.written.clear();
        saved.skipped.clear();
    }
    return saved;
}

/// `dir` is an existing empty folder: writes into it; on failure removes the files written and
/// the directories created (each only if empty), deepest first, never `dir` itself. A file that
/// cannot be removed stays listed in `written` and is named in the error.
SaveResult writeIntoEmptyFolder(const fs::path& dir, const core::Collection& c) {
    std::vector<fs::path> createdDirs;
    SaveResult saved = writeCollectionFiles(dir, c, createdDirs);
    if (saved.ok) {
        return saved;
    }
    std::vector<fs::path> left;
    for (const auto& rel : saved.written) {
        std::error_code ec;
        fs::remove(dir / rel, ec);
        if (ec) {
            saved.error += "; could not remove " + utf8(rel) + ": " + ec.message();
            left.push_back(rel);
        }
    }
    saved.written = std::move(left);
    removeEmptyDirs(createdDirs);
    return saved;
}

} // namespace

SaveResult writeNewCollection(const fs::path& dir, const core::Collection& c) {
    std::error_code ec;
    const bool exists = pathExists(dir);
    if (exists && !(isDirectory(dir) && fs::is_empty(dir, ec) && !ec)) {
        SaveResult r;
        fail(r, std::string(kChooseEmptyFolder));
        return r;
    }
    core::Collection toWrite = c;
    for (auto& v : toWrite.variables) {
        if (v.secret) {
            v.value.clear();
        }
    }
    for (auto& env : toWrite.environments) {
        for (auto& v : env.variables) {
            if (v.secret) {
                v.value.clear();
            }
        }
    }
    return exists ? writeIntoEmptyFolder(dir, toWrite) : writeThroughTemporaryFolder(dir, toWrite);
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
        for (const auto suffix : requestFileSuffixes(slug)) {
            if (const auto file = withSuffix(parent, slug, suffix); pathExists(file)) {
                markSkipped(ctx, file);
            }
        }
        return r;
    }
    for (const auto suffix : requestFileSuffixes(slug)) {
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
    if (isRegularFile(folderDir / "collection.yaml")) {
        names.emplace_back("environments");
    }
    names.emplace_back(kFolderScriptStem);
    names.emplace_back(kCollectionScriptStem);
    std::ranges::sort(names);
    const auto [first, last] = std::ranges::unique(names);
    names.erase(first, last);
    return names;
}

/// Resolves `dir` / `slugs...` for `verb` ("rename", "move"): every slug must be safe and no
/// step may be a symbolic link. Sets `r` and returns false on a refusal.
static bool resolveDir(const fs::path& dir, std::span<const std::string> slugs,
                       std::string_view verb, fs::path& out, SaveResult& r) {
    out = dir;
    for (const auto& slug : slugs) {
        if (!safeSlug(slug)) {
            fail(r, "Invalid path: " + slug);
            return false;
        }
        out /= pathFromUtf8(slug);
        if (isSymlink(out)) {
            fail(r, "Refusing to " + std::string(verb) +
                        " through a symbolic link: " + relPath(dir, out));
            return false;
        }
    }
    return true;
}

SaveResult renameItemOnDisk(const fs::path& dir, const core::ItemPath& path,
                            const std::string& newSlug, bool isFolder) {
    SaveResult r;
    if (path.empty() || !safeSlug(newSlug)) {
        fail(r, "Invalid name for a file: " + newSlug);
        return r;
    }
    fs::path parent;
    if (!resolveDir(dir, std::span(path).first(path.size() - 1), "rename", parent, r)) {
        return r;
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
    // A failed rename puts back the files already renamed, so the request and its scripts never
    // end up under different names.
    std::vector<std::pair<fs::path, fs::path>> steps;
    for (const auto suffix : requestFileSuffixes(oldSlug)) {
        if (const auto from = withSuffix(parent, oldSlug, suffix); pathExists(from)) {
            steps.emplace_back(from, withSuffix(parent, newSlug, suffix));
        }
    }
    // On failure `r` already has the error and lists what stayed renamed: both ways return it.
    (void)renameAllOrUndo(dir, steps, r);
    return r;
}

SaveResult moveItemOnDisk(const fs::path& dir, const core::ItemPath& path,
                          const core::ItemPath& newParent, const std::string& newSlug,
                          bool isFolder) {
    SaveResult r;
    if (path.empty() || !safeSlug(newSlug)) {
        fail(r, "Invalid name for a file: " + newSlug);
        return r;
    }
    fs::path parent;
    fs::path target;
    if (!resolveDir(dir, std::span(path).first(path.size() - 1), "move", parent, r) ||
        !resolveDir(dir, newParent, "move", target, r)) {
        return r;
    }
    const std::string& oldSlug = path.back();
    if (!safeSlug(oldSlug)) {
        fail(r, "Invalid path: " + oldSlug);
        return r;
    }
    if (isFolder && newParent.size() >= path.size() &&
        std::equal(path.begin(), path.end(), newParent.begin(),
                   [](const std::string& a, const std::string& b) {
                       return asciiLower(a) == asciiLower(b);
                   })) {
        fail(r, "Cannot move " + oldSlug + " into itself");
        return r;
    }
    if (!isDirectory(target)) {
        fail(r, "Not a folder of this collection: " + relPath(dir, target));
        return r;
    }
    const bool sameDir = parent == target;
    if (sameDir && oldSlug == newSlug) {
        return r;
    }
    if (std::ranges::binary_search(namesInUse(target, sameDir ? oldSlug : std::string_view{}),
                                   asciiLower(newSlug))) {
        const auto where = newParent.empty() ? std::string("the collection") : relPath(dir, target);
        fail(r, "Cannot move " + oldSlug + ": " + newSlug + " already exists in " + where);
        return r;
    }
    std::string error;
    if (isFolder) {
        const auto from = parent / pathFromUtf8(oldSlug);
        if (isSymlink(from) || !isDirectory(from)) {
            fail(r, "Not a folder of this collection: " + relPath(dir, from));
            return r;
        }
        if (!renamePath(from, target / pathFromUtf8(newSlug), error)) {
            fail(r, error);
        }
        return r;
    }
    // Scripts first, the request file last, so a request is never half-visible at the target.
    std::vector<std::pair<fs::path, fs::path>> steps;
    auto suffixes = requestFileSuffixes(oldSlug); // the request file is first: move it last
    std::ranges::rotate(suffixes, suffixes.begin() + 1);
    for (const auto suffix : suffixes) {
        if (const auto from = withSuffix(parent, oldSlug, suffix); pathExists(from)) {
            steps.emplace_back(from, withSuffix(target, newSlug, suffix));
        }
    }
    // On failure `r` already has the error and lists what stayed renamed: both ways return it.
    (void)renameAllOrUndo(dir, steps, r);
    return r;
}

} // namespace mr::storage
