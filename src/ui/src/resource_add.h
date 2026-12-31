/// @file
/// Internal: adding a New Resource folder to a collection, without widgets (shared by the
/// collection tree and the MCP server's `create_resource_folder`).
#pragma once

#include "mr/core/collection.h"
#include "mr/core/resource.h"

#include <QString>
#include <optional>

namespace mr::ui {

class CollectionSession;

namespace detail {

/// What `addResource` did: the resource folder's path (nullopt on failure) and a status line
/// (empty when there is nothing to say).
struct AddResourceOutcome {
    std::optional<core::ItemPath> path;
    QString message;
};

/// Adds the folder New Resource made, with `generated.parents` as the folders from `start` down to
/// it: at each level the first child folder of that exact name in display order is reused, and the
/// missing levels are created (in one save). The resource folder is always new. With a version
/// folder the variable is declared on it (unless it already declares it); without one it is
/// declared on the collection unless the collection or an environment already declares that name.
/// Messages: `Could not add the resource: its folder no longer exists`, `Could not add the
/// resource: it could not be saved`, `Added the resource, but could not declare "<name>" on its
/// folder`.
AddResourceOutcome addResource(CollectionSession& session, const core::ItemPath& start,
                               const core::GeneratedResource& generated);

} // namespace detail

} // namespace mr::ui
