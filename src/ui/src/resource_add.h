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

/// Adds the folder New Resource made below `parent`: into the child folder named
/// `generated.versionFolder` when there is one, else into a new version folder holding it, or
/// directly when it has no version. With a version folder the variable is declared on it (unless
/// it already declares it); without one it is declared on the collection unless the collection or
/// an environment already declares that name. Messages:
/// `Could not add the resource: its folder no longer exists`,
/// `Added the resource, but could not declare "<name>" on its folder`.
AddResourceOutcome addResource(CollectionSession& session, const core::ItemPath& parent,
                               const core::GeneratedResource& generated);

} // namespace detail

} // namespace mr::ui
