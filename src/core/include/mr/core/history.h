#pragma once

/// @file
/// One entry of the request history.

#include "mr/core/model.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace mr::core {

/// A request that was sent, with what came back.
struct HistoryEntry {
    /// When the request was sent, in milliseconds since the Unix epoch.
    std::int64_t sentAtMs = 0;
    /// The canonical folder of the collection the request came from; empty for scratch tabs.
    std::string collectionDir;
    /// Display name of the request in its collection; empty for scratch tabs.
    std::string name;
    /// Slugs from the collection root to the request; empty for scratch tabs.
    std::vector<std::string> itemPath;
    /// Slug of the active environment when it was sent; empty for none.
    std::string environment;
    /// The request as typed, `{{variables}}` unresolved (so no secret or current value is
    /// stored) and without the auth it inherits.
    Request request;
    /// The response; empty when the request failed or was cancelled.
    std::optional<Response> response;
    /// Why there is no response ("Cancelled", a transport error); empty with a response.
    std::string error;
    /// True when `response->body` was cut for the history (see `HistoryLimits::maxBodyBytes`).
    bool bodyTruncated = false;
};

} // namespace mr::core
