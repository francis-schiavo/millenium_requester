#pragma once

#include "mr/scripting/script.h"

#include <chrono>
#include <functional>
#include <string>

struct JSContext;

namespace mr::scripting::detail {

/// Like `scripting::runScript`, but calls @p installApi on the fresh context (after `console` is
/// installed, before the script runs) so the caller can add its own globals. Not public: it
/// exposes a QuickJS type.
ScriptRun runScript(const ScriptSource& source, const ScriptLimits& limits,
                    const CancelCheck& cancelled,
                    const std::function<void(JSContext*)>& installApi);

/// Seconds for the timeout message, locale independent: 5000 ms is "5", 200 ms "0.2", 1500 ms
/// "1.5".
std::string formatSeconds(std::chrono::milliseconds ms);

} // namespace mr::scripting::detail
