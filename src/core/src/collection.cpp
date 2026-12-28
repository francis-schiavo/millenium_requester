#include "mr/core/model.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <mr/core/collection.h>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mr::core {

namespace {

constexpr std::size_t kMaxSlugLength = 60;

bool isReserved(std::string_view s) {
    if (s == "con" || s == "prn" || s == "aux" || s == "nul") {
        return true;
    }
    return s.size() == 4 && (s.starts_with("com") || s.starts_with("lpt")) && s[3] >= '1' &&
           s[3] <= '9';
}

bool sameIgnoringCase(const std::string& a, const std::string& b) {
    return std::ranges::equal(
        a, b, [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
}

/// True when an item of `parent` other than the one whose slug is `*ignore` uses `slug`
/// (ASCII case-insensitively).
bool slugTaken(const Folder& parent, const std::string& slug, const std::string* ignore) {
    const auto same = [&](const auto& item) {
        return (ignore == nullptr || item.slug != *ignore) && sameIgnoringCase(item.slug, slug);
    };
    return std::ranges::any_of(parent.folders, same) || std::ranges::any_of(parent.requests, same);
}

std::string uniqueSlugIgnoring(const Folder& parent, std::string_view name,
                               const std::string* ignore) {
    const std::string base = slugify(name);
    std::string slug = base;
    for (int n = 2; slugTaken(parent, slug, ignore); ++n) {
        slug = base + "-" + std::to_string(n);
    }
    return slug;
}

std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return s;
}

void replaceInOrder(Folder& f, const std::string& from, const std::string& to) {
    std::ranges::replace(f.order, from, to);
}

void eraseFromOrder(Folder& f, const std::string& slug) { std::erase(f.order, slug); }

/// Splits a non-empty path into parent path and last slug.
std::pair<ItemPath, std::string> splitPath(const ItemPath& path) {
    return {ItemPath(path.begin(), path.end() - 1), path.back()};
}

} // namespace

std::string slugify(std::string_view name) {
    std::string out;
    bool pendingDash = false;
    for (const char ch : name) {
        const auto u = static_cast<unsigned char>(ch);
        if (u < 0x80 && std::isalnum(u) != 0) {
            if (pendingDash && !out.empty()) {
                out += '-';
            }
            pendingDash = false;
            out += static_cast<char>(std::tolower(u));
        } else {
            pendingDash = true;
        }
    }
    if (out.size() > kMaxSlugLength) {
        out.resize(kMaxSlugLength);
        while (!out.empty() && out.back() == '-') {
            out.pop_back();
        }
    }
    if (out.empty()) {
        return "untitled";
    }
    if (isReserved(out)) {
        out += "-item";
    }
    return out;
}

std::string uniqueSlug(const Folder& parent, std::string_view name) {
    return uniqueSlugIgnoring(parent, name, nullptr);
}

std::vector<std::string> displayOrder(const Folder& folder) {
    std::vector<std::string> result;
    std::unordered_set<std::string_view> existing;
    for (const auto& item : folder.folders) {
        existing.insert(item.slug);
    }
    for (const auto& item : folder.requests) {
        existing.insert(item.slug);
    }
    std::unordered_set<std::string_view> seen;
    for (const auto& slug : folder.order) {
        if (existing.contains(slug) && seen.insert(slug).second) {
            result.push_back(slug);
        }
    }
    const auto listed = [&](const std::string& slug) { return seen.contains(slug); };
    const auto appendRest = [&](const auto& items) {
        std::vector<const std::remove_cvref_t<decltype(items[0])>*> rest;
        for (const auto& item : items) {
            if (!listed(item.slug)) {
                rest.push_back(&item);
            }
        }
        std::ranges::stable_sort(
            rest, [](const auto* a, const auto* b) { return lower(a->name) < lower(b->name); });
        for (const auto* item : rest) {
            result.push_back(item->slug);
        }
    };
    appendRest(folder.folders);
    appendRest(folder.requests);
    return result;
}

const Folder* findFolder(const Collection& c, const ItemPath& folderPath) {
    const Folder* f = &c.root;
    for (const auto& slug : folderPath) {
        const auto it = std::ranges::find(f->folders, slug, &Folder::slug);
        if (it == f->folders.end()) {
            return nullptr;
        }
        f = &*it;
    }
    return f;
}

Folder* findFolder(Collection& c, const ItemPath& folderPath) {
    return const_cast<Folder*>(findFolder(std::as_const(c), folderPath));
}

const RequestItem* findRequest(const Collection& c, const ItemPath& path) {
    if (path.empty()) {
        return nullptr;
    }
    const auto [parentPath, slug] = splitPath(path);
    const Folder* parent = findFolder(c, parentPath);
    if (parent == nullptr) {
        return nullptr;
    }
    const auto it = std::ranges::find(parent->requests, slug, &RequestItem::slug);
    return it == parent->requests.end() ? nullptr : &*it;
}

RequestItem* findRequest(Collection& c, const ItemPath& path) {
    return const_cast<RequestItem*>(findRequest(std::as_const(c), path));
}

std::optional<ItemPath> addRequest(Collection& c, const ItemPath& folderPath, std::string name,
                                   Request request) {
    Folder* parent = findFolder(c, folderPath);
    if (parent == nullptr) {
        return std::nullopt;
    }
    RequestItem item;
    item.slug = uniqueSlug(*parent, name);
    item.name = std::move(name);
    item.request = std::move(request);
    ItemPath path = folderPath;
    path.push_back(item.slug);
    parent->order.push_back(item.slug);
    parent->requests.push_back(std::move(item));
    return path;
}

std::optional<ItemPath> addFolder(Collection& c, const ItemPath& parentPath, std::string name) {
    Folder* parent = findFolder(c, parentPath);
    if (parent == nullptr) {
        return std::nullopt;
    }
    Folder f;
    f.slug = uniqueSlug(*parent, name);
    f.name = std::move(name);
    ItemPath path = parentPath;
    path.push_back(f.slug);
    parent->order.push_back(f.slug);
    parent->folders.push_back(std::move(f));
    return path;
}

std::optional<ItemPath> renameItem(Collection& c, const ItemPath& path, std::string newName) {
    if (path.empty()) {
        return std::nullopt;
    }
    const auto [parentPath, slug] = splitPath(path);
    Folder* parent = findFolder(c, parentPath);
    if (parent == nullptr) {
        return std::nullopt;
    }
    std::string* name = nullptr;
    std::string* itemSlug = nullptr;
    if (const auto it = std::ranges::find(parent->folders, slug, &Folder::slug);
        it != parent->folders.end()) {
        name = &it->name;
        itemSlug = &it->slug;
    } else if (const auto rit = std::ranges::find(parent->requests, slug, &RequestItem::slug);
               rit != parent->requests.end()) {
        name = &rit->name;
        itemSlug = &rit->slug;
    } else {
        return std::nullopt;
    }
    const std::string newSlug = uniqueSlugIgnoring(*parent, newName, &slug);
    *name = std::move(newName);
    *itemSlug = newSlug;
    replaceInOrder(*parent, slug, newSlug);
    ItemPath result = parentPath;
    result.push_back(newSlug);
    return result;
}

std::optional<ItemPath> duplicateRequest(Collection& c, const ItemPath& path) {
    const RequestItem* original = findRequest(c, path);
    if (original == nullptr) {
        return std::nullopt;
    }
    const auto [parentPath, slug] = splitPath(path);
    Folder* parent = findFolder(c, parentPath);
    RequestItem copy = *original;
    copy.name += " copy";
    copy.slug = uniqueSlug(*parent, copy.name);
    ItemPath result = parentPath;
    result.push_back(copy.slug);
    const auto pos = std::ranges::find(parent->order, slug);
    parent->order.insert(pos == parent->order.end() ? pos : pos + 1, copy.slug);
    parent->requests.push_back(std::move(copy));
    return result;
}

std::optional<ItemPath> duplicateFolder(Collection& c, const ItemPath& path) {
    if (path.empty()) {
        return std::nullopt;
    }
    const Folder* original = findFolder(c, path);
    if (original == nullptr) {
        return std::nullopt;
    }
    const auto [parentPath, slug] = splitPath(path);
    Folder* parent = findFolder(c, parentPath);
    Folder copy = *original; // copied before `folders` may reallocate
    copy.name += " copy";
    copy.slug = uniqueSlug(*parent, copy.name);
    ItemPath result = parentPath;
    result.push_back(copy.slug);
    const auto pos = std::ranges::find(parent->order, slug);
    parent->order.insert(pos == parent->order.end() ? pos : pos + 1, copy.slug);
    parent->folders.push_back(std::move(copy));
    return result;
}

bool canMoveInto(const Collection& c, const ItemPath& path, const ItemPath& newParent) {
    if (path.empty()) {
        return false;
    }
    const auto [parentPath, slug] = splitPath(path);
    const Folder* parent = findFolder(c, parentPath);
    if (parent == nullptr) {
        return false;
    }
    const bool isFolder =
        std::ranges::find(parent->folders, slug, &Folder::slug) != parent->folders.end();
    const bool isRequest =
        std::ranges::find(parent->requests, slug, &RequestItem::slug) != parent->requests.end();
    if (!isFolder && !isRequest) {
        return false;
    }
    if (findFolder(c, newParent) == nullptr) {
        return false;
    }
    return !(isFolder && newParent.size() >= path.size() &&
             std::equal(path.begin(), path.end(), newParent.begin()));
}

std::optional<ItemPath> moveItem(Collection& c, const ItemPath& path, const ItemPath& newParent,
                                 std::size_t index) {
    if (!canMoveInto(c, path, newParent)) {
        return std::nullopt;
    }
    const auto [oldPath, slug] = splitPath(path);
    Folder* oldParent = findFolder(c, oldPath);
    Folder* target = findFolder(c, newParent);

    std::vector<std::string> order = displayOrder(*target);
    std::erase(order, slug);
    const auto place = [&](const std::string& itemSlug) {
        order.insert(order.begin() + static_cast<std::ptrdiff_t>(std::min(index, order.size())),
                     itemSlug);
    };

    if (oldParent == target) {
        place(slug);
        if (order != displayOrder(*target)) {
            target->order = std::move(order);
        }
        return path;
    }

    std::string newSlug = slug;
    if (slugTaken(*target, slug, nullptr)) {
        newSlug = uniqueSlug(*target, slug);
    }
    place(newSlug);

    if (const auto it = std::ranges::find(oldParent->folders, slug, &Folder::slug);
        it != oldParent->folders.end()) {
        Folder item = std::move(*it);
        oldParent->folders.erase(it);
        item.slug = newSlug;
        eraseFromOrder(*oldParent, slug);
        target = findFolder(c, newParent);
        target->folders.push_back(std::move(item));
    } else {
        const auto rit = std::ranges::find(oldParent->requests, slug, &RequestItem::slug);
        RequestItem item = std::move(*rit);
        oldParent->requests.erase(rit);
        item.slug = newSlug;
        eraseFromOrder(*oldParent, slug);
        target = findFolder(c, newParent);
        target->requests.push_back(std::move(item));
    }
    target->order = std::move(order);
    ItemPath result = newParent;
    result.push_back(newSlug);
    return result;
}

bool removeItem(Collection& c, const ItemPath& path) {
    if (path.empty()) {
        return false;
    }
    const auto [parentPath, slug] = splitPath(path);
    Folder* parent = findFolder(c, parentPath);
    if (parent == nullptr) {
        return false;
    }
    const std::size_t removed =
        std::erase_if(parent->folders, [&](const Folder& f) { return f.slug == slug; }) +
        std::erase_if(parent->requests, [&](const RequestItem& r) { return r.slug == slug; });
    if (removed == 0) {
        return false;
    }
    eraseFromOrder(*parent, slug);
    return true;
}

} // namespace mr::core
