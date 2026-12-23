#include "store_internal.h"

#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mr::storage::detail {

fs::path withSuffix(const fs::path& dir, const std::string& slug, std::string_view suffix) {
    fs::path p = dir / pathFromUtf8(slug);
    p += pathFromUtf8(suffix);
    return p;
}

bool readScript(const fs::path& file, std::string& out) {
    if (!pathExists(file)) {
        return true;
    }
    // Like request YAML, a script is read only when it is a plain file, never through a link.
    return !isSymlink(file) && isRegularFile(file) && readFile(file, out);
}

void syncScript(SaveCtx& ctx, const fs::path& file, const std::string& script, bool ownerExisted) {
    if (!script.empty()) {
        writeIfChanged(ctx, file, script);
        return;
    }
    if (!ownerExisted || !pathExists(file)) {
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

bool isReservedScriptStem(std::string_view stem) {
    // Case-insensitive: on Windows and macOS `_Folder.pre.js` is the folder's script file too.
    const auto lower = asciiLower(std::string(stem));
    return lower == kFolderScriptStem || lower == kCollectionScriptStem;
}

bool isFolderScriptName(std::string_view fileName) {
    // Exactly what loading reads from a non-root folder; `_collection.*` there is not ours.
    for (const auto suffix : {kPreSuffix, kTestSuffix}) {
        if (fileName.size() == kFolderScriptStem.size() + suffix.size() &&
            fileName.substr(0, kFolderScriptStem.size()) == kFolderScriptStem &&
            fileName.substr(kFolderScriptStem.size()) == suffix) {
            return true;
        }
    }
    return false;
}

bool isFolderScriptFile(const fs::path& file) {
    const auto name = utf8(file.filename());
    if (isFolderScriptName(name)) {
        return true;
    }
    const auto lower = asciiLower(name);
    if (lower == name || !isFolderScriptName(lower)) {
        return false;
    }
    // Ask the file system itself: on a case-insensitive one the exact name opens this file.
    std::error_code ec;
    return fs::equivalent(file, file.parent_path() / pathFromUtf8(lower), ec) && !ec;
}

std::vector<std::string_view> requestFileSuffixes(std::string_view slug) {
    if (isReservedScriptStem(slug)) {
        return {kRequestSuffix};
    }
    return {kRequestSuffix, kPreSuffix, kTestSuffix};
}

namespace {
/// The script stem of the folder in `dir`: the collection's at the collection root.
std::string scriptStem(const fs::path& root, const fs::path& dir) {
    return std::string(dir == root ? kCollectionScriptStem : kFolderScriptStem);
}
} // namespace

void loadFolderScripts(LoadCtx& ctx, const fs::path& dir, core::Folder& folder) {
    const auto stem = scriptStem(ctx.root, dir);
    for (const auto& [suffix, target] : {std::pair{kPreSuffix, &folder.preRequestScript},
                                         std::pair{kTestSuffix, &folder.testScript}}) {
        const auto file = withSuffix(dir, stem, suffix);
        if (!readScript(file, *target)) {
            target->clear();
            skip(ctx, file,
                 isSymlink(file)
                     ? "it is a symbolic link; the folder loads without it and the link is kept"
                     : "could not read it; the folder loads without it and the file is kept");
        }
    }
}

void saveFolderScripts(SaveCtx& ctx, const fs::path& dir, const core::Folder& folder,
                       bool folderExisted) {
    const auto stem = scriptStem(ctx.root, dir);
    for (const auto& [suffix, script] : {std::pair{kPreSuffix, &folder.preRequestScript},
                                         std::pair{kTestSuffix, &folder.testScript}}) {
        const auto file = withSuffix(dir, stem, suffix);
        if (existsButUnreadable(file)) {
            // Loading left the script empty and reported it. Only a script typed since
            // would have to overwrite the file: refuse that.
            if (!script->empty()) {
                markSkipped(ctx, file);
            }
            continue;
        }
        syncScript(ctx, file, *script, folderExisted);
    }
}

} // namespace mr::storage::detail
