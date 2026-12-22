#include <algorithm>
#include <fstream>
#include <iterator>
#include <mr/storage/format.h>
#include <mr/storage/store.h>
#include <random>
#include <system_error>

namespace mr::storage {
namespace fs = std::filesystem;
namespace {

constexpr std::string_view kRequestSuffix = ".request.yaml";
constexpr std::string_view kPreSuffix = ".pre.js";
constexpr std::string_view kTestSuffix = ".test.js";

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

bool pathExists(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}

std::string relPath(const fs::path& root, const fs::path& p) {
    return p.lexically_relative(root).generic_string();
}

bool endsWith(const std::string& s, std::string_view suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

/// A slug is used as a file name: refuse anything that could leave the folder.
bool safeSlug(const std::string& slug) {
    return !slug.empty() && slug != "." && slug != ".." &&
           slug.find_first_of("/\\") == std::string::npos && slug.find('\0') == std::string::npos;
}

/// Sorted directory entries; empty on error.
std::vector<fs::directory_entry> listDir(const fs::path& dir) {
    std::vector<fs::directory_entry> entries;
    std::error_code ec;
    fs::directory_iterator it(dir, ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        entries.push_back(*it);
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

void skip(LoadResult& r, const fs::path& root, const fs::path& file, const std::string& why) {
    const auto rel = relPath(root, file);
    r.unreadable.emplace_back(rel);
    r.warnings.push_back("Skipped " + rel + ": " + why);
}

/// Where a load is happening: the result being built and the collection directory.
struct LoadCtx {
    LoadResult& result;
    const fs::path& root;
};

/// Fills `folder` (name/order already set) from the directory `dir`.
void loadChildren(LoadCtx& ctx, const fs::path& dir, core::Folder& folder) {
    auto& r = ctx.result;
    const auto& root = ctx.root;
    for (const auto& entry : listDir(dir)) {
        const auto& path = entry.path();
        const auto fname = path.filename().string();
        if (isDirectory(path)) {
            const auto yamlPath = path / "folder.yaml";
            if (!isRegularFile(yamlPath)) {
                continue;
            }
            std::string text;
            if (!readFile(yamlPath, text)) {
                skip(r, root, yamlPath, "cannot read file");
                continue;
            }
            auto parsed = parseFolderYaml(text, fname);
            if (!parsed.value) {
                skip(r, root, yamlPath, parsed.error);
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
                skip(r, root, path, "cannot read file");
                continue;
            }
            auto parsed = parseRequestYaml(text, slug);
            if (!parsed.value) {
                skip(r, root, path, parsed.error);
                continue;
            }
            auto item = std::move(*parsed.value);
            item.slug = slug;
            const auto pre = dir / (slug + std::string(kPreSuffix));
            const auto test = dir / (slug + std::string(kTestSuffix));
            if (isRegularFile(pre)) {
                readFile(pre, item.preRequestScript);
            }
            if (isRegularFile(test)) {
                readFile(test, item.testScript);
            }
            folder.requests.push_back(std::move(item));
        }
    }
}

// ---- saving -----------------------------------------------------------------------------

/// Writes `contents` to `file` unless it already holds exactly that. Records it in `r.written`.
void writeIfChanged(SaveResult& r, const fs::path& root, const fs::path& file,
                    const std::string& contents) {
    std::string existing;
    if (isRegularFile(file) && readFile(file, existing) && existing == contents) {
        return;
    }
    std::string error;
    if (!writeFileAtomically(file, contents, error)) {
        fail(r, error);
        return;
    }
    r.written.emplace_back(relPath(root, file));
}

/// Writes or removes a script file next to its request.
void syncScript(SaveResult& r, const fs::path& root, const fs::path& file,
                const std::string& script) {
    if (script.empty()) {
        if (isRegularFile(file)) {
            std::error_code ec;
            fs::remove(file, ec);
            if (ec) {
                fail(r, "Cannot delete " + relPath(root, file) + ": " + ec.message());
            }
        }
        return;
    }
    writeIfChanged(r, root, file, script);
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

void saveFolder(SaveResult& r, const fs::path& root, const fs::path& dir,
                const core::Folder& folder) {
    for (const auto& item : folder.requests) {
        if (!safeSlug(item.slug)) {
            fail(r, "Invalid request name for a file: " + item.slug);
            continue;
        }
        const auto file = dir / (item.slug + std::string(kRequestSuffix));
        if (existingIsUnreadable(file, [&](const std::string& t) {
                return parseRequestYaml(t, item.slug).value.has_value();
            })) {
            continue;
        }
        writeIfChanged(r, root, file, writeRequestYaml(item));
        syncScript(r, root, dir / (item.slug + std::string(kPreSuffix)), item.preRequestScript);
        syncScript(r, root, dir / (item.slug + std::string(kTestSuffix)), item.testScript);
    }
    for (const auto& child : folder.folders) {
        if (!safeSlug(child.slug)) {
            fail(r, "Invalid folder name for a directory: " + child.slug);
            continue;
        }
        const auto childDir = dir / child.slug;
        const auto yamlPath = childDir / "folder.yaml";
        if (existingIsUnreadable(yamlPath, [&](const std::string& t) {
                return parseFolderYaml(t, child.slug).value.has_value();
            })) {
            continue;
        }
        std::error_code ec;
        fs::create_directories(childDir, ec);
        if (ec) {
            fail(r, "Cannot create " + relPath(root, childDir) + ": " + ec.message());
            continue;
        }
        writeIfChanged(r, root, yamlPath, writeFolderYaml(child));
        saveFolder(r, root, childDir, child);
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
    const auto temp = file.parent_path() / ("." + file.filename().string() + ".tmp-" + suffix);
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
            error = "Cannot write " + file.generic_string();
            return false;
        }
    }
    std::error_code ec;
    fs::rename(temp, file, ec);
    if (ec) {
        std::error_code ignored;
        fs::remove(temp, ignored);
        error = "Cannot write " + file.generic_string() + ": " + ec.message();
        return false;
    }
    return true;
}

LoadResult loadCollection(const fs::path& dir) {
    LoadResult r;
    const auto yamlPath = dir / "collection.yaml";
    if (!isRegularFile(yamlPath)) {
        r.error = "Not a collection: " + dir.generic_string() + " has no collection.yaml";
        return r;
    }
    std::string text;
    if (!readFile(yamlPath, text)) {
        r.error = "Cannot read " + yamlPath.generic_string();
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
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        fail(r, "Cannot create " + dir.generic_string() + ": " + ec.message());
        return r;
    }
    const auto yamlPath = dir / "collection.yaml";
    if (existingIsUnreadable(yamlPath, [](const std::string& t) {
            return parseCollectionYaml(t).value.has_value();
        })) {
        fail(r, "Not saved: " + yamlPath.generic_string() +
                    " cannot be read (broken or saved by a newer version)");
        return r;
    }
    writeIfChanged(r, dir, yamlPath, writeCollectionYaml(c));
    saveFolder(r, dir, dir, c.root);
    return r;
}

SaveResult createCollection(const fs::path& dir, const std::string& name) {
    SaveResult r;
    std::error_code ec;
    if (pathExists(dir)) {
        const bool empty = isDirectory(dir) && fs::is_empty(dir, ec) && !ec;
        if (!empty) {
            fail(r, "Folder is not empty: " + dir.generic_string());
            return r;
        }
    } else {
        fs::create_directories(dir, ec);
        if (ec) {
            fail(r, "Cannot create " + dir.generic_string() + ": " + ec.message());
            return r;
        }
    }
    core::Collection c;
    c.name = name;
    writeIfChanged(r, dir, dir / "collection.yaml", writeCollectionYaml(c));
    if (r.ok) {
        writeIfChanged(r, dir, dir / ".gitignore", "*.local.yaml\n");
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
    for (const auto& part : path) {
        if (!safeSlug(part)) {
            fail(r, "Invalid path: " + part);
            return r;
        }
        target /= part;
    }
    std::error_code ec;
    if (isFolder) {
        if (!isRegularFile(target / "folder.yaml")) {
            fail(r, "Not a folder of this collection (no folder.yaml): " + relPath(dir, target));
            return r;
        }
        fs::remove_all(target, ec);
        if (ec) {
            fail(r, "Cannot delete " + relPath(dir, target) + ": " + ec.message());
        }
        return r;
    }
    for (const auto suffix : {kRequestSuffix, kPreSuffix, kTestSuffix}) {
        const fs::path file = target.string() + std::string(suffix);
        if (!isRegularFile(file)) {
            continue;
        }
        fs::remove(file, ec);
        if (ec) {
            fail(r, "Cannot delete " + relPath(dir, file) + ": " + ec.message());
        }
    }
    return r;
}

} // namespace mr::storage
