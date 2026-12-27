/// @file
/// Internal: decisions of the OAuth2 callback listener's loop, kept apart so tests can reach them.
#pragma once

#include <chrono>
#include <functional>

namespace mr::http::detail {

/// Consecutive failed polls (not counting "would block") after which the listener gives up.
inline constexpr int kMaxPollFailures = 10;

/// Longest single wait of the listener, so a cancel is seen within 100 ms.
inline constexpr std::chrono::milliseconds kCallbackPollSlice{100};

/// What the listener does after a failed poll: wait `wait` (always one poll slice, 100 ms)
/// and go on, or give up.
struct PollFailure {
    /// Stop listening: the poll failed `kMaxPollFailures` times in a row.
    bool giveUp = false;
    /// How long to sleep before polling again (when not giving up).
    std::chrono::milliseconds wait{kCallbackPollSlice};
};

/// The listener's answer to a failed poll. Only failures that are not "would block" count
/// toward the limit of 10 in a row; `failures` is the running count, reset by the caller after a
/// good poll. A "would block" failure never gives up but still waits, so a persistent one cannot
/// spin.
/// Test only: set while no listener runs. Called by the listener on its own thread at each
/// step of the drain (the login outcome is known and a connection is still open), before it
/// waits; a hook that blocks pauses the drain. Empty: none.
void setDrainHookForTesting(std::function<void()> hook);

inline PollFailure afterFailedPoll(int& failures, bool onlyWouldBlock) {
    if (!onlyWouldBlock) {
        ++failures;
    }
    return PollFailure{.giveUp = failures >= kMaxPollFailures, .wait = kCallbackPollSlice};
}

} // namespace mr::http::detail
