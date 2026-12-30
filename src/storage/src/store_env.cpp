#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "store_internal.h"
#include "variable_names.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <mr/storage/format.h>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mr::storage {
namespace fs = std::filesystem;
namespace detail {
namespace {

constexpr std::string_view kYamlSuffix = ".yaml";
constexpr std::string_view kLocalSuffix = ".local.yaml";
constexpr std::string_view kRequestYamlSuffix = ".request.yaml";
constexpr std::string_view kCollectionLocal = "collection.local.yaml";

/// True when `text` parses as a local file whose names are all snake_case (a file with a bad
/// name is refused at load, so it is treated as unreadable: never overwritten or deleted).
bool readableLocal(const std::string& text) {
    const auto parsed = parseLocalYaml(text);
    return parsed.value && allSnakeCase(*parsed.value);
}

/// True when `text` parses as an environment file whose names are all snake_case.
bool readableEnvironment(const std::string& text) {
    const auto parsed = parseEnvironmentYaml(text, "x");
    return parsed.value && allSnakeCase(parsed.value->variables);
}

/// "<file>: secret variable "<name>" has a value in a tracked file; it was ignored" for each.
void warnIgnoredSecrets(LoadCtx& ctx, const fs::path& file, const std::vector<std::string>& names) {
    for (const auto& name : names) {
        ctx.result.warnings.push_back(relPath(ctx.root, file) + ": secret variable \"" + name +
                                      "\" has a value in a tracked file; it was ignored");
    }
}

/// The `environments` directory when it holds environments (not a legacy user folder, not a
/// symbolic link); empty path otherwise.
fs::path environmentsDirOf(const fs::path& root) {
    fs::path dir = root / "environments";
    if (isSymlink(dir) || !isDirectory(dir) || isRegularFile(dir / "folder.yaml")) {
        return {};
    }
    return dir;
}

/// The part of `name` before `suffix` when it ends with it, else nullopt.
std::optional<std::string> stripSuffix(const std::string& name, std::string_view suffix) {
    if (!endsWith(name, suffix) || name.size() == suffix.size()) {
        return std::nullopt;
    }
    return name.substr(0, name.size() - suffix.size());
}

/// Reads and parses a local file into `values`; reports it as unreadable on failure.
void loadLocalFile(LoadCtx& ctx, const fs::path& file, core::LocalValues& values) {
    std::string text;
    if (!readFile(file, text)) {
        skip(ctx, file, "cannot read file");
        return;
    }
    auto parsed = parseLocalYaml(text);
    if (!parsed.value) {
        skip(ctx, file, parsed.error);
        return;
    }
    values = std::move(*parsed.value);
}

/// Reads and parses an environment file; reports it as unreadable on failure.
void loadEnvironmentFile(LoadCtx& ctx, core::Collection& c, const fs::path& file,
                         const std::string& slug) {
    std::string text;
    if (!readFile(file, text)) {
        skip(ctx, file, "cannot read file");
        return;
    }
    std::vector<std::string> ignored;
    auto parsed = parseEnvironmentYaml(text, slug, &ignored);
    if (!parsed.value) {
        skip(ctx, file, parsed.error);
        return;
    }
    warnIgnoredSecrets(ctx, file, ignored);
    c.environments.push_back(std::move(*parsed.value));
}

/// True when a local file for `slug` can be written below `dir/environments`.
bool slugUsableForFile(const std::string& slug) {
    return safeSlug(slug) && slug != "folder" && !endsWith(slug, ".local") &&
           !endsWith(slug, ".request");
}

/// The ASCII lower-cased names that occur more than once once case is ignored.
std::set<std::string> clashingNames(const std::vector<std::string>& names) {
    std::map<std::string, int> counts;
    for (const auto& name : names) {
        ++counts[asciiLower(name)];
    }
    std::set<std::string> clashing;
    for (const auto& [name, count] : counts) {
        if (count > 1) {
            clashing.insert(name);
        }
    }
    return clashing;
}

/// The `environments` directory, created when missing. False (and `file` recorded as skipped)
/// when something that is not ours occupies the name.
bool prepareEnvironmentsDir(SaveCtx& ctx, fs::path& dir) {
    dir = ctx.root / "environments";
    if (isSymlink(dir) || (pathExists(dir) && !isDirectory(dir)) ||
        isRegularFile(dir / "folder.yaml")) {
        markSkipped(ctx, dir);
        return false;
    }
    return createDirectoryFor(ctx, dir);
}

/// True when @p line (trimmed) is a pattern that matches the local file @p rel (`/` separators).
bool lineMatchesLocal(std::string_view line, std::string_view rel) {
    return line == "*.local.yaml" || line == "**/*.local.yaml" || line == rel ||
           (!line.empty() && line.front() == '/' && line.substr(1) == rel);
}

/// True when the `.gitignore` text excludes the local file `rel` (`/` separators): the last line
/// that matches decides, so a later `!` negation of the same pattern cancels an earlier cover.
bool gitignoreCovers(const std::string& text, std::string_view rel) {
    std::istringstream in(text);
    std::string line;
    bool covered = false;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.pop_back();
        }
        if (lineMatchesLocal(line, rel)) {
            covered = true;
        } else if (!line.empty() && line.front() == '!' &&
                   lineMatchesLocal(std::string_view(line).substr(1), rel)) {
            covered = false;
        }
    }
    return covered;
}

/// Writes one local file unless it would be created empty; an unparseable file is left alone.
void saveLocalFile(SaveCtx& ctx, const fs::path& file, const core::LocalValues& values) {
    if (values.empty() && !pathExists(file)) {
        return;
    }
    if (!pathExists(file)) {
        if (!ensureLocalIgnored(ctx, file)) {
            return;
        }
    }
    if (existingIsUnreadable(ctx, file, readableLocal)) {
        // An unreadable file loads as no values: an entry that is still empty changes nothing
        // (it was reported at load); only a value that would have to be written is refused.
        if (!values.empty()) {
            markSkipped(ctx, file);
        }
        return;
    }
    writeIfChanged(ctx, file, writeLocalYaml(values),
                   [](const std::string& t) -> std::optional<std::string> {
                       auto parsed = parseLocalYaml(t);
                       if (!parsed.value) {
                           return std::nullopt;
                       }
                       return writeLocalYaml(*parsed.value);
                   });
}

} // namespace

bool ensureLocalIgnored(SaveCtx& ctx, const fs::path& file) {
    const auto ignore = ctx.root / ".gitignore";
    if (!pathExists(ignore)) {
        writeIfChanged(ctx, ignore, "*.local.yaml\n");
        return pathExists(ignore);
    }
    std::string text;
    const auto rel = relPath(ctx.root, file);
    if (!isRegularFile(ignore) || !readFile(ignore, text) || !gitignoreCovers(text, rel)) {
        ctx.result.warning = relPath(ctx.root, ignore) +
                             ": .gitignore does not exclude *.local.yaml; current and secret "
                             "values may be committed";
    }
    return true;
}

void loadEnvironments(LoadCtx& ctx) {
    if (!ctx.result.collection) {
        return;
    }
    auto& c = *ctx.result.collection;
    auto& local = ctx.result.local;
    if (const auto file = ctx.root / std::string(kCollectionLocal); isRegularFile(file)) {
        loadLocalFile(ctx, file, local.collection);
    }
    const auto dir = environmentsDirOf(ctx.root);
    if (dir.empty()) {
        return;
    }
    std::vector<std::pair<fs::path, std::string>> candidates;
    for (const auto& entry : listDir(dir)) {
        const auto& path = entry.path();
        const auto name = utf8(path.filename());
        if (!isRegularFile(path) || name == "folder.yaml" || endsWith(name, kRequestYamlSuffix)) {
            continue;
        }
        if (const auto stem = stripSuffix(name, kLocalSuffix)) {
            loadLocalFile(ctx, path, local.environments[*stem]);
        } else if (const auto slug = stripSuffix(name, kYamlSuffix)) {
            candidates.emplace_back(path, *slug);
        }
    }
    // One bad file must not block every save: files whose stem cannot be a slug, and files whose
    // names differ only in case, are left out and reported; the other environments load.
    std::vector<std::string> usable;
    for (const auto& [path, slug] : candidates) {
        if (slugUsableForFile(slug)) {
            usable.push_back(slug);
        }
    }
    const auto clashing = clashingNames(usable);
    for (const auto& [path, slug] : candidates) {
        if (!slugUsableForFile(slug)) {
            skip(ctx, path, "not a usable environment name");
        } else if (clashing.contains(asciiLower(slug))) {
            skip(ctx, path, "name clash with another environment file");
        } else {
            loadEnvironmentFile(ctx, c, path, slug);
        }
    }
    std::ranges::sort(c.environments, [](const core::Environment& a, const core::Environment& b) {
        const auto la = asciiLower(a.name);
        const auto lb = asciiLower(b.name);
        return la != lb ? la < lb : a.slug < b.slug;
    });
}

void saveEnvironments(SaveCtx& ctx, const core::Collection& c) {
    if (c.environments.empty()) {
        return;
    }
    std::vector<std::string> slugs;
    slugs.reserve(c.environments.size());
    for (const auto& env : c.environments) {
        slugs.push_back(env.slug);
    }
    const auto clashing = clashingNames(slugs);
    if (!clashing.empty()) {
        fail(ctx.result, "Name clash in environments: " + findClash(slugs));
    }
    fs::path dir;
    if (!prepareEnvironmentsDir(ctx, dir)) {
        return;
    }
    for (const auto& env : c.environments) {
        if (!slugUsableForFile(env.slug)) {
            fail(ctx.result, "Invalid environment name for a file: " + env.slug);
            continue;
        }
        if (clashing.contains(asciiLower(env.slug))) {
            continue;
        }
        const auto file = dir / pathFromUtf8(env.slug + std::string(kYamlSuffix));
        if (existingIsUnreadable(ctx, file, readableEnvironment)) {
            markSkipped(ctx, file);
            continue;
        }
        writeIfChanged(ctx, file, writeEnvironmentYaml(env),
                       [&](const std::string& t) -> std::optional<std::string> {
                           auto parsed = parseEnvironmentYaml(t, env.slug);
                           if (!parsed.value) {
                               return std::nullopt;
                           }
                           return writeEnvironmentYaml(*parsed.value);
                       });
    }
}

void loadFolderLocal(LoadCtx& ctx, const fs::path& dir, const std::string& key) {
    const auto file = dir / pathFromUtf8(kFolderLocal);
    if (isRegularFile(file)) {
        loadLocalFile(ctx, file, ctx.result.local.folders[key]);
    }
}

void saveFolderLocals(SaveCtx& ctx, const core::LocalState& local) {
    for (const auto& [key, values] : local.folders) {
        const auto folderDir = ctx.root / pathFromUtf8(key);
        if (key.empty() || !isRegularFile(folderDir / "folder.yaml")) {
            continue;
        }
        saveLocalFile(ctx, folderDir / pathFromUtf8(kFolderLocal), values);
    }
}

bool isReadableLocalFile(const fs::path& file) {
    std::string text;
    return readFile(file, text) && readableLocal(text);
}

} // namespace detail

SaveResult saveLocal(const fs::path& dir, const core::LocalState& local) {
    using namespace detail;
    SaveResult r;
    if (!isDirectory(dir)) {
        fail(r, "Collection folder " + utf8(dir) + " is no longer available");
        return r;
    }
    SaveCtx ctx{.result = r, .root = dir};
    saveLocalFile(ctx, dir / pathFromUtf8(kCollectionLocal), local.collection);
    fs::path envDir;
    bool prepared = false;
    std::vector<std::string> stems;
    stems.reserve(local.environments.size());
    for (const auto& entry : local.environments) {
        stems.push_back(entry.first);
    }
    const auto clashing = clashingNames(stems);
    if (!clashing.empty()) {
        fail(r, "Name clash in environments: " + findClash(stems));
    }
    for (const auto& [slug, values] : local.environments) {
        if (clashing.contains(asciiLower(slug))) {
            continue;
        }
        if (!slugUsableForFile(slug)) {
            fail(r, "Invalid environment name for a file: " + slug);
            continue;
        }
        const auto file = dir / "environments" / pathFromUtf8(slug + std::string(kLocalSuffix));
        if (values.empty() && !pathExists(file)) {
            continue;
        }
        if (!prepared) {
            if (!prepareEnvironmentsDir(ctx, envDir)) {
                break;
            }
            prepared = true;
        }
        saveLocalFile(ctx, file, values);
    }
    saveFolderLocals(ctx, local);
    if (r.ok && !r.skipped.empty()) {
        fail(r, "Not saved: " + utf8(r.skipped.front()) + " could not be read on disk");
    }
    return r;
}

SaveResult removeEnvironmentFiles(const fs::path& dir, const std::string& slug) {
    using namespace detail;
    SaveResult r;
    if (!slugUsableForFile(slug)) {
        fail(r, "Invalid environment name for a file: " + slug);
        return r;
    }
    SaveCtx ctx{.result = r, .root = dir};
    const auto envDir = dir / "environments";
    if (isSymlink(envDir)) {
        markSkipped(ctx, envDir);
        return r;
    }
    // True when the file is gone (or never was). The tracked file goes first and the local file
    // only if that worked: a local file holds values that cannot be recovered.
    const auto remove = [&](const std::string& suffix, bool (*parses)(const std::string&)) {
        const auto file = envDir / pathFromUtf8(slug + suffix);
        if (!pathExists(file)) {
            return true;
        }
        std::string text;
        if (isSymlink(file) || !isRegularFile(file) || !readFile(file, text) || !parses(text)) {
            markSkipped(ctx, file);
            return false;
        }
        std::error_code ec;
        fs::remove(file, ec);
        if (ec) {
            fail(r, "Cannot delete " + relPath(dir, file) + ": " + ec.message());
            return false;
        }
        return true;
    };
    if (remove(std::string(kYamlSuffix), readableEnvironment)) {
        remove(std::string(kLocalSuffix), readableLocal);
    }
    return r;
}

SaveResult renameEnvironmentOnDisk(const fs::path& dir, const std::string& oldSlug,
                                   const std::string& newSlug) {
    using namespace detail;
    SaveResult r;
    for (const auto* slug : {&oldSlug, &newSlug}) {
        if (!slugUsableForFile(*slug)) {
            fail(r, "Invalid environment name for a file: " + *slug);
            return r;
        }
    }
    const auto envDir = dir / "environments";
    if (isSymlink(envDir) || !isDirectory(envDir)) {
        fail(r, "Not an environments folder: " + relPath(dir, envDir));
        return r;
    }
    if (asciiLower(oldSlug) != asciiLower(newSlug) &&
        std::ranges::binary_search(environmentNamesInUse(dir), asciiLower(newSlug))) {
        fail(r, "Cannot rename " + oldSlug + ": " + newSlug + " already exists");
        return r;
    }
    std::vector<std::pair<fs::path, fs::path>> done;
    std::string error;
    for (const auto suffix : {kYamlSuffix, kLocalSuffix}) {
        const auto from = envDir / pathFromUtf8(oldSlug + std::string(suffix));
        const auto to = envDir / pathFromUtf8(newSlug + std::string(suffix));
        if (!pathExists(from)) {
            continue;
        }
        if (!renamePath(from, to, error)) {
            for (const auto& [a, b] : done) {
                std::string ignored;
                renamePath(b, a, ignored);
            }
            fail(r, error);
            return r;
        }
        done.emplace_back(from, to);
        r.written.emplace_back(pathFromUtf8(relPath(dir, to)));
    }
    return r;
}

std::vector<std::string> environmentNamesInUse(const fs::path& dir) {
    using namespace detail;
    std::vector<std::string> names{"folder"};
    std::error_code ec;
    fs::directory_iterator it(dir / "environments", ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const auto name = utf8(it->path().filename());
        std::string stem = name;
        for (const auto suffix : {kLocalSuffix, kRequestYamlSuffix, kYamlSuffix}) {
            if (const auto stripped = stripSuffix(name, suffix)) {
                stem = *stripped;
                break;
            }
        }
        names.push_back(asciiLower(stem));
    }
    std::ranges::sort(names);
    const auto [first, last] = std::ranges::unique(names);
    names.erase(first, last);
    return names;
}

} // namespace mr::storage
