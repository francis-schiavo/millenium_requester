#include "resource_add.h"

#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/resource.h"
#include "mr/ui/collection_session.h"

#include <QString>
#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mr::ui::detail {

AddResourceOutcome addResource(CollectionSession& session, const core::ItemPath& start,
                               const core::GeneratedResource& generated) {
    AddResourceOutcome out;
    const QString gone = "Could not add the resource: its folder no longer exists";
    const core::Collection& c = session.collection();
    const core::Folder* folder = core::findFolder(c, start);
    if (folder == nullptr) {
        out.message = gone;
        return out;
    }
    const std::string& name = generated.variable.name;
    const auto declares = [&](const std::vector<core::Variable>& vars) {
        return std::ranges::any_of(vars, [&](const core::Variable& v) { return v.name == name; });
    };
    // With a version folder the variable is that folder's (it wins over the environment).
    const bool onCollection =
        !generated.versionIndex && !declares(c.variables) &&
        std::ranges::none_of(c.environments,
                             [&](const core::Environment& env) { return declares(env.variables); });
    std::vector<core::Variable> variables;
    if (onCollection) {
        variables.push_back(generated.variable);
    }
    // Walk down the levels that exist already.
    core::ItemPath existing = start;
    std::size_t level = 0;
    for (; level < generated.parents.size(); ++level) {
        const auto child = std::ranges::find_if(folder->folders, [&](const core::Folder& f) {
            return f.name == generated.parents[level];
        });
        if (child == folder->folders.end()) {
            break;
        }
        existing.push_back(child->slug);
        folder = &*child;
    }
    const bool versionExists = generated.versionIndex && *generated.versionIndex < level;
    core::ItemPath versionPath;
    if (versionExists) {
        versionPath.assign(existing.begin(),
                           existing.end() -
                               static_cast<std::ptrdiff_t>(level - *generated.versionIndex - 1));
    }
    // The missing levels, innermost first, wrap the resource; they are added in one save.
    core::Folder added = generated.resource;
    core::ItemPath below; // the slugs under the added top folder, down to the resource
    for (std::size_t i = generated.parents.size(); i-- > level;) {
        core::Folder wrap;
        wrap.name = generated.parents[i];
        wrap.slug = core::slugify(wrap.name);
        if (generated.versionIndex && *generated.versionIndex == i) {
            wrap.variables = {generated.variable};
        }
        below.insert(below.begin(), added.slug);
        wrap.order = {added.slug};
        wrap.folders = {std::move(added)};
        added = std::move(wrap);
    }
    const std::optional<core::ItemPath> top =
        session.importFolder(existing, std::move(added), variables);
    if (!top) {
        out.message = gone;
        return out;
    }
    core::ItemPath path = *top;
    path.insert(path.end(), below.begin(), below.end());
    // Read the version folder's variables after the save: it reloaded what changed on disk.
    const core::Folder* version =
        versionExists ? core::findFolder(session.collection(), versionPath) : nullptr;
    if (version != nullptr && !declares(version->variables)) {
        std::vector<core::Variable> versionVariables = version->variables;
        versionVariables.push_back(generated.variable);
        if (!session.updateFolderVariables(versionPath, std::move(versionVariables))) {
            out.message = QString("Added the resource, but could not declare \"%1\" on its folder")
                              .arg(QString::fromStdString(name));
        }
    }
    out.path = std::move(path);
    return out;
}

} // namespace mr::ui::detail
