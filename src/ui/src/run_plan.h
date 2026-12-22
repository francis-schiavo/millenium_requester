/// @file
/// Internal: the order a run visits the requests of a folder.
#pragma once

#include "mr/core/collection.h"

#include <vector>

namespace mr::ui::detail {

/// The paths of every request in `folder` and below, in the order of the tree: one depth-first
/// pass over `core::displayOrder`, so a sub-folder's requests come where the sub-folder is
/// listed. `base` is the path of `folder` (empty for the root); the result paths start with it.
std::vector<core::ItemPath> runOrder(const core::Folder& folder, const core::ItemPath& base);

} // namespace mr::ui::detail
