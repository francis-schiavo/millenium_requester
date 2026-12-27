#include "mr/http/callback_listener.h"

#include "callback_loop.h"
#include "mr/core/url.h"
#include "mr/http/client.h"
#include "mr/http/oauth2.h"
#include "port_probe.h"
#include "text.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace mr::http {

namespace {

using Clock = std::chrono::steady_clock;

// ---- Platform layer -----------------------------------------------------------------------

#ifdef _WIN32
using NativeSocket = SOCKET;
const NativeSocket kInvalidSocket = INVALID_SOCKET;

void closeNative(NativeSocket s) { ::closesocket(s); }

/// Starts Winsock for the lifetime of the object (reference-counted by Windows).
class NetworkInit {
  public:
    NetworkInit() {
        WSADATA data{};
        ok_ = ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }
    NetworkInit(const NetworkInit&) = delete;
    NetworkInit& operator=(const NetworkInit&) = delete;
    ~NetworkInit() {
        if (ok_) {
            ::WSACleanup();
        }
    }

  private:
    bool ok_ = false;
};

/// Whether the last socket call failed only because it would block.
bool wouldBlock() {
    const int e = ::WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINTR || e == WSAEINPROGRESS;
}

bool makeNonBlocking(NativeSocket s) {
    u_long on = 1;
    return ::ioctlsocket(s, static_cast<long>(FIONBIO), &on) == 0;
}

/// Exclusive use of the address, so a port another process bound really fails to bind.
void prepareListener(NativeSocket s) {
    const BOOL on = TRUE;
    ::setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&on),
                 sizeof(on));
}

void prepareAccepted(NativeSocket /*s*/) {}

/// The error code of the last failed socket call.
int lastSocketError() { return ::WSAGetLastError(); }

/// Whether the last failed `accept` only means no connection is waiting.
bool noPendingConnection() {
    const int e = ::WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINTR || e == WSAECONNRESET;
}

/// A new IPv4 TCP socket.
NativeSocket newTcpSocket() { return ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); }

/// The next pending connection on @p listener, or `kInvalidSocket`.
NativeSocket acceptOne(NativeSocket listener) { return ::accept(listener, nullptr, nullptr); }

int pollSockets(std::vector<pollfd>& fds, int timeoutMs) {
    return ::WSAPoll(fds.data(), static_cast<ULONG>(fds.size()), timeoutMs);
}

long long receiveSome(NativeSocket s, char* buffer, std::size_t size) {
    return ::recv(s, buffer, static_cast<int>(size), 0);
}

long long sendSome(NativeSocket s, const char* data, std::size_t size) {
    return ::send(s, data, static_cast<int>(std::min<std::size_t>(size, 1U << 20U)), 0);
}
#else
using NativeSocket = int;
constexpr NativeSocket kInvalidSocket = -1;

void closeNative(NativeSocket s) { ::close(s); }

/// Nothing to start on POSIX.
class NetworkInit {};

bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }

bool makeNonBlocking(NativeSocket s) {
    const int flags = ::fcntl(s, F_GETFL, 0);
    if (flags < 0 || ::fcntl(s, F_SETFL, flags | O_NONBLOCK) != 0) {
        return false;
    }
    ::fcntl(s, F_SETFD, FD_CLOEXEC);
    return true;
}

void prepareAccepted(NativeSocket s) {
#ifdef SO_NOSIGPIPE
    const int on = 1;
    ::setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#else
    (void)s;
#endif
}

/// SO_REUSEADDR lets the port be bound again while old connections on it are in TIME_WAIT; a
/// port another socket listens on still fails (Linux and BSD alike). Never SO_REUSEPORT.
void prepareListener(NativeSocket s) {
    const int on = 1;
    ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
}

/// The error code of the last failed socket call.
int lastSocketError() { return errno; }

/// Whether the last failed `accept` only means no connection is waiting.
bool noPendingConnection() {
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == ECONNABORTED;
}

/// A new IPv4 TCP socket, close-on-exec where the system can set it atomically.
NativeSocket newTcpSocket() {
#ifdef SOCK_CLOEXEC
    return ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, IPPROTO_TCP);
#else
    return ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#endif
}

/// The next pending connection on @p listener, or `kInvalidSocket`.
NativeSocket acceptOne(NativeSocket listener) {
#ifdef __linux__
    return ::accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
#else
    return ::accept(listener, nullptr, nullptr);
#endif
}

int pollSockets(std::vector<pollfd>& fds, int timeoutMs) {
    return ::poll(fds.data(), static_cast<nfds_t>(fds.size()), timeoutMs);
}

long long receiveSome(NativeSocket s, char* buffer, std::size_t size) {
    return ::recv(s, buffer, size, 0);
}

long long sendSome(NativeSocket s, const char* data, std::size_t size) {
#ifdef MSG_NOSIGNAL
    return ::send(s, data, size, MSG_NOSIGNAL);
#else
    return ::send(s, data, size, 0);
#endif
}
#endif

/// Makes closing @p s abortive (`SO_LINGER {1, 0}`: a reset, no TIME_WAIT left on the port), for
/// connections the listener drops while the client still has them open.
void makeCloseAbortive(NativeSocket s) {
    linger option{};
    option.l_onoff = 1;
    option.l_linger = 0;
    ::setsockopt(s, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&option), sizeof(option));
}

/// Owns one socket; closes it on destruction.
class Socket {
  public:
    Socket() = default;
    explicit Socket(NativeSocket s) : s_(s) {}
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    Socket(Socket&& other) noexcept : s_(std::exchange(other.s_, kInvalidSocket)) {}
    Socket& operator=(Socket&& other) noexcept {
        if (this != &other) {
            reset();
            s_ = std::exchange(other.s_, kInvalidSocket);
        }
        return *this;
    }
    ~Socket() { reset(); }

    [[nodiscard]] NativeSocket get() const { return s_; }
    [[nodiscard]] bool valid() const { return s_ != kInvalidSocket; }
    void reset() {
        if (s_ != kInvalidSocket) {
            closeNative(s_);
            s_ = kInvalidSocket;
        }
    }

  private:
    NativeSocket s_ = kInvalidSocket;
};

/// A listening socket and the port it got, or the error of the call that failed.
struct Listened {
    /// The non-blocking listening socket; invalid when `error` is set.
    Socket socket;
    /// The bound port.
    int port = 0;
    /// The socket error of the failed call (0 when it failed without one, or did not fail).
    int error = 0;
    /// Whether the socket listens.
    [[nodiscard]] bool ok() const { return socket.valid(); }
};

/// A non-blocking socket listening on 127.0.0.1:@p port, or the error that stopped it.
Listened listenOnLoopback(int port) {
    Listened result;
    if (port < 0 || port > 65535) {
        return result;
    }
    Socket s(newTcpSocket());
    if (!s.valid()) {
        result.error = lastSocketError();
        return result;
    }
    prepareListener(s.get());
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(s.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(s.get(), 16) != 0) {
        result.error = lastSocketError();
        return result;
    }
    if (!makeNonBlocking(s.get())) {
        return result;
    }
    sockaddr_in bound{};
    socklen_t length = sizeof(bound);
    if (::getsockname(s.get(), reinterpret_cast<sockaddr*>(&bound), &length) != 0) {
        result.error = lastSocketError();
        return result;
    }
    result.port = ntohs(bound.sin_port);
    result.socket = std::move(s);
    return result;
}

// ---- HTTP ---------------------------------------------------------------------------------

/// Most connections kept open at once; more are closed on accept.
constexpr std::size_t kMaxConnections = 16;
/// Longest wait for a client to close after its response.
constexpr std::chrono::milliseconds kMaxDrain{1000};

std::string htmlEscape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        case '\'':
            out += "&#39;";
            break;
        default:
            out += c;
        }
    }
    return out;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): `error` then its description, as sent
std::string loginFailedMessage(std::string_view error, std::string_view description) {
    std::string message =
        "Login failed: " + detail::cutCodePoints(error, kMaxErrorDescriptionChars);
    if (!description.empty()) {
        message += ": " + detail::cutCodePoints(description, kMaxErrorDescriptionChars);
    }
    return message;
}

/// A complete HTTP/1.1 response that closes the connection.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): status line, then type, then body
std::string httpResponse(int status, std::string_view reason, std::string_view contentType,
                         std::string_view body, std::string_view extraHeaders = {}) {
    std::string out = "HTTP/1.1 " + std::to_string(status) + " " + std::string(reason) + "\r\n";
    out += "Content-Type: " + std::string(contentType) + "\r\n";
    out += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    out += "Connection: close\r\n";
    out += "Cache-Control: no-store\r\n";
    out += "Referrer-Policy: no-referrer\r\n";
    out += "X-Content-Type-Options: nosniff\r\n";
    out += "Content-Security-Policy: default-src 'none'\r\n";
    out += extraHeaders;
    out += "\r\n";
    out += body;
    return out;
}

std::string plainResponse(int status, std::string_view reason, std::string_view extra = {}) {
    return httpResponse(status, reason, "text/plain; charset=utf-8", std::string(reason) + "\n",
                        extra);
}

std::string pageResponse(std::string_view text) {
    const std::string body = "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\">"
                             "<title>Millenium Requester</title></head>\n<body><p>" +
                             htmlEscape(text) + "</p></body></html>\n";
    return httpResponse(200, "OK", "text/html; charset=utf-8", body);
}

/// The answer to one request head, and the login outcome when it ends the wait.
struct Reply {
    std::string bytes;
    std::optional<CallbackResult> outcome;
};

/// The value of the first parameter @p name, or nullopt.
std::optional<std::string> param(const std::vector<core::QueryParam>& params,
                                 std::string_view name) {
    for (const auto& p : params) {
        if (p.name == name) {
            return p.value;
        }
    }
    return std::nullopt;
}

Reply answer(std::string_view head, const CallbackOptions& options) {
    const std::string_view line = head.substr(0, head.find("\r\n"));
    const std::size_t firstSpace = line.find(' ');
    const std::size_t secondSpace =
        firstSpace == std::string_view::npos ? firstSpace : line.find(' ', firstSpace + 1);
    if (secondSpace == std::string_view::npos ||
        !line.substr(secondSpace + 1).starts_with("HTTP/")) {
        return Reply{.bytes = plainResponse(400, "Bad Request"), .outcome = std::nullopt};
    }
    const std::string_view method = line.substr(0, firstSpace);
    const std::string_view target = line.substr(firstSpace + 1, secondSpace - firstSpace - 1);
    const std::string_view path = target.substr(0, target.find_first_of("?#"));
    if (path != options.path) {
        return Reply{.bytes = plainResponse(404, "Not Found"), .outcome = std::nullopt};
    }
    if (method != "GET") {
        return Reply{.bytes = plainResponse(405, "Method Not Allowed", "Allow: GET\r\n"),
                     .outcome = std::nullopt};
    }
    const auto params = core::splitQuery(target);
    const auto state = param(params, "state");
    if (!state || *state != options.state) {
        return Reply{.bytes = plainResponse(400, "Bad Request"), .outcome = std::nullopt};
    }
    if (const auto error = param(params, "error"); error && !error->empty()) {
        CallbackResult result;
        result.error = *error;
        result.errorDescription = param(params, "error_description").value_or(std::string{});
        result.message = loginFailedMessage(result.error, result.errorDescription);
        return Reply{.bytes = pageResponse(result.message), .outcome = std::move(result)};
    }
    const auto code = param(params, "code");
    if (!code || code->empty()) {
        return Reply{.bytes = plainResponse(400, "Bad Request"), .outcome = std::nullopt};
    }
    CallbackResult result;
    result.code = *code;
    return Reply{.bytes = pageResponse(kLoginCompleteText), .outcome = std::move(result)};
}

/// One accepted connection.
struct Connection {
    enum class Phase : std::uint8_t {
        /// Reading the request head.
        Reading,
        /// Sending the response.
        Writing,
        /// Response sent; reading and discarding until the client closes (so no reset loses
        /// the response).
        Draining
    };
    Socket socket;
    Clock::time_point deadline;
    Phase phase = Phase::Reading;
    std::string in;
    std::string out;
    std::size_t sent = 0;
    bool ending = false;
    bool closed = false;
};

/// Queues @p bytes on @p c and starts writing.
void startReply(Connection& c, std::string bytes, Clock::time_point now,
                std::chrono::milliseconds writeTimeout) {
    c.out = std::move(bytes);
    c.sent = 0;
    c.phase = Connection::Phase::Writing;
    c.deadline = now + writeTimeout;
}

/// Sends what the socket takes; moves to Draining when everything is sent.
void continueWriting(Connection& c, Clock::time_point now, std::chrono::milliseconds drain) {
    while (c.sent < c.out.size()) {
        const long long n = sendSome(c.socket.get(), c.out.data() + c.sent, c.out.size() - c.sent);
        if (n < 0) {
            if (!wouldBlock()) {
                c.closed = true;
            }
            return;
        }
        c.sent += static_cast<std::size_t>(n);
    }
    c.phase = Connection::Phase::Draining;
    c.deadline = now + drain;
}

/// How many of @p connections are still open.
std::size_t openCount(const std::vector<Connection>& connections) {
    return static_cast<std::size_t>(
        std::ranges::count_if(connections, [](const Connection& c) { return !c.closed; }));
}

/// Makes room for a new connection at the limit: closes (abortively) the idle connection, one
/// still reading that has received nothing, with the oldest deadline, from @p connections or the
/// just @p accepted ones. False when none is idle.
bool closeOldestIdle(std::vector<Connection>& connections, std::vector<Connection>& accepted) {
    Connection* oldest = nullptr;
    for (auto* list : {&connections, &accepted}) {
        for (auto& c : *list) {
            if (!c.closed && c.phase == Connection::Phase::Reading && c.in.empty() &&
                (oldest == nullptr || c.deadline < oldest->deadline)) {
                oldest = &c;
            }
        }
    }
    if (oldest == nullptr) {
        return false;
    }
    makeCloseAbortive(oldest->socket.get());
    oldest->socket.reset();
    oldest->closed = true;
    return true;
}

/// Closes every connection abortively, so none leaves TIME_WAIT on the port.
void dropAll(std::vector<Connection>& connections) {
    for (const auto& c : connections) {
        makeCloseAbortive(c.socket.get());
    }
    connections.clear();
}

/// The message when waiting fails after the port was bound.
std::string cannotListenMessage(int error) {
    return "Cannot listen for the login reply: " + std::system_category().message(error);
}

/// The message for a port that cannot be bound, for @p problem.
std::string portProblemMessage(int port, detail::PortProblem problem) {
    if (problem == detail::PortProblem::NeedsPrivilege) {
        return "Port " + std::to_string(port) +
               " needs administrator rights; change the Callback URL";
    }
    return "Port " + std::to_string(port) + " is in use; change the Callback URL";
}

} // namespace

namespace {
/// The hook of `setDrainHookForTesting` (empty: none).
std::function<void()>& drainHook() {
    static std::function<void()> hook;
    return hook;
}
} // namespace

void detail::setDrainHookForTesting(std::function<void()> hook) { drainHook() = std::move(hook); }

CallbackResult listenForCallback(const CallbackOptions& options, const CancelToken& cancel,
                                 const std::function<void(int port)>& onListening) {
    [[maybe_unused]] const NetworkInit network;
    // A program on 0.0.0.0 would get the browser's connection on some systems: in use too.
    if (const auto problem = detail::probeWildcardPort(options.port);
        problem != detail::PortProblem::Free) {
        CallbackResult failed;
        failed.message = portProblemMessage(options.port, problem);
        return failed;
    }
    Listened bound = listenOnLoopback(options.port);
    if (!bound.ok()) {
        CallbackResult failed;
        const auto problem = detail::bindErrorProblem(bound.error);
        failed.message = bound.error != 0 && problem == detail::PortProblem::Free
                             ? cannotListenMessage(bound.error)
                             : portProblemMessage(options.port, problem);
        return failed;
    }
    Socket listener = std::move(bound.socket);
    if (onListening) {
        onListening(bound.port);
    }

    const auto readTimeout = std::max(options.readTimeout, std::chrono::milliseconds{1});
    const auto drain = std::min(readTimeout, kMaxDrain);
    const Clock::time_point giveUpAt = Clock::now() + options.timeout;
    std::optional<CallbackResult> outcome;
    std::vector<Connection> connections;
    std::vector<pollfd> fds;
    std::vector<char> buffer(4096);
    int pollFailures = 0;
    Clock::time_point acceptPausedUntil{};

    for (;;) {
        auto now = Clock::now();
        if (!outcome) {
            if (cancel.isCancelled()) {
                dropAll(connections);
                CallbackResult cancelled;
                cancelled.message = std::string(kCancelledMessage);
                return cancelled;
            }
            if (now >= giveUpAt) {
                dropAll(connections);
                CallbackResult timedOut;
                timedOut.message = std::string(kLoginTimedOutMessage);
                return timedOut;
            }
        }
        std::erase_if(connections, [&](const Connection& c) {
            if (c.closed) {
                return true; // the client closed first, or the socket failed
            }
            if (now >= c.deadline || (outcome && !c.ending)) {
                makeCloseAbortive(c.socket.get());
                return true;
            }
            return false;
        });
        if (outcome && connections.empty()) {
            return *outcome;
        }
        if (outcome) {
            if (const auto& hook = drainHook()) {
                hook();
            }
        }

        Clock::time_point wakeAt = now + detail::kCallbackPollSlice;
        if (!outcome) {
            wakeAt = std::min(wakeAt, giveUpAt);
        }
        fds.clear();
        const bool watchListener = !outcome && now >= acceptPausedUntil;
        if (watchListener) {
            fds.push_back(pollfd{.fd = listener.get(), .events = POLLIN, .revents = 0});
        }
        for (const auto& c : connections) {
            const auto events =
                static_cast<short>(c.phase == Connection::Phase::Writing ? POLLOUT : POLLIN);
            fds.push_back(pollfd{.fd = c.socket.get(), .events = events, .revents = 0});
            wakeAt = std::min(wakeAt, c.deadline);
        }
        const auto waitMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(wakeAt - now).count() + 1;
        const int waitFor =
            static_cast<int>(std::clamp<long long>(waitMs, 0, detail::kCallbackPollSlice.count()));
        if (fds.empty()) {
            // Nothing to watch (accepting paused): WSAPoll refuses an empty set, so just wait.
            std::this_thread::sleep_for(std::chrono::milliseconds(waitFor));
            continue;
        }
        const int ready = pollSockets(fds, waitFor);
        if (ready < 0) {
            const int error = lastSocketError();
            const auto failure = detail::afterFailedPoll(pollFailures, wouldBlock());
            if (failure.giveUp) {
                dropAll(connections);
                if (outcome) {
                    return *outcome;
                }
                CallbackResult failed;
                failed.message = cannotListenMessage(error);
                return failed;
            }
            // Any failed poll waits a slice, so one that keeps failing cannot spin.
            std::this_thread::sleep_for(failure.wait);
            continue;
        }
        pollFailures = 0;
        if (ready == 0) {
            continue;
        }
        now = Clock::now();

        std::size_t index = 0;
        std::vector<Connection> accepted;
        if (watchListener) {
            if ((fds[0].revents & POLLIN) != 0) {
                for (;;) {
                    Socket client(acceptOne(listener.get()));
                    if (!client.valid()) {
                        if (!noPendingConnection()) {
                            // Out of descriptors or similar: skip the listener for one slice
                            // instead of spinning on it while it stays readable.
                            acceptPausedUntil = now + detail::kCallbackPollSlice;
                        }
                        break;
                    }
                    if ((openCount(connections) + accepted.size() >= kMaxConnections &&
                         !closeOldestIdle(connections, accepted)) ||
                        !makeNonBlocking(client.get())) {
                        makeCloseAbortive(client.get());
                        continue; // closed by `client`'s destructor
                    }
                    prepareAccepted(client.get());
                    Connection c;
                    c.socket = std::move(client);
                    c.deadline = now + readTimeout;
                    accepted.push_back(std::move(c));
                }
            }
            index = 1;
        }

        for (auto& c : connections) {
            const short revents = fds[index++].revents;
            if (revents == 0 || c.closed) {
                continue;
            }
            if (c.phase == Connection::Phase::Writing) {
                continueWriting(c, now, drain);
                continue;
            }
            const long long n = receiveSome(c.socket.get(), buffer.data(), buffer.size());
            if (n == 0 || (n < 0 && !wouldBlock())) {
                c.closed = true;
                continue;
            }
            if (n < 0 || c.phase == Connection::Phase::Draining) {
                continue;
            }
            c.in.append(buffer.data(), static_cast<std::size_t>(n));
            const std::size_t end = c.in.find("\r\n\r\n");
            if (end == std::string::npos && c.in.size() <= options.maxHeadBytes) {
                continue;
            }
            if (end == std::string::npos || end + 4 > options.maxHeadBytes) {
                startReply(c, plainResponse(431, "Request Header Fields Too Large"), now,
                           readTimeout);
            } else {
                Reply reply = answer(std::string_view(c.in).substr(0, end), options);
                if (reply.outcome && !outcome) {
                    outcome = std::move(reply.outcome);
                    c.ending = true;
                }
                startReply(c, std::move(reply.bytes), now, readTimeout);
            }
            c.in.clear();
            continueWriting(c, now, drain);
        }
        for (auto& c : accepted) {
            if (!c.closed) {
                connections.push_back(std::move(c));
            }
        }
    }
}

namespace {

std::string_view trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

/// A callback URL the listener cannot serve.
CallbackTarget notLocal() { return CallbackTarget{.local = false, .port = 0, .path = {}}; }

} // namespace

CallbackTarget parseCallbackUrl(std::string_view callbackUrl) {
    const std::string_view url = trimmed(callbackUrl);
    if (url.empty()) {
        return CallbackTarget{.local = true, .port = 0, .path = "/callback"};
    }
    constexpr std::string_view kScheme = "http://";
    if (url.size() < kScheme.size() || lower(url.substr(0, kScheme.size())) != kScheme) {
        return notLocal();
    }
    const std::string_view rest = url.substr(kScheme.size());
    const std::size_t authorityEnd = rest.find_first_of("/?#");
    const std::string_view authority = rest.substr(0, authorityEnd);
    if (authority.find('@') != std::string_view::npos || authority.starts_with('[')) {
        return notLocal();
    }
    const std::size_t colon = authority.find(':');
    const std::string host = lower(authority.substr(0, colon));
    if (host != "127.0.0.1" && host != "localhost") {
        return notLocal();
    }
    int port = 80;
    if (colon != std::string_view::npos && colon + 1 < authority.size()) {
        const std::string_view digits = authority.substr(colon + 1);
        if (digits.size() > 5 ||
            !std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) {
            return notLocal();
        }
        port = 0;
        for (const char c : digits) {
            port = port * 10 + (c - '0');
        }
        if (port > 65535) {
            return notLocal();
        }
    }
    std::string path;
    if (authorityEnd != std::string_view::npos) {
        const std::string_view tail = rest.substr(authorityEnd);
        path = std::string(tail.substr(0, tail.find_first_of("?#")));
    }
    if (path.empty()) {
        path = "/";
    }
    return CallbackTarget{.local = true, .port = port, .path = std::move(path)};
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the plan fixes this signature
std::optional<std::string> codeFromRedirectUrl(std::string_view url, std::string_view state,
                                               std::string& message) {
    const auto params = core::splitQuery(trimmed(url));
    const auto error = param(params, "error");
    if (error && !error->empty()) {
        message =
            loginFailedMessage(*error, param(params, "error_description").value_or(std::string{}));
        return std::nullopt;
    }
    const auto urlState = param(params, "state");
    auto code = param(params, "code");
    if (urlState && *urlState == state && code && !code->empty()) {
        return code;
    }
    message = "The pasted URL has no code for this login";
    return std::nullopt;
}

} // namespace mr::http
