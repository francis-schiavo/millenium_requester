/// @file
/// Internal: tells whether a loopback port can be used before a listener binds it. Shared by the
/// OAuth2 callback listener and the mock server.
#pragma once

#include <cstdint>

namespace mr::http::detail {

/// Why a loopback port cannot be used, or `Free`.
enum class PortProblem : std::uint8_t {
    /// Nothing stops a listener on 127.0.0.1 from using the port.
    Free,
    /// Another socket holds the port (on 127.0.0.1 or on the wildcard address 0.0.0.0).
    InUse,
    /// The port is below the first unprivileged port and this process may not bind it.
    NeedsPrivilege
};

/// Binds and closes a probe socket on 0.0.0.0:<port>, without listen(): it never accepts a
/// connection. On POSIX it sets SO_REUSEADDR (so ports in TIME_WAIT are free); on Windows it sets
/// no options. A program listening on the wildcard address would take connections meant for
/// 127.0.0.1 on some systems (macOS, Windows), so its port counts as in use. Port 0 (any port) is
/// always `Free`.
PortProblem probeWildcardPort(int port);

/// The PortProblem a failed bind's error code (`errno`, or `WSAGetLastError()` on Windows) means:
/// `EACCES` is `NeedsPrivilege` on POSIX; `EADDRINUSE` and `WSAEADDRINUSE` are `InUse`, and so is
/// `WSAEACCES` (another program holds the port with SO_EXCLUSIVEADDRUSE); anything else
/// (`EADDRNOTAVAIL`, `ENOBUFS`, ...) is `Free`: the probe cannot tell, and the real bind reports
/// it.
PortProblem bindErrorProblem(int error);

} // namespace mr::http::detail
