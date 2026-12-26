/// @file
/// Internal: a test seam of the HTTP client.
#pragma once

#include <atomic>

namespace mr::http::detail {

/// Test seam, null in the app. When set, the client calls it on the sending thread at the
/// moment a response body reaches `SendOptions::maxResponseBytes`, before the transfer stops.
/// Tests use it to cancel at exactly that point, which no server can time reliably.
extern std::atomic<void (*)()> sizeCapHookForTest;

} // namespace mr::http::detail
