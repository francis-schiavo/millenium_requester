#include "resource_add.h"

#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/resource.h"
#include "mr/ui/collection_session.h"

#include <QString>
#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace mr::ui::detail {

AddResourceOutcome addResource(CollectionSession& session, const core::ItemPath& parent,
                               const core::GeneratedResource& generated) {
    AddResourceOutcome out;
    const core::Collection& c = session.collection();
    const core::Folder* target = core::findFolder(c, parent);
    if (target == nullptr) {
        out.message = "Could not add the resource: its folder no longer exists";
        return out;
    }
    const auto declares = [&](const core::Folder& f) {
        return std::ranges::any_of(f.variables, [&](const core::Variable& v) {
            return v.name == generated.variable.name;
        });
    };
    // With a version folder the variable is that folder's (it wins over the environment).
    const bool declared =
        generated.versionFolder ||
        std::ranges::any_of(
            c.variables,
            [&](const core::Variable& v) { return v.name == generated.variable.name; }) ||
        std::ranges::any_of(c.environments, [&](const core::Environment& env) {
            return std::ranges::any_of(env.variables, [&](const core::Variable& v) {
                return v.name == generated.variable.name;
            });
        });
    std::vector<core::Variable> variables;
    if (!declared) {
        variables.push_back(generated.variable);
    }
    std::optional<core::ItemPath> path;
    if (generated.versionFolder) {
        const auto existing = std::ranges::find_if(target->folders, [&](const core::Folder& f) {
            return f.name == *generated.versionFolder;
        });
        if (existing != target->folders.end()) {
            core::ItemPath versionPath = parent;
            versionPath.push_back(existing->slug);
            std::vector<core::Variable> folderVariables = existing->variables;
            const bool add = !declares(*existing);
            path = session.importFolder(versionPath, generated.resource, variables);
            if (path && add) {
                folderVariables.push_back(generated.variable);
                if (!session.updateFolderVariables(versionPath, std::move(folderVariables))) {
                    out.message =
                        QString("Added the resource, but could not declare \"%1\" on its folder")
                            .arg(QString::fromStdString(generated.variable.name));
                }
            }
        } else {
            core::Folder version;
            version.name = *generated.versionFolder;
            version.slug = core::slugify(version.name);
            version.variables = {generated.variable};
            version.folders = {generated.resource};
            version.order = {generated.resource.slug};
            const auto added = session.importFolder(parent, std::move(version), variables);
            if (added) {
                path = *added;
                path->push_back(generated.resource.slug);
            }
        }
    } else {
        path = session.importFolder(parent, generated.resource, variables);
    }
    if (!path) {
        out.message = "Could not add the resource: its folder no longer exists";
        return out;
    }
    out.path = std::move(path);
    return out;
}

} // namespace mr::ui::detail
