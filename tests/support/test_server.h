#pragma once

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <httplib.h>
#include <string>
#include <string_view>
#include <thread>

/// In-process HTTP server bound to 127.0.0.1 on a free port, for tests.
/// Routes are registered through `server()` before the first request.
class TestServer {
  public:
    /// Binds a free port and starts serving; returns once the server is listening.
    TestServer() {
        port_ = server_.bind_to_any_port("127.0.0.1");
        if (port_ < 0) {
            std::fprintf(stderr, "TestServer: cannot bind a port on 127.0.0.1\n");
            std::abort();
        }
        // Short read timeout so a client that speaks the wrong protocol (TLS to this plain
        // server) is dropped quickly instead of after httplib's 5 s default.
        server_.set_read_timeout(0, 200 * 1000);
        thread_ = std::thread([this] { server_.listen_after_bind(); });
        server_.wait_until_ready();
    }

    TestServer(const TestServer&) = delete;
    TestServer& operator=(const TestServer&) = delete;

    /// Stops the server and joins its thread.
    ~TestServer() {
        stopping_ = true;
        server_.stop();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    /// The bound port.
    int port() const { return port_; }

    /// The underlying server, for route registration.
    httplib::Server& server() { return server_; }

    /// Absolute URL for `path` (which should start with '/').
    std::string url(std::string_view path) const {
        return "http://127.0.0.1:" + std::to_string(port_) + std::string(path);
    }

    /// Sleeps up to `ms` milliseconds, returning early when the server stops.
    void sleepInterruptibly(std::chrono::milliseconds ms) const {
        const auto end = std::chrono::steady_clock::now() + ms;
        while (!stopping_ && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

  private:
    httplib::Server server_;
    std::atomic<bool> stopping_{false};
    int port_ = 0;
    std::thread thread_;
};
