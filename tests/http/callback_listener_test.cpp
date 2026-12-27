#include "callback_loop.h"
#include "mr/http/callback_listener.h"
#include "mr/http/client.h"
#include "port_probe.h"
#include "socket_test_helpers.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <thread>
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
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

using namespace std::chrono_literals;
using mr::core::Header;
using mr::core::Request;
using mr::http::CallbackOptions;
using mr::http::CallbackResult;
using mr::http::CancelToken;

/// Keeps Winsock started for the test process (nothing on POSIX).
[[maybe_unused]] const socket_test::Network network;

/// A non-loopback IPv4 address of this machine, found without sending anything (a UDP
/// "connect" only picks a route), or nullopt when there is none.
std::optional<std::string> nonLoopbackAddress() {
#ifdef _WIN32
    const socket_test::Native s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#else
    const socket_test::Native s = ::socket(AF_INET, SOCK_DGRAM, 0);
#endif
    if (s == socket_test::kNone) {
        return std::nullopt;
    }
    sockaddr_in remote{};
    remote.sin_family = AF_INET;
    remote.sin_port = htons(9);
    ::inet_pton(AF_INET, "192.0.2.1", &remote.sin_addr); // TEST-NET-1; nothing is sent
    std::optional<std::string> result;
    if (::connect(s, reinterpret_cast<const sockaddr*>(&remote), sizeof(remote)) == 0) {
        sockaddr_in local{};
        socklen_t length = sizeof(local);
        if (::getsockname(s, reinterpret_cast<sockaddr*>(&local), &length) == 0) {
            char text[INET_ADDRSTRLEN] = {};
            ::inet_ntop(AF_INET, &local.sin_addr, text, sizeof(text));
            const std::string address = text;
            if (address.rfind("127.", 0) != 0 && address != "0.0.0.0") {
                result = address;
            }
        }
    }
    socket_test::closeNative(s);
    return result;
}

/// Runs `listenForCallback` on a thread; `port()` waits until it is listening.
class Listening {
  public:
    explicit Listening(CallbackOptions options) {
        auto ready = std::make_shared<std::promise<int>>();
        portFuture_ = ready->get_future();
        result_ = std::async(std::launch::async, [this, options = std::move(options), ready] {
            bool called = false;
            auto r = mr::http::listenForCallback(options, cancel_, [&](int p) {
                called = true;
                ready->set_value(p);
            });
            if (!called) {
                ready->set_value(-1);
            }
            return r;
        });
        port_ = portFuture_.get();
    }
    Listening(const Listening&) = delete;
    Listening& operator=(const Listening&) = delete;
    ~Listening() {
        cancel_.cancel();
        if (result_.valid()) {
            result_.wait();
        }
    }

    int port() const { return port_; }
    void cancel() { cancel_.cancel(); }
    std::string url(const std::string& pathAndQuery) const {
        return "http://127.0.0.1:" + std::to_string(port_) + pathAndQuery;
    }
    /// Whether the listener returned within @p wait.
    bool finishedWithin(std::chrono::milliseconds wait) {
        return result_.wait_for(wait) == std::future_status::ready;
    }
    CallbackResult result() { return result_.get(); }

  private:
    CancelToken cancel_;
    std::future<int> portFuture_;
    std::future<CallbackResult> result_;
    int port_ = -1;
};

CallbackOptions options(std::string state = "S") {
    CallbackOptions o;
    o.state = std::move(state);
    return o;
}

mr::http::SendResult get(const std::string& url, std::vector<Header> headers = {},
                         std::string method = "GET") {
    Request r;
    r.method = std::move(method);
    r.url = url;
    r.headers = std::move(headers);
    mr::http::SendOptions so;
    so.proxy = mr::http::SendOptions::Proxy::None;
    so.timeout = 5s;
    return mr::http::send(r, so, CancelToken{});
}

int status(const mr::http::SendResult& r) { return r.response ? r.response->status : -1; }

TEST(Listener, BindsLoopbackOnly) {
    Listening l(options());
    ASSERT_GT(l.port(), 0);
    {
        const socket_test::Socket loopback;
        EXPECT_TRUE(loopback.connectTo("127.0.0.1", l.port()));
    }
    if (const auto other = nonLoopbackAddress()) {
        const socket_test::Socket outside;
        EXPECT_FALSE(outside.connectTo(other->c_str(), l.port())) << *other;
    }
    EXPECT_FALSE(l.finishedWithin(0ms));
}

TEST(Listener, GoodReplyReturnsCode) {
    Listening l(options());
    const auto reply = get(l.url("/callback?code=abc&state=S"));
    ASSERT_TRUE(reply.response) << reply.message;
    EXPECT_EQ(reply.response->status, 200);
    EXPECT_NE(reply.response->body.find(mr::http::kLoginCompleteText), std::string::npos);
    EXPECT_NE(reply.response->body.find(
                  "Login complete. You can close this tab and return to Millenium Requester."),
              std::string::npos);
    bool htmlType = false;
    for (const auto& h : reply.response->headers) {
        if (h.name == "Content-Type") {
            htmlType = h.value == "text/html; charset=utf-8";
        }
    }
    EXPECT_TRUE(htmlType);
    EXPECT_EQ(reply.response->body.find("<script"), std::string::npos);
    ASSERT_TRUE(l.finishedWithin(2s));
    const auto r = l.result();
    EXPECT_EQ(r.code, "abc");
    EXPECT_TRUE(r.message.empty());
    EXPECT_TRUE(r.error.empty());
}

TEST(Listener, WrongStateKeepsWaiting) {
    Listening l(options());
    EXPECT_EQ(status(get(l.url("/callback?code=abc&state=X"))), 400);
    EXPECT_EQ(status(get(l.url("/callback?code=abc"))), 400);
    EXPECT_EQ(status(get(l.url("/callback?state=S"))), 400);
    EXPECT_EQ(status(get(l.url("/callback?code=abc&state=S"), {}, "POST")), 405);
    EXPECT_FALSE(l.finishedWithin(0ms));
    EXPECT_EQ(status(get(l.url("/callback?code=good&state=S"))), 200);
    ASSERT_TRUE(l.finishedWithin(2s));
    EXPECT_EQ(l.result().code, "good");
}

TEST(Listener, FaviconThenCallback) {
    Listening l(options());
    EXPECT_EQ(status(get(l.url("/favicon.ico"))), 404);
    EXPECT_FALSE(l.finishedWithin(0ms));
    EXPECT_EQ(status(get(l.url("/callback?code=abc&state=S"))), 200);
    ASSERT_TRUE(l.finishedWithin(2s));
    EXPECT_EQ(l.result().code, "abc");
}

TEST(Listener, IdleConnectionDoesNotDelayReply) {
    Listening l(options());
    const socket_test::Socket idle;
    ASSERT_TRUE(idle.connectTo("127.0.0.1", l.port()));
    std::this_thread::sleep_for(50ms);
    const auto start = std::chrono::steady_clock::now();
    EXPECT_EQ(status(get(l.url("/callback?code=abc&state=S"))), 200);
    ASSERT_TRUE(l.finishedWithin(1s));
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1s);
    EXPECT_EQ(l.result().code, "abc");
}

TEST(Listener, ProviderError) {
    Listening l(options());
    const auto reply = get(l.url("/callback?error=access_denied&error_description=nope&state=S"));
    EXPECT_EQ(status(reply), 200);
    ASSERT_TRUE(reply.response);
    EXPECT_NE(reply.response->body.find("Login failed"), std::string::npos);
    ASSERT_TRUE(l.finishedWithin(2s));
    const auto r = l.result();
    EXPECT_EQ(r.message, "Login failed: access_denied: nope");
    EXPECT_EQ(r.error, "access_denied");
    EXPECT_EQ(r.errorDescription, "nope");
    EXPECT_TRUE(r.code.empty());
}

TEST(Listener, ProviderErrorDescriptionIsCutAndEscaped) {
    Listening l(options());
    const std::string longText(300, 'x');
    const auto reply =
        get(l.url("/callback?error=%3Cb%3E&error_description=" + longText + "&state=S"));
    ASSERT_TRUE(reply.response);
    EXPECT_EQ(reply.response->body.find("<b>"), std::string::npos);
    ASSERT_TRUE(l.finishedWithin(2s));
    EXPECT_EQ(l.result().message, "Login failed: <b>: " + std::string(200, 'x'));
}

TEST(Listener, TimesOut) {
    auto o = options();
    o.timeout = 200ms;
    Listening l(o);
    ASSERT_TRUE(l.finishedWithin(2s));
    EXPECT_EQ(l.result().message, "Login timed out after 5 minutes");
}

TEST(Listener, Cancel) {
    Listening l(options());
    std::this_thread::sleep_for(100ms);
    const auto start = std::chrono::steady_clock::now();
    l.cancel();
    ASSERT_TRUE(l.finishedWithin(500ms));
    EXPECT_LT(std::chrono::steady_clock::now() - start, 500ms);
    const auto r = l.result();
    EXPECT_EQ(r.message, mr::http::kCancelledMessage);
    EXPECT_EQ(r.message, "Request cancelled");
    EXPECT_TRUE(r.code.empty());
}

TEST(Listener, BusyPort) {
    const socket_test::Socket busy;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = 0;
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    ASSERT_EQ(::bind(busy.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)), 0);
    ASSERT_EQ(::listen(busy.get(), 1), 0);
    socklen_t length = sizeof(addr);
    ASSERT_EQ(::getsockname(busy.get(), reinterpret_cast<sockaddr*>(&addr), &length), 0);
    const int port = ntohs(addr.sin_port);

    auto o = options();
    o.port = port;
    bool called = false;
    const auto r = mr::http::listenForCallback(o, CancelToken{}, [&](int) { called = true; });
    EXPECT_FALSE(called);
    EXPECT_EQ(r.message, "Port " + std::to_string(port) + " is in use; change the Callback URL");
}

TEST(Listener, FixedPortIsUsed) {
    int port = 0;
    {
        // Find a free port, then release it.
        const socket_test::Socket probe;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        ASSERT_EQ(::bind(probe.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)), 0);
        socklen_t length = sizeof(addr);
        ASSERT_EQ(::getsockname(probe.get(), reinterpret_cast<sockaddr*>(&addr), &length), 0);
        port = ntohs(addr.sin_port);
    }
    auto o = options();
    o.port = port;
    Listening l(o);
    EXPECT_EQ(l.port(), port);
}

TEST(Listener, FixedPortRebindsAfterDroppedConnection) {
    const int port = socket_test::freeLoopbackPort();
    ASSERT_GT(port, 0);
    auto o = options();
    o.port = port;
    const socket_test::Socket idle;
    {
        Listening l(o);
        ASSERT_EQ(l.port(), port);
        ASSERT_TRUE(idle.connectTo("127.0.0.1", port));
        std::this_thread::sleep_for(50ms);
        EXPECT_EQ(status(get(l.url("/callback?code=abc&state=S"))), 200);
        ASSERT_TRUE(l.finishedWithin(2s));
        EXPECT_EQ(l.result().code, "abc");
    }
    // The listener dropped the idle connection abortively: no TIME_WAIT is left on its side.
    EXPECT_TRUE(idle.wasReset());
    Listening again(o);
    EXPECT_EQ(again.port(), port);
}

TEST(Listener, FixedPortRebindsAfterCancelWithOpenConnection) {
    const int port = socket_test::freeLoopbackPort();
    ASSERT_GT(port, 0);
    auto o = options();
    o.port = port;
    const socket_test::Socket open;
    {
        Listening l(o);
        ASSERT_EQ(l.port(), port);
        ASSERT_TRUE(open.connectTo("127.0.0.1", port));
        std::this_thread::sleep_for(50ms);
        l.cancel();
        ASSERT_TRUE(l.finishedWithin(500ms));
        EXPECT_EQ(l.result().message, mr::http::kCancelledMessage);
    }
    EXPECT_TRUE(open.wasReset());
    Listening again(o);
    EXPECT_EQ(again.port(), port);
}

TEST(Listener, HeadCap) {
    Listening l(options());
    const auto big =
        get(l.url("/callback?code=abc&state=S"), {Header{"X-Big", std::string(9000, 'a')}});
    EXPECT_EQ(status(big), 431) << big.message;
    EXPECT_FALSE(l.finishedWithin(0ms));
    EXPECT_EQ(status(get(l.url("/callback?code=abc&state=S"))), 200);
    ASSERT_TRUE(l.finishedWithin(2s));
    EXPECT_EQ(l.result().code, "abc");
}

TEST(Listener, SlowConnectionIsDropped) {
    auto o = options();
    o.readTimeout = 100ms;
    Listening l(o);
    const socket_test::Socket slow;
    ASSERT_TRUE(slow.connectTo("127.0.0.1", l.port()));
    std::this_thread::sleep_for(400ms);
    char byte = 0;
    // The listener closed the idle connection: recv sees end of stream (0) or a reset (< 0).
    EXPECT_LE(socket_test::receiveSome(slow.get(), &byte, 1), 0);
    EXPECT_FALSE(l.finishedWithin(0ms));
}

TEST(CallbackUrl, Parse) {
    auto t = mr::http::parseCallbackUrl("");
    EXPECT_TRUE(t.local);
    EXPECT_EQ(t.port, 0);
    EXPECT_EQ(t.path, "/callback");

    t = mr::http::parseCallbackUrl("http://127.0.0.1:8765/callback");
    EXPECT_TRUE(t.local);
    EXPECT_EQ(t.port, 8765);
    EXPECT_EQ(t.path, "/callback");

    t = mr::http::parseCallbackUrl("http://localhost:9000/cb");
    EXPECT_TRUE(t.local);
    EXPECT_EQ(t.port, 9000);
    EXPECT_EQ(t.path, "/cb");

    t = mr::http::parseCallbackUrl("http://LocalHost/cb?x=1#f");
    EXPECT_TRUE(t.local);
    EXPECT_EQ(t.port, 80);
    EXPECT_EQ(t.path, "/cb");

    t = mr::http::parseCallbackUrl("http://127.0.0.1:8765");
    EXPECT_TRUE(t.local);
    EXPECT_EQ(t.path, "/");

    EXPECT_FALSE(mr::http::parseCallbackUrl("https://app.example.com/cb").local);
    EXPECT_FALSE(mr::http::parseCallbackUrl("http://192.168.1.2:80/cb").local);
    EXPECT_FALSE(mr::http::parseCallbackUrl("https://127.0.0.1:8765/cb").local);
    EXPECT_FALSE(mr::http::parseCallbackUrl("http://127.0.0.1.example.com/cb").local);
    EXPECT_FALSE(mr::http::parseCallbackUrl("http://user@127.0.0.1:8765/cb").local);
    EXPECT_FALSE(mr::http::parseCallbackUrl("http://127.0.0.1:99999/cb").local);
    EXPECT_FALSE(mr::http::parseCallbackUrl("http://127.0.0.1:12ab/cb").local);
    EXPECT_FALSE(mr::http::parseCallbackUrl("http://[::1]:8765/cb").local);
    EXPECT_FALSE(mr::http::parseCallbackUrl("myapp://callback").local);
}

TEST(CallbackUrl, CodeFromPastedUrl) {
    std::string message;
    auto code = mr::http::codeFromRedirectUrl(
        "  http://127.0.0.1:8765/callback?code=a%2Fb&state=S \n", "S", message);
    ASSERT_TRUE(code);
    EXPECT_EQ(*code, "a/b");
    EXPECT_TRUE(message.empty());

    code = mr::http::codeFromRedirectUrl("http://127.0.0.1:8765/callback?code=abc&state=X", "S",
                                         message);
    EXPECT_FALSE(code);
    EXPECT_EQ(message, "The pasted URL has no code for this login");

    message.clear();
    code = mr::http::codeFromRedirectUrl("https://app.example.com/cb", "S", message);
    EXPECT_FALSE(code);
    EXPECT_EQ(message, "The pasted URL has no code for this login");

    code = mr::http::codeFromRedirectUrl(
        "https://app.example.com/cb?error=access_denied&error_description=User+said+no&state=S",
        "S", message);
    EXPECT_FALSE(code);
    EXPECT_EQ(message, "Login failed: access_denied: User said no");

    code = mr::http::codeFromRedirectUrl("https://app.example.com/cb?error=access_denied&state=S",
                                         "S", message);
    EXPECT_FALSE(code);
    EXPECT_EQ(message, "Login failed: access_denied");
}

} // namespace

TEST(CallbackListener, PortHeldOnWildcardIsInUse) {
    const socket_test::WildcardHolder holder;
    ASSERT_GT(holder.port(), 0);
    auto o = options();
    o.port = holder.port();
    bool called = false;
    const auto r = mr::http::listenForCallback(o, CancelToken{}, [&](int) { called = true; });
    EXPECT_FALSE(called);
    EXPECT_EQ(r.message,
              "Port " + std::to_string(holder.port()) + " is in use; change the Callback URL");
}

TEST(CallbackListener, RestartOnSamePortAfterUseWorks) {
    const int port = socket_test::freeLoopbackPort();
    ASSERT_GT(port, 0);
    auto o = options();
    o.port = port;
    o.readTimeout = 200ms;
    socket_test::Socket client;
    {
        Listening l(o);
        ASSERT_EQ(l.port(), port);
        ASSERT_TRUE(client.connectToLoopback(port));
        ASSERT_TRUE(client.sendAll("GET /callback?code=abc&state=S HTTP/1.1\r\n"
                                   "Host: 127.0.0.1\r\n\r\n"));
        EXPECT_NE(client.readResponse().find("200 OK"), std::string::npos);
        // The client keeps its end open: the listener closes first.
        ASSERT_TRUE(l.finishedWithin(3s));
        EXPECT_EQ(l.result().code, "abc");
    }
    client.close();
    Listening again(o);
    EXPECT_EQ(again.port(), port);
}

TEST(CallbackListener, PrivilegedPortNeedsRights) {
    {
        const socket_test::Socket plain;
        const int error = plain.bindTo("127.0.0.1", 80);
#ifdef _WIN32
        const bool privileged = false;
#else
        const bool privileged = error == EACCES;
#endif
        if (!privileged) {
            GTEST_SKIP() << "port 80 needs no rights here (bind error " << error << ")";
        }
    }
    auto o = options();
    o.port = 80;
    bool called = false;
    const auto r = mr::http::listenForCallback(o, CancelToken{}, [&](int) { called = true; });
    EXPECT_FALSE(called);
    EXPECT_EQ(r.message, "Port 80 needs administrator rights; change the Callback URL");
}

TEST(CallbackLoop, FailedPollAlwaysWaits) {
    int failures = 0;
    for (int i = 0; i < 100; ++i) {
        const auto f = mr::http::detail::afterFailedPoll(failures, true);
        EXPECT_FALSE(f.giveUp) << i;
        EXPECT_EQ(f.wait, 100ms) << i;
    }
    for (int i = 1; i <= 9; ++i) {
        const auto f = mr::http::detail::afterFailedPoll(failures, false);
        EXPECT_FALSE(f.giveUp) << i;
        EXPECT_EQ(f.wait, 100ms) << i;
    }
    EXPECT_TRUE(mr::http::detail::afterFailedPoll(failures, false).giveUp);
}

TEST(CallbackListener, SeventeenthConnectionClosesTheOldestIdle) {
    Listening l(options());
    ASSERT_GT(l.port(), 0);
    std::vector<std::unique_ptr<socket_test::Socket>> idle;
    for (int i = 0; i < 16; ++i) {
        idle.push_back(std::make_unique<socket_test::Socket>());
        ASSERT_TRUE(idle.back()->connectToLoopback(l.port())) << i;
    }
    const auto start = std::chrono::steady_clock::now();
    socket_test::Socket last;
    ASSERT_TRUE(last.connectToLoopback(l.port()));
    // Accepting the 17th closes the first connection opened (the oldest idle one) and no other.
    EXPECT_TRUE(idle.front()->endedWithin(3s));
    for (std::size_t i = 1; i < idle.size(); ++i) {
        EXPECT_FALSE(idle[i]->readableNow()) << i;
    }
    ASSERT_TRUE(last.sendAll("GET /callback?code=abc&state=S HTTP/1.1\r\n"
                             "Host: 127.0.0.1\r\n\r\n"));
    EXPECT_NE(last.readResponse().find("200 OK"), std::string::npos);
    last.close();
    ASSERT_TRUE(l.finishedWithin(3s));
    EXPECT_LT(std::chrono::steady_clock::now() - start, 6s);
    EXPECT_EQ(l.result().code, "abc");
}

TEST(CallbackListener, CancelAfterTheOutcomeKeepsTheOutcome) {
    // The seam pauses the listener in its drain (the outcome is known, the reply sent, the
    // client still connected) until the test has cancelled.
    std::promise<void> inDrain;
    std::promise<void> cancelled;
    auto resume = cancelled.get_future().share();
    std::atomic<int> drainSteps{0};
    mr::http::detail::setDrainHookForTesting([&, resume] {
        if (drainSteps.fetch_add(1) == 0) {
            inDrain.set_value();
            resume.wait();
        }
    });
    // Clears the hook however the test ends (a failed ASSERT returns early).
    struct ClearHook {
        ClearHook() = default;
        ClearHook(const ClearHook&) = delete;
        ClearHook& operator=(const ClearHook&) = delete;
        ~ClearHook() { mr::http::detail::setDrainHookForTesting({}); }
    } clearHook;
    {
        Listening l(options());
        socket_test::Socket client;
        ASSERT_TRUE(client.connectToLoopback(l.port()));
        ASSERT_TRUE(client.sendAll("GET /callback?code=abc&state=S HTTP/1.1\r\n"
                                   "Host: 127.0.0.1\r\n\r\n"));
        EXPECT_NE(client.readResponse().find("200 OK"), std::string::npos);
        // The client keeps its end open, so the listener is still draining the reply.
        const bool paused = inDrain.get_future().wait_for(3s) == std::future_status::ready;
        l.cancel();
        cancelled.set_value();
        ASSERT_TRUE(paused) << "the listener never reached its drain";
        ASSERT_TRUE(l.finishedWithin(3s));
        // The drain went on after the cancel, and the outcome was kept.
        EXPECT_GE(drainSteps.load(), 2);
        const auto r = l.result();
        EXPECT_EQ(r.code, "abc");
        EXPECT_TRUE(r.message.empty()) << r.message;
    }
}

TEST(PortProbe, OtherBindErrorsAreFree) {
    using mr::http::detail::bindErrorProblem;
    using mr::http::detail::PortProblem;
#ifdef _WIN32
    EXPECT_EQ(bindErrorProblem(WSAEADDRNOTAVAIL), PortProblem::Free);
    EXPECT_EQ(bindErrorProblem(WSAENOBUFS), PortProblem::Free);
    EXPECT_EQ(bindErrorProblem(WSAEADDRINUSE), PortProblem::InUse);
    // On Windows a bind refused with WSAEACCES means another socket holds the port with
    // SO_EXCLUSIVEADDRUSE: in use, not a privilege matter.
    EXPECT_EQ(bindErrorProblem(WSAEACCES), PortProblem::InUse);
#else
    EXPECT_EQ(bindErrorProblem(EADDRNOTAVAIL), PortProblem::Free);
    EXPECT_EQ(bindErrorProblem(ENOBUFS), PortProblem::Free);
    EXPECT_EQ(bindErrorProblem(EADDRINUSE), PortProblem::InUse);
    EXPECT_EQ(bindErrorProblem(EACCES), PortProblem::NeedsPrivilege);
#endif
}
