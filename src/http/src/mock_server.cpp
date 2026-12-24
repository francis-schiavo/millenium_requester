#include "mr/http/mock_server.h"

#include "mock_routes.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

// cpp-httplib is used without TLS, zlib or Brotli (none of the CPPHTTPLIB_*_SUPPORT macros is
// defined; see cmake/Dependencies.cmake). It includes winsock2.h/windows.h on Windows, which is
// why it stays in this file only; NOMINMAX and WIN32_LEAN_AND_MEAN come from mr_target_defaults.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif
#include <httplib.h>

namespace mr::http {

namespace {

constexpr std::string_view kLoopback = "127.0.0.1";

/// Every route pattern: any path, newlines included (`.` would not match them).
constexpr const char* kAnyPath = R"([\s\S]*)";

/// Headers httplib adds to every request; they are not part of what the client sent.
bool isAddedByHttplib(std::string_view name) {
    for (const std::string_view added :
         {"REMOTE_ADDR", "REMOTE_PORT", "LOCAL_ADDR", "LOCAL_PORT"}) {
        if (name.size() == added.size() &&
            std::equal(name.begin(), name.end(), added.begin(), [](char a, char b) {
                return std::toupper(static_cast<unsigned char>(a)) == static_cast<unsigned char>(b);
            })) {
            return true;
        }
    }
    return false;
}

bool isContentType(std::string_view name) {
    constexpr std::string_view kName = "content-type";
    return name.size() == kName.size() &&
           std::equal(name.begin(), name.end(), kName.begin(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == static_cast<unsigned char>(b);
           });
}

/// The last socket error, read right after a failed bind.
int lastSocketError() {
#ifdef _WIN32
    return ::WSAGetLastError();
#else
    return errno;
#endif
}

bool isAddressInUse(int error) {
#ifdef _WIN32
    // SO_EXCLUSIVEADDRUSE makes a second bind fail with WSAEACCES.
    return error == WSAEADDRINUSE || error == WSAEACCES;
#else
    return error == EADDRINUSE;
#endif
}

/// Our socket options: never SO_REUSEPORT (httplib's default on POSIX, which would let a second
/// server share the port), so a busy port is reported. POSIX gets SO_REUSEADDR (it only allows
/// ports in TIME_WAIT), Windows SO_EXCLUSIVEADDRUSE (no other socket may bind the port).
void setSocketOptions(socket_t sock) {
    int on = 1;
#ifdef _WIN32
    ::setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&on),
                 sizeof(on));
#else
    ::setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#endif
}

} // namespace

struct MockServer::Impl {
    std::unique_ptr<httplib::Server> server;
    std::thread thread;
    detail::MockState state;
    std::mutex wakeMutex;
    std::condition_variable wake;
    bool stopping = false; // guarded by wakeMutex
    std::atomic<bool> running{false};
    std::atomic<std::uint16_t> port{0};

    void handle(const httplib::Request& in, httplib::Response& out);
    void configure(httplib::Server& s);
};

void MockServer::Impl::handle(const httplib::Request& in, httplib::Response& out) {
    detail::MockRequest request;
    request.method = in.method;
    const auto question = in.target.find('?');
    request.path = in.target.substr(0, question);
    if (question != std::string::npos) {
        request.query = in.target.substr(question + 1);
    }
    for (const auto& [name, value] : in.headers) {
        if (!isAddedByHttplib(name)) {
            request.headers.emplace_back(name, value);
        }
    }
    request.body = in.body;

    auto response = detail::route(request, state);
    if (response.delay.count() > 0) {
        std::unique_lock<std::mutex> lock(wakeMutex);
        if (wake.wait_for(lock, response.delay, [this] { return stopping; })) {
            response = detail::MockResponse{};
            response.status = 503;
            response.headers = {{"Content-Type", "application/json"}};
            response.body = R"({"error": "The mock server stopped"})";
        }
    }

    out.status = response.status;
    std::string contentType;
    for (auto& [name, value] : response.headers) {
        if (isContentType(name)) {
            contentType = std::move(value);
        } else {
            out.set_header(name, value);
        }
    }
    if (response.status < 200) {
        // A 1xx is never a final response: a client would wait for the real one until the
        // keep-alive timeout. Send the status line and headers, then close the connection (the
        // content provider fails at once).
        out.set_chunked_content_provider("text/plain",
                                         [](std::size_t, httplib::DataSink&) { return false; });
    } else if (!response.body.empty() || !contentType.empty()) {
        out.set_content(std::move(response.body),
                        contentType.empty() ? "application/octet-stream" : contentType);
    }
}

void MockServer::Impl::configure(httplib::Server& s) {
    s.set_socket_options(setSocketOptions);
    s.set_payload_max_length(detail::kMockMaxBodyBytes);
    // Short socket timeouts so stop() never waits long for a slow or silent client.
    s.set_read_timeout(std::chrono::milliseconds(500));
    s.set_write_timeout(std::chrono::milliseconds(500));
    const auto handler = [this](const httplib::Request& in, httplib::Response& out) {
        handle(in, out);
    };
    s.Get(kAnyPath, handler); // GET and HEAD
    s.Post(kAnyPath, handler);
    s.Put(kAnyPath, handler);
    s.Patch(kAnyPath, handler);
    s.Delete(kAnyPath, handler);
    s.Options(kAnyPath, handler);
    // Errors httplib answers itself (413 for a body above 1 MB, 400 for a malformed request, ...)
    // and route answers without a body (`/status/{code}`) get a JSON error too.
    s.set_error_handler([](const httplib::Request&, httplib::Response& res) {
        if (!res.body.empty()) {
            return httplib::Server::HandlerResponse::Unhandled;
        }
        const std::string message = res.status == 413 ? "The request body is larger than 1 MB"
                                                      : httplib::status_message(res.status);
        res.set_content(nlohmann::json{{"error", message}}.dump(), "application/json");
        return httplib::Server::HandlerResponse::Handled;
    });
    s.set_exception_handler(
        [](const httplib::Request&, httplib::Response& res, const std::exception_ptr&) {
            res.status = 500;
            res.set_content(R"({"error": "The mock server failed on this request"})",
                            "application/json");
        });
}

MockServer::MockServer() : impl_(std::make_unique<Impl>()) {}

MockServer::~MockServer() { stop(); }

MockStart MockServer::start(std::uint16_t port) {
    if (impl_->server) {
        return {.ok = false, .error = "Cannot start the mock server: it is already running"};
    }
    auto server = std::make_unique<httplib::Server>();
    impl_->configure(*server);

    errno = 0;
    int bound = 0;
    if (port == 0) {
        bound = server->bind_to_any_port(std::string(kLoopback));
    } else {
        bound = server->bind_to_port(std::string(kLoopback), port) ? port : -1;
    }
    if (bound <= 0) {
        const int error = lastSocketError();
        if (port != 0 && (error == 0 || isAddressInUse(error))) {
            return {.ok = false,
                    .error =
                        "Port " + std::to_string(port) + " is in use; change it in Preferences"};
        }
        const std::string reason =
            error != 0 ? std::system_category().message(error) : "cannot bind 127.0.0.1";
        return {.ok = false, .error = "Cannot start the mock server: " + reason};
    }

    impl_->state.reset();
    {
        const std::lock_guard<std::mutex> lock(impl_->wakeMutex);
        impl_->stopping = false;
    }
    httplib::Server* raw = server.get();
    impl_->thread = std::thread([raw] { raw->listen_after_bind(); });
    raw->wait_until_ready();
    if (!raw->is_running()) {
        impl_->thread.join();
        return {.ok = false, .error = "Cannot start the mock server: it stopped at once"};
    }
    impl_->server = std::move(server);
    impl_->port = static_cast<std::uint16_t>(bound);
    impl_->running = true;
    return {.ok = true, .error = {}};
}

void MockServer::stop() {
    if (!impl_->server) {
        return;
    }
    {
        const std::lock_guard<std::mutex> lock(impl_->wakeMutex);
        impl_->stopping = true;
    }
    impl_->wake.notify_all();
    impl_->server->stop();
    if (impl_->thread.joinable()) {
        impl_->thread.join();
    }
    impl_->server.reset();
    impl_->running = false;
    impl_->port = 0;
}

bool MockServer::isRunning() const { return impl_->running; }

std::uint16_t MockServer::port() const { return impl_->port; }

} // namespace mr::http
