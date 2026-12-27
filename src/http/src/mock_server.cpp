#include "mr/http/mock_server.h"

#include "mock_routes.h"
#include "port_probe.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <exception>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp> // IWYU pragma: keep (json_fwd is ignored by the include check)
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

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
#ifndef _WIN32
#include <sys/socket.h> // setsockopt, SOL_SOCKET, SO_REUSEADDR (POSIX only; Winsock comes via httplib)
#endif

namespace mr::http {

namespace {

constexpr std::string_view kLoopback = "127.0.0.1";

/// The one path every request is routed under (see the pre-routing handler in `configure`).
constexpr const char* kRoutedPath = "/";

/// Where the pre-routing handler moves every `Content-Type` of a request before httplib reads the
/// body; `handle` moves them back. httplib decides how to read a body from its `Content-Type`: it
/// parses `multipart/form-data` into `req.files` and leaves `req.body` empty, and refuses a
/// URL-encoded body above 8 KB with `413`. Hidden, every body arrives as the raw bytes `route`
/// expects. A client's own header of this name is dropped, so it cannot pose as a `Content-Type`.
constexpr const char* kHiddenContentType = "X-Mock-Content-Type";

/// The `error` of the `411` for a request with a transfer coding (`Transfer-Encoding: chunked`).
constexpr std::string_view kChunkedMessage =
    "Send a Content-Length; chunked bodies are not accepted";

/// Set on a worker thread while it answers a request whose body it leaves unread (a refused
/// transfer coding, a body above the limit), so `MockHttpServer` closes that connection gracefully.
thread_local bool tBodyLeftUnread = false;

/// How long, and how many bytes at most, a graceful close reads and discards.
constexpr auto kDrainTime = std::chrono::milliseconds(200);
constexpr std::size_t kDrainMaxBytes = std::size_t{16} * 1024 * 1024;

/// Closes @p sock without a reset: closing a socket with unread data sends RST, and on Windows an
/// RST makes the client drop the reply it has not read yet (the `411`, say). So send FIN first,
/// read and discard what the client still sends until it closes, for at most `kDrainTime` and
/// `kDrainMaxBytes`, then close.
void closeGracefully(socket_t sock) {
#ifdef _WIN32
    ::shutdown(sock, SD_SEND);
#else
    ::shutdown(sock, SHUT_WR);
#endif
    const auto deadline = std::chrono::steady_clock::now() + kDrainTime;
    std::size_t drained = 0;
    std::vector<char> buffer(std::size_t{64} * 1024);
    while (drained < kDrainMaxBytes) {
        const auto left = std::chrono::duration_cast<std::chrono::microseconds>(
            deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0 ||
            httplib::detail::select_read(sock, static_cast<time_t>(left.count() / 1000000),
                                         static_cast<time_t>(left.count() % 1000000)) <= 0) {
            break;
        }
        const auto n = httplib::detail::read_socket(sock, buffer.data(), buffer.size(), 0);
        if (n <= 0) {
            break; // the client closed (or reset)
        }
        drained += static_cast<std::size_t>(n);
    }
    httplib::detail::close_socket(sock);
}

/// httplib's `Server` with one change: a connection whose request bytes were left unread is
/// closed by `closeGracefully`, not by httplib's `shutdown(both)` and `close`.
class MockHttpServer final : public httplib::Server {
  private:
    /// httplib's own `process_and_close_socket` (v0.18.3, pinned in cmake/Dependencies.cmake)
    /// with the graceful close; check it again when httplib is updated.
    bool process_and_close_socket(socket_t sock) override {
        std::string remoteAddr;
        int remotePort = 0;
        httplib::detail::get_remote_ip_and_port(sock, remoteAddr, remotePort);
        std::string localAddr;
        int localPort = 0;
        httplib::detail::get_local_ip_and_port(sock, localAddr, localPort);
        tBodyLeftUnread = false;
        const bool ok = httplib::detail::process_server_socket(
            svr_sock_, sock, keep_alive_max_count_, keep_alive_timeout_sec_, read_timeout_sec_,
            read_timeout_usec_, write_timeout_sec_, write_timeout_usec_,
            [&](httplib::Stream& stream, bool closeConnection, bool& connectionClosed) {
                return process_request(stream, remoteAddr, remotePort, localAddr, localPort,
                                       closeConnection, connectionClosed, nullptr);
            });
        // Also when bytes are waiting (or the client closed): reading them is cheap.
        if (std::exchange(tBodyLeftUnread, false) || httplib::detail::select_read(sock, 0, 0) > 0) {
            closeGracefully(sock);
        } else {
            httplib::detail::shutdown_socket(sock);
            httplib::detail::close_socket(sock);
        }
        return ok;
    }
};

/// Whether @p request has a `Transfer-Encoding` other than `identity`. httplib reads a chunked body
/// (and a body without `Content-Length`) with no size limit, so the mock refuses one unread.
bool hasTransferCoding(const httplib::Request& request) {
    const auto [first, last] = request.headers.equal_range("Transfer-Encoding");
    for (auto it = first; it != last; ++it) {
        std::string value;
        for (const char c : it->second) {
            if (c != ' ' && c != '\t') {
                value += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
        }
        if (value != "identity") {
            return true;
        }
    }
    return false;
}

/// Answers `411` with `kChunkedMessage` and closes the connection: the unread body must never be
/// taken for the next request. The content provider writes the body, then fails, which makes
/// httplib close the connection after the response.
void refuseTransferCoding(httplib::Response& out) {
    tBodyLeftUnread = true;
    out.status = 411;
    out.set_header("Connection", "close");
    std::string body = nlohmann::json{{"error", kChunkedMessage}}.dump();
    const auto size = body.size();
    out.set_content_provider(
        size, "application/json",
        [body = std::move(body)](std::size_t offset, std::size_t length, httplib::DataSink& sink) {
            sink.write(body.data() + offset, length);
            return false;
        });
}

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
    // WSAEACCES: another program holds the port with SO_EXCLUSIVEADDRUSE.
    return error == WSAEADDRINUSE || error == WSAEACCES;
#else
    return error == EADDRINUSE;
#endif
}

/// Our socket options: never SO_REUSEPORT (httplib's default on POSIX, which would let a second
/// server share the port), so a busy port is reported. POSIX gets SO_REUSEADDR (it only allows
/// ports in TIME_WAIT). Windows gets none: its default bind refuses a port a live socket listens
/// on at the same address and is not blocked by TIME_WAIT, whereas SO_EXCLUSIVEADDRUSE would
/// refuse the port while connections the old server accepted are still closing (a false "in use"
/// right after a stop), and SO_REUSEADDR would let a second listener share the port.
void setSocketOptions([[maybe_unused]] socket_t sock) {
#ifndef _WIN32
    int on = 1;
    ::setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#endif
}

} // namespace

struct MockServer::Impl {
    std::unique_ptr<MockHttpServer> server;
    std::thread thread;
    detail::MockState state;
    std::mutex wakeMutex;
    std::condition_variable wake;
    bool stopping = false; // guarded by wakeMutex
    std::atomic<bool> running{false};
    std::atomic<std::uint16_t> port{0};
    std::atomic<int> waitingDelays{0}; // changed under wakeMutex; atomic for waitingDelays()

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
        if (name == kHiddenContentType) {
            request.headers.emplace_back("Content-Type", value);
        } else if (!isAddedByHttplib(name)) {
            request.headers.emplace_back(name, value);
        }
    }
    request.body = in.body;

    auto response = detail::route(request, state);
    if (response.delay.count() > 0) {
        std::unique_lock<std::mutex> lock(wakeMutex);
        if (waitingDelays >= detail::kMockMaxConcurrentDelays) {
            // Each wait holds a worker thread: past the cap, answer at once.
            response = detail::MockResponse{};
            response.status = 503;
            response.headers = {{"Content-Type", "application/json"}};
            response.body = nlohmann::json{{"error", detail::kMockTooManyDelaysMessage}}.dump();
        } else {
            ++waitingDelays;
            const bool stopped = wake.wait_for(lock, response.delay, [this] { return stopping; });
            --waitingDelays;
            if (stopped) {
                response = detail::MockResponse{};
                response.status = 503;
                response.headers = {{"Content-Type", "application/json"}};
                response.body = R"({"error":"The mock server stopped"})";
            }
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
    // httplib matches handler patterns with std::regex, whose matcher recurses once per character
    // of the path: a long path could overflow a worker thread's stack. `handle` routes on
    // `req.target` and never reads `req.path`, so the pre-routing handler (which runs before the
    // match, on the server's own non-const Request) sets the path to "/" and one literal pattern
    // takes every request; the body is still read by httplib (as raw bytes, see below).
    // TRACE and CONNECT (no body read, no handler list in httplib) are answered here directly.
    // Every `Content-Type` is hidden from httplib as `kHiddenContentType` before it reads the body.
    s.set_pre_routing_handler([this](const httplib::Request& in, httplib::Response& out) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): not a const object, see above.
        auto& request = const_cast<httplib::Request&>(in);
        // Header names compare without case in httplib, so this drops every spelling.
        request.headers.erase(kHiddenContentType);
        if (hasTransferCoding(request)) {
            refuseTransferCoding(out);
            return httplib::Server::HandlerResponse::Handled;
        }
        if (in.method == "TRACE" || in.method == "CONNECT") {
            handle(in, out);
            return httplib::Server::HandlerResponse::Handled;
        }
        request.path = kRoutedPath;
        // Without `Content-Length` httplib would read a POST, PUT or PATCH body until the client
        // closes, with no size limit (a DELETE it reads as empty). Such a request has no body
        // (RFC 9112 §6.3): say so.
        if ((in.method == "POST" || in.method == "PUT" || in.method == "PATCH") &&
            !request.has_header("Content-Length")) {
            request.set_header("Content-Length", "0");
        }
        std::vector<std::string> contentTypes;
        const auto [first, last] = request.headers.equal_range("Content-Type");
        for (auto it = first; it != last; ++it) {
            contentTypes.push_back(it->second);
        }
        request.headers.erase("Content-Type");
        for (auto& value : contentTypes) {
            request.headers.emplace(kHiddenContentType, std::move(value));
        }
        return httplib::Server::HandlerResponse::Unhandled;
    });
    s.Get(kRoutedPath, handler); // GET and HEAD
    s.Post(kRoutedPath, handler);
    s.Put(kRoutedPath, handler);
    s.Patch(kRoutedPath, handler);
    s.Delete(kRoutedPath, handler);
    s.Options(kRoutedPath, handler);
    // Errors httplib answers itself (413 for a body above 1 MB, 400 for a malformed request, ...)
    // and route answers without a body (`/status/{code}`) get a JSON error too.
    s.set_error_handler([](const httplib::Request&, httplib::Response& res) {
        if (res.status == 413) {
            tBodyLeftUnread = true; // httplib refused the body without reading it
        }
        // 411 comes only from `refuseTransferCoding`, which streams its own body.
        if (!res.body.empty() || res.status == 411) {
            return httplib::Server::HandlerResponse::Unhandled;
        }
        // httplib says "Internal Server Error" for any code it has no phrase for.
        const std::string_view phrase = httplib::status_message(res.status);
        std::string message;
        if (res.status == 413) {
            message = "The request body is larger than 1 MB";
        } else if (res.status != 500 && phrase == "Internal Server Error") {
            message = "Status " + std::to_string(res.status);
        } else {
            message = phrase;
        }
        res.set_content(nlohmann::json{{"error", message}}.dump(), "application/json");
        return httplib::Server::HandlerResponse::Handled;
    });
    s.set_exception_handler(
        [](const httplib::Request&, httplib::Response& res, const std::exception_ptr&) {
            res.status = 500;
            res.set_content(R"({"error":"The mock server failed on this request"})",
                            "application/json");
        });
}

MockServer::MockServer() : impl_(std::make_unique<Impl>()) {}

MockServer::~MockServer() { stop(); }

MockStart MockServer::start(std::uint16_t port) {
    if (impl_->server) {
        return {.ok = false, .error = "Cannot start the mock server: it is already running"};
    }
    // httplib's Server constructor ignores SIGPIPE process-wide (POSIX), so a client that closes
    // early cannot kill the app through a write; nothing else in the app relies on SIGPIPE.
    auto server = std::make_unique<MockHttpServer>();
    impl_->configure(*server);

    const auto inUse = [port] {
        return MockStart{.ok = false,
                         .error = "Port " + std::to_string(port) +
                                  " is in use; change it in Preferences"};
    };
    const auto needsPrivilege = [port] {
        return MockStart{.ok = false,
                         .error = "Port " + std::to_string(port) +
                                  " needs administrator rights; change it in Preferences"};
    };
    // A program on 0.0.0.0 would get the client's connection on some systems: in use too.
    if (const auto problem = detail::probeWildcardPort(port);
        problem == detail::PortProblem::InUse) {
        return inUse();
    } else if (problem == detail::PortProblem::NeedsPrivilege) {
        return needsPrivilege();
    }

    errno = 0;
#ifdef _WIN32
    ::WSASetLastError(0);
#endif
    int bound = 0;
    if (port == 0) {
        bound = server->bind_to_any_port(std::string(kLoopback));
    } else {
        bound = server->bind_to_port(std::string(kLoopback), port) ? port : -1;
    }
    const int error = bound > 0 ? 0 : lastSocketError();
    if (bound <= 0) {
        if (port != 0 && error != 0 &&
            detail::bindErrorProblem(error) == detail::PortProblem::NeedsPrivilege) {
            return needsPrivilege();
        }
        if (port != 0 && (error == 0 || isAddressInUse(error))) {
            return inUse();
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
    auto done = std::make_shared<std::atomic<bool>>(false);
    impl_->thread = std::thread([raw, done] {
        raw->listen_after_bind();
        *done = true;
    });
    // Wait (at most 5 s) until it listens or its thread ended; httplib's wait_until_ready() has no
    // bound.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!raw->is_running() && !*done && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!raw->is_running() || *done) {
        bool stopCalled = false;
        while (!*done) {
            if (!stopCalled && raw->is_running()) {
                raw->stop();
                stopCalled = true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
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

int MockServer::waitingDelays() const { return impl_->waitingDelays; }

} // namespace mr::http
