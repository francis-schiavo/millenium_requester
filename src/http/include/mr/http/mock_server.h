#pragma once

/// @file
/// The in-app mock server: an HTTP server on 127.0.0.1 that the sample requests send to.

#include <cstdint>
#include <memory>
#include <string>

namespace mr::http {

/// The mock server's default port.
inline constexpr std::uint16_t kMockDefaultPort = 8086;

/// Outcome of `MockServer::start`.
struct MockStart {
    /// Whether the server is listening.
    bool ok = false;
    /// Why it is not: `Port <port> is in use; change it in Preferences` when the port is busy
    /// (also on `0.0.0.0`), `Port <port> needs administrator rights; change it in Preferences`
    /// when this process may not bind it, otherwise `Cannot start the mock server: <reason>`.
    /// Empty on success.
    std::string error;
};

/// An HTTP/1.1 server on 127.0.0.1 that answers the mock routes (see `src/http/README.md`).
///
/// It runs on its own threads, runs no scripts, reads and writes no files and makes no outgoing
/// connections. Request bodies above 1 MB are refused with `413`. Call `start` and `stop` from
/// one owner thread; `isRunning` and `port` may be read from any thread.
class MockServer {
  public:
    /// A stopped server.
    MockServer();
    /// Stops the server.
    ~MockServer();
    MockServer(const MockServer&) = delete;
    MockServer& operator=(const MockServer&) = delete;
    MockServer(MockServer&&) = delete;
    MockServer& operator=(MockServer&&) = delete;

    /// Binds 127.0.0.1:@p port and returns once the server listens or failed to. The in-memory
    /// state (pets, codes, tokens) starts empty. Port 0 lets the operating system pick a free port
    /// (for tests; the app never offers it). Fails, keeping the running server, when it already
    /// runs.
    MockStart start(std::uint16_t port);

    /// Stops listening, wakes every `/delay` wait and returns within about a second, once the
    /// server's threads have finished. Does nothing when the server is not running.
    void stop();

    /// Whether the server is listening.
    [[nodiscard]] bool isRunning() const;

    /// The bound port while running (the chosen one for port 0); 0 when stopped.
    [[nodiscard]] std::uint16_t port() const;

    /// For tests: how many `/delay` requests are waiting right now (at most
    /// `detail::kMockMaxConcurrentDelays`). May be read from any thread.
    [[nodiscard]] int waitingDelays() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace mr::http
