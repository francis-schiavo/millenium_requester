/// @file
/// Internal helpers shared by the `CollectionSession` sources.
#pragma once

#include "mr/core/collection.h"

#include <QDir>
#include <QString>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace mr::ui::detail {

namespace fs = std::filesystem;

/// Name of the placeholder requests that reserve the slugs of unreadable files.
inline constexpr std::string_view kReservedMarker = "\x01reserved";
inline constexpr std::string_view kRequestSuffix = ".request.yaml";

inline fs::path toPath(const QString& s) { return {s.toStdU16String()}; }

inline QString toQString(const fs::path& p) { return QString::fromStdU16String(p.u16string()); }

/// The one spelling of @p p given to the file watcher (`/` separators, no doubled or trailing
/// ones). The watcher compares paths as text, while Windows maps every spelling of a file to one
/// watch: two spellings of a file leave a stale entry that later reads as a refused watch.
inline QString watchPath(const fs::path& p) { return QDir::cleanPath(toQString(p)); }

inline fs::path fromUtf8(const std::string& s) { return {std::u8string(s.begin(), s.end())}; }

inline bool sameIgnoringAsciiCase(std::string_view a, std::string_view b) {
    return std::ranges::equal(
        a, b, [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

/// The folder with its children sorted by slug, so two loads compare equal whatever the order
/// of their vectors.
inline core::Folder normalized(core::Folder f) {
    std::ranges::sort(f.folders, {}, &core::Folder::slug);
    std::ranges::sort(f.requests, {}, &core::RequestItem::slug);
    for (auto& child : f.folders) {
        child = normalized(std::move(child));
    }
    return f;
}

/// Name, auth, defaults and the tree of requests and folders: what the tree view shows.
inline bool sameStructure(const core::Collection& a, const core::Collection& b) {
    return a.name == b.name && a.auth == b.auth && a.defaults == b.defaults &&
           normalized(a.root) == normalized(b.root);
}

inline bool sameCollection(const core::Collection& a, const core::Collection& b) {
    return sameStructure(a, b) && a.variables == b.variables && a.environments == b.environments;
}

using RequestMap = std::map<core::ItemPath, const core::RequestItem*>;
using FolderNames = std::map<core::ItemPath, std::string>;

inline void collectRequests(const core::Folder& f, const core::ItemPath& prefix, RequestMap& out) {
    for (const auto& r : f.requests) {
        auto p = prefix;
        p.push_back(r.slug);
        out.emplace(std::move(p), &r);
    }
    for (const auto& child : f.folders) {
        auto p = prefix;
        p.push_back(child.slug);
        collectRequests(child, p, out);
    }
}

inline RequestMap requestsOf(const core::Collection& c) {
    RequestMap out;
    collectRequests(c.root, {}, out);
    return out;
}

inline bool startsWith(const core::ItemPath& path, const core::ItemPath& prefix) {
    return path.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), path.begin());
}

/// Puts `item` back into `into`, recreating missing folders under the display names in `names`
/// (the slug when a folder was never known).
inline void reinsert(core::Collection& into, const FolderNames& names, const core::ItemPath& path,
                     const core::RequestItem& item) {
    core::ItemPath folderPath;
    core::Folder* parent = &into.root;
    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        folderPath.push_back(path[i]);
        core::Folder* next = core::findFolder(into, folderPath);
        if (next == nullptr) {
            core::Folder created;
            created.slug = path[i];
            const auto known = names.find(folderPath);
            created.name = known != names.end() ? known->second : path[i];
            parent->order.push_back(created.slug);
            parent->folders.push_back(std::move(created));
            next = &parent->folders.back();
        }
        parent = next;
    }
    if (std::ranges::find(parent->order, item.slug) == parent->order.end()) {
        parent->order.push_back(item.slug);
    }
    parent->requests.push_back(item);
}

inline void collectFolderNames(const core::Folder& folder, const core::ItemPath& prefix,
                               FolderNames& out) {
    for (const auto& child : folder.folders) {
        auto path = prefix;
        path.push_back(child.slug);
        out.insert_or_assign(path, child.name);
        collectFolderNames(child, path, out);
    }
}

} // namespace mr::ui::detail
