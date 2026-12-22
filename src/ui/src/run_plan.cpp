#include "run_plan.h"

#include <algorithm>
#include <string>

namespace mr::ui::detail {

namespace {

bool hasFolder(const core::Folder& folder, const std::string& slug) {
    return std::ranges::any_of(folder.folders,
                               [&](const core::Folder& f) { return f.slug == slug; });
}

const core::Folder* childFolder(const core::Folder& folder, const std::string& slug) {
    const auto it =
        std::ranges::find_if(folder.folders, [&](const core::Folder& f) { return f.slug == slug; });
    return it == folder.folders.end() ? nullptr : &*it;
}

void collect(const core::Folder& folder, const core::ItemPath& base,
             std::vector<core::ItemPath>& out) {
    const std::vector<std::string> order = core::displayOrder(folder);
    for (const std::string& slug : order) {
        if (!hasFolder(folder, slug)) {
            core::ItemPath path = base;
            path.push_back(slug);
            out.push_back(std::move(path));
        }
    }
    for (const std::string& slug : order) {
        if (const core::Folder* child = childFolder(folder, slug)) {
            core::ItemPath path = base;
            path.push_back(slug);
            collect(*child, path, out);
        }
    }
}

} // namespace

std::vector<core::ItemPath> runOrder(const core::Folder& folder, const core::ItemPath& base) {
    std::vector<core::ItemPath> out;
    collect(folder, base, out);
    return out;
}

} // namespace mr::ui::detail
