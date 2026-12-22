#pragma once

#include "mr/scripting/script.h"

#include <functional>

struct JSContext;

namespace mr::scripting::detail {

/// Like `scripting::runScript`, but calls @p installApi on the fresh context (after `console` is
/// installed, before the script runs) so the caller can add its own globals. Not public: it
/// exposes a QuickJS type.
ScriptRun runScript(const ScriptSource& source, const ScriptLimits& limits,
                    const CancelCheck& cancelled,
                    const std::function<void(JSContext*)>& installApi);

} // namespace mr::scripting::detail
