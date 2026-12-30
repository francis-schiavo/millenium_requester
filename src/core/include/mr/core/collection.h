#pragma once

#include <mr/core/environment.h>
#include <mr/core/model.h>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mr::core {

/// A saved request with its file-system slug and optional scripts.
struct RequestItem {
    std::string slug;
    std::string name;
    Request request;
    std::string preRequestScript;
    std::string testScript;
    bool operator==(const RequestItem&) const = default;
};

/// A folder of requests and sub-folders. `order` lists child slugs (folders and
/// requests mixed) in display order.
struct Folder {
    std::string slug;
    std::string name;
    std::vector<Folder> folders;
    std::vector<RequestItem> requests;
    std::vector<std::string> order;
    /// Authentication for requests below that inherit; a folder inherits by default.
    Auth auth;
    /// Option defaults for requests below.
    Options defaults;
    /// Pre-request script run before the requests below (`_folder.pre.js`); for the root
    /// folder this is the collection's (`_collection.pre.js`).
    std::string preRequestScript;
    /// Test script run after the requests below (`_folder.test.js`); for the root folder this
    /// is the collection's (`_collection.test.js`).
    std::string testScript;
    /// Folder variables (stored values, in `folder.yaml`); current values live in
    /// `LocalState::folders`. Always empty for the root folder.
    std::vector<Variable> variables;
    bool operator==(const Folder&) const = default;
};

/// Auth with kind None: what a collection uses until the user picks something else.
inline Auth noAuth() {
    Auth auth;
    auth.kind = AuthKind::None;
    return auth;
}

/// A collection: a name and a root folder (root slug is empty, root name unused).
struct Collection {
    std::string name;
    Folder root;
    /// Authentication for requests that inherit all the way up; none by default.
    Auth auth = noAuth();
    /// Option defaults for the whole collection.
    Options defaults;
    /// Collection variables (stored values; current values live in `LocalState`).
    std::vector<Variable> variables;
    /// Environments in display order.
    std::vector<Environment> environments;
    bool operator==(const Collection&) const = default;
};

/// Turns a display name into a file-safe slug (lower-case ASCII letters and digits
/// separated by single dashes, at most 60 characters, never empty, never a
/// Windows reserved name).
std::string slugify(std::string_view name);

/// Slug for `name` that no folder or request in `parent` uses yet (`-2`, `-3`, ...).
std::string uniqueSlug(const Folder& parent, std::string_view name);

/// Child slugs of `folder` in display order: those of `order` that exist, then the
/// remaining ones sorted by name (case-insensitive), folders before requests.
std::vector<std::string> displayOrder(const Folder& folder);

/// Child slugs from the root; empty means the root.
using ItemPath = std::vector<std::string>;

/// Finds the folder at `folderPath`; nullptr if absent.
Folder* findFolder(Collection& c, const ItemPath& folderPath);
/// Finds the folder at `folderPath`; nullptr if absent.
const Folder* findFolder(const Collection& c, const ItemPath& folderPath);

/// Finds the request at `path`; nullptr if absent.
RequestItem* findRequest(Collection& c, const ItemPath& path);
/// Finds the request at `path`; nullptr if absent.
const RequestItem* findRequest(const Collection& c, const ItemPath& path);

/// Adds a request named `name` to the folder; returns its path or nullopt if the folder is missing.
std::optional<ItemPath> addRequest(Collection& c, const ItemPath& folderPath, std::string name,
                                   Request request);

/// Adds an empty folder named `name`; returns its path or nullopt if the parent is missing.
std::optional<ItemPath> addFolder(Collection& c, const ItemPath& parentPath, std::string name);

/// Renames a folder or request, giving it a new unique slug and keeping its place in `order`.
std::optional<ItemPath> renameItem(Collection& c, const ItemPath& path, std::string newName);

/// Copies a request (name + " copy") right after the original; returns the copy's path.
std::optional<ItemPath> duplicateRequest(Collection& c, const ItemPath& path);

/// Copies a folder and everything in it (name + " copy") right after the original; only the
/// copy's own slug is new. Returns the copy's path; nullopt for the root or a missing folder.
std::optional<ItemPath> duplicateFolder(Collection& c, const ItemPath& path);

/// True when `path` names an existing folder or request, `newParent` names an existing folder
/// (or is `{}`, the root), and `newParent` is neither `path` nor inside it.
bool canMoveInto(const Collection& c, const ItemPath& path, const ItemPath& newParent);

/// Moves the item at `path` into the folder `newParent` (`{}` is the root) at place `index`
/// among that folder's display order with the item left out (clamped to its size). Returns the
/// new path, or nullopt when `canMoveInto` is false. Within one parent only `order` changes;
/// into another folder the slug is kept unless a child of the target has it (ASCII
/// case-insensitively), then `uniqueSlug` picks one; the item leaves the old parent's `order`.
/// The target's `order` becomes its full display order with the item at `index`. Moving to the
/// place the item already has leaves `c` unchanged. The display name never changes.
std::optional<ItemPath> moveItem(Collection& c, const ItemPath& path, const ItemPath& newParent,
                                 std::size_t index);

/// Removes a folder or request (and its `order` entry); false if the path does not exist.
bool removeItem(Collection& c, const ItemPath& path);

} // namespace mr::core
