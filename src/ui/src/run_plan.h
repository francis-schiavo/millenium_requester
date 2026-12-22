/// @file
/// Internal: the order a run visits the requests of a folder.
#pragma once

#include "mr/core/collection.h"

#include <vector>

namespace mr::ui::detail {

/// The paths of every request in `folder` and below, in the order a run sends them: the folder's
/// own requests first in display order (`core::displayOrder`), then each sub-folder in display
/// order, depth-first. `base` is the path of `folder` (empty for the root); the result paths
/// start with it.
std::vector<core::ItemPath> runOrder(const core::Folder& folder, const core::ItemPath& base);

} // namespace mr::ui::detail
