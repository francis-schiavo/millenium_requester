#include "collection_session_slugs.h" // IWYU pragma: keep (template used in this file)
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/ui/collection_session.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace mr::ui {

std::optional<core::ItemPath>
CollectionSession::importFolder(const core::ItemPath& parent, core::Folder folder,
                                const std::vector<core::Variable>& variables) {
    syncWithDisk();
    if (gone_ || core::findFolder(model_, parent) == nullptr) {
        return std::nullopt;
    }
    const core::Collection before = model_;
    const bool wasDirty = dirty_;
    // Reserved placeholders make `uniqueSlug` avoid every name in use on disk.
    auto path = withReservedSlugs(parent, {}, [&] {
        core::Folder* target = core::findFolder(model_, parent);
        folder.slug = core::uniqueSlug(*target, folder.name);
        core::ItemPath result = parent;
        result.push_back(folder.slug);
        target->order.push_back(folder.slug);
        target->folders.push_back(std::move(folder));
        return result;
    });
    for (const core::Variable& v : variables) {
        if (v.name.empty() || std::ranges::any_of(model_.variables, [&](const core::Variable& e) {
                return e.name == v.name;
            })) {
            continue;
        }
        core::Variable added = v;
        if (added.secret) {
            added.value.clear();
        }
        model_.variables.push_back(std::move(added));
    }
    if (afterStructuralChange()) {
        return path;
    }
    // Nothing unsaved may stay in the model: it would be used for sending.
    model_ = before;
    dirty_ = wasDirty;
    emit structureChanged();
    emit environmentsChanged();
    return std::nullopt;
}

} // namespace mr::ui
