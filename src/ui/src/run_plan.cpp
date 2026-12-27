#include "run_plan.h"

#include "mr/core/collection.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace mr::ui::detail {

namespace {

const core::Folder* childFolder(const core::Folder& folder, const std::string& slug) {
    const auto it =
        std::ranges::find_if(folder.folders, [&](const core::Folder& f) { return f.slug == slug; });
    return it == folder.folders.end() ? nullptr : &*it;
}

void collect(const core::Folder& folder, const core::ItemPath& base,
             std::vector<core::ItemPath>& out) {
    for (const std::string& slug : core::displayOrder(folder)) {
        core::ItemPath path = base;
        path.push_back(slug);
        if (const core::Folder* child = childFolder(folder, slug)) {
            collect(*child, path, out);
        } else {
            out.push_back(std::move(path));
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
