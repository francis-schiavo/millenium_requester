/// @file
/// Internal: what `CollectionWiring` puts into a `SendContext` for scripts: the script chain of a
/// request and the limits from the preferences.
#pragma once

#include "mr/core/collection.h"
#include "mr/scripting/script.h"

#include <cstdint>
#include <vector>

class QSettings;

namespace mr::ui::detail {

/// Which hook a script chain is for.
enum class ScriptHook : std::uint8_t { PreRequest, Tests };

/// The scripts of `hook` for the request at `path` in `collection` (null for a scratch tab), in
/// run order: the collection's (`Collection pre-request`, `_collection.pre.js`), each folder's
/// from the outermost (`Folder "Pets" tests`, `pets/_folder.test.js`), then `own`'s (`Request
/// tests`, `pets/list.test.js`). Empty scripts are left out. `own` is the request as the editor
/// holds it (its scripts count even when it is gone from the collection).
std::vector<scripting::ScriptSource> scriptChain(const core::Collection* collection,
                                                 const core::ItemPath& path,
                                                 const core::RequestItem& own, ScriptHook hook);

/// The limits from `settings` (`scripts/timeLimitMs`, default 5000; `scripts/memoryLimitMb`,
/// default 64) clamped to the Preferences ranges (1 to 300 s, 8 to 1024 MB); the defaults for
/// null settings or values that are not numbers.
scripting::ScriptLimits scriptLimits(const QSettings* settings);

} // namespace mr::ui::detail
