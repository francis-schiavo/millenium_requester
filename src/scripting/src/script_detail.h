#pragma once

#include "mr/scripting/script.h"

#include <chrono>
#include <cstddef>
#include <functional>
#include <string>

struct JSContext;

namespace mr::scripting::detail {

/// Like `scripting::runScript`, but calls @p installApi on the fresh context (after `console` is
/// installed, before the script runs) so the caller can add its own globals; it returns false when
/// the setup failed (the run then ends with an error and the script does not run). Not public: it
/// exposes a QuickJS type.
ScriptRun runScript(const ScriptSource& source, const ScriptLimits& limits,
                    const CancelCheck& cancelled,
                    const std::function<bool(JSContext*)>& installApi);

/// Seconds for the timeout message, locale independent: 5000 ms is "5", 200 ms "0.2", 1500 ms
/// "1.5".
std::string formatSeconds(std::chrono::milliseconds ms);

/// Sets the bytes the host holds for the run of @p ctx (variables, edits, the request, test
/// results: whatever the script made the host keep). They count with the JavaScript heap against
/// `ScriptLimits::memoryBytes`. Returns false, and marks the run out of memory, when they do not
/// fit; the count is then unchanged.
bool setHostBytes(JSContext* ctx, std::size_t bytes);

} // namespace mr::scripting::detail
