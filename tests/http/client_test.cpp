#include "client_seam.h"
#include "http_version.h"
#include "mr/http/client.h"
#include "socket_test_helpers.h"
#include "test_server.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <gtest/gtest.h>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>

namespace {

using namespace std::chrono_literals;
using mr::core::Body;
using mr::core::BodyKind;
using mr::core::Header;
using mr::core::Request;
using mr::http::CancelToken;
using mr::http::ErrorKind;
using mr::http::SendOptions;

Request get(std::string url) {
    Request r;
    r.url = std::move(url);
    return r;
}

/// A string written by server threads and read by the test thread.
class Shared {
  public:
    void set(std::string v) {
        const std::lock_guard<std::mutex> lock(mutex_);
        value_ = std::move(v);
    }
    std::string get() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return value_;
    }

  private:
    mutable std::mutex mutex_;
    std::string value_;
};

void addHello(TestServer& s) {
    s.server().Get("/hello", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("hi", "text/plain");
        res.set_header("X-Test", "1");
    });
}

} // namespace

TEST(HttpClient, GetReturnsStatusHeadersBody) {
    TestServer s;
    addHello(s);
    const auto result = mr::http::send(get(s.url("/hello")), {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    ASSERT_TRUE(result.response.has_value());
    EXPECT_EQ(result.response->status, 200);
    EXPECT_EQ(result.response->body, "hi");
    bool found = false;
    for (const auto& h : result.response->headers) {
        if (h.name == "X-Test" && h.value == "1") {
            found = true;
        }
    }
    EXPECT_TRUE(found);
    EXPECT_GT(result.response->timings.total.count(), 0);
}

TEST(HttpClient, PostSendsBodyAndJsonContentType) {
    Shared seenType;
    TestServer s;
    s.server().Post("/echo", [&](const httplib::Request& req, httplib::Response& res) {
        seenType.set(req.get_header_value("Content-Type"));
        res.set_content(req.body, "text/plain");
    });
    Request r = get(s.url("/echo"));
    r.method = "POST";
    r.body = Body{BodyKind::Json, R"({"a":1})", "", {}, {}};
    const auto result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->body, R"({"a":1})");
    EXPECT_EQ(seenType.get(), "application/json");
}

TEST(HttpClient, DisabledHeadersAreNotSent) {
    std::atomic<bool> off{true};
    std::atomic<bool> on{false};
    TestServer s;
    s.server().Get("/h", [&](const httplib::Request& req, httplib::Response& res) {
        off = req.has_header("X-Off");
        on = req.has_header("X-On");
        res.set_content("ok", "text/plain");
    });
    Request r = get(s.url("/h"));
    r.headers = {Header{"X-Off", "1", false}, Header{"X-On", "1", true}};
    const auto result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_FALSE(off);
    EXPECT_TRUE(on);
}

TEST(HttpClient, HeadersWithLineBreaksAreNeverSent) {
    std::atomic<bool> evil{false};
    std::atomic<bool> good{false};
    TestServer s;
    s.server().Get("/h", [&](const httplib::Request& req, httplib::Response& res) {
        evil = req.has_header("X-Evil");
        good = req.has_header("X-Good");
        res.set_content("ok", "text/plain");
    });
    Request r = get(s.url("/h"));
    r.headers = {Header{"X-A", "1\r\nX-Evil: 1", true}, Header{"X-B\nX-Evil", "1", true},
                 Header{"X-Good", "1", true}};
    const auto result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_FALSE(evil);
    EXPECT_TRUE(good);
}

TEST(HttpClient, AddsHttpSchemeWhenMissing) {
    TestServer s;
    addHello(s);
    const auto result =
        mr::http::send(get("127.0.0.1:" + std::to_string(s.port()) + "/hello"), {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->status, 200);
}

TEST(HttpClient, FollowsRedirectsOnlyWhenEnabled) {
    TestServer s;
    addHello(s);
    s.server().Get("/r", [](const httplib::Request&, httplib::Response& res) {
        res.set_redirect("/hello", 302);
    });
    SendOptions on;
    on.followRedirects = true;
    SendOptions off;
    off.followRedirects = false;
    const auto a = mr::http::send(get(s.url("/r")), on, CancelToken{});
    ASSERT_EQ(a.error, ErrorKind::None) << a.message;
    EXPECT_EQ(a.response->status, 200);
    EXPECT_EQ(a.response->body, "hi");
    const auto b = mr::http::send(get(s.url("/r")), off, CancelToken{});
    ASSERT_EQ(b.error, ErrorKind::None) << b.message;
    EXPECT_EQ(b.response->status, 302);
}

TEST(HttpClient, SendReportsConnectError) {
    const auto result = mr::http::send(get("http://127.0.0.1:1/"), {}, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::Connect);
    EXPECT_FALSE(result.response.has_value());
    EXPECT_NE(result.message.find("127.0.0.1"), std::string::npos) << result.message;
}

TEST(HttpClient, TimeoutReportsTimeout) {
    TestServer s;
    s.server().Get("/slow", [&](const httplib::Request&, httplib::Response& res) {
        s.sleepInterruptibly(500ms);
        res.set_content("late", "text/plain");
    });
    SendOptions o;
    o.timeout = 100ms;
    const auto result = mr::http::send(get(s.url("/slow")), o, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::Timeout) << result.message;
}

TEST(HttpClient, CancelStopsSlowRequest) {
    TestServer s;
    s.server().Get("/slow", [&](const httplib::Request&, httplib::Response& res) {
        s.sleepInterruptibly(2s);
        res.set_content("late", "text/plain");
    });
    CancelToken token;
    std::thread canceller([&] {
        std::this_thread::sleep_for(100ms);
        token.cancel();
    });
    const auto start = std::chrono::steady_clock::now();
    const auto result = mr::http::send(get(s.url("/slow")), {}, token);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    canceller.join();
    EXPECT_EQ(result.error, ErrorKind::Cancelled) << result.message;
    EXPECT_LT(elapsed, 1s);
}

TEST(HttpClient, InvalidUrlReportsInvalidUrl) {
    const auto result = mr::http::send(get("http://"), {}, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::InvalidUrl) << result.message;
}

TEST(HttpClient, GetWithBodyStaysGet) {
    Shared seenMethod;
    Shared seenLength;
    TestServer s;
    s.server().Get("/g", [&](const httplib::Request& req, httplib::Response& res) {
        // cpp-httplib does not read GET bodies, so check the announced length instead.
        seenMethod.set(req.method);
        seenLength.set(req.get_header_value("Content-Length"));
        res.set_content("ok", "text/plain");
    });
    Request r = get(s.url("/g"));
    r.body = Body{BodyKind::Raw, "payload", "", {}, {}};
    const auto result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->status, 200);
    EXPECT_EQ(seenMethod.get(), "GET");
    EXPECT_EQ(seenLength.get(), "7");
}

TEST(HttpClient, RejectsNonHttpSchemes) {
    const auto result = mr::http::send(get("file:///etc/hostname"), {}, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::InvalidUrl);
    EXPECT_FALSE(result.response.has_value());
    EXPECT_EQ(result.message, "Only http:// and https:// URLs are supported");
}

TEST(HttpClient, RefusesRedirectToOtherProtocol) {
    TestServer s;
    s.server().Get("/r", [](const httplib::Request&, httplib::Response& res) {
        res.set_redirect("ftp://127.0.0.1/x", 302);
    });
    SendOptions on;
    on.followRedirects = true;
    const auto result = mr::http::send(get(s.url("/r")), on, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::InvalidUrl) << result.message;
    EXPECT_FALSE(result.response.has_value());
}

TEST(HttpClient, SchemeLessUrlWithLaterSchemeInQueryIsHttp) {
    TestServer s;
    addHello(s);
    const auto result = mr::http::send(
        get("127.0.0.1:" + std::to_string(s.port()) + "/hello?u=http://x"), {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->status, 200);
}

TEST(HttpClient, PostRedirectedWith303BecomesGet) {
    Shared seenMethod;
    TestServer s;
    s.server().Post("/login", [](const httplib::Request&, httplib::Response& res) {
        res.set_redirect("/hello", 303);
    });
    s.server().Get("/hello", [&](const httplib::Request& req, httplib::Response& res) {
        seenMethod.set(req.method);
        res.set_content("hi", "text/plain");
    });
    Request r = get(s.url("/login"));
    r.method = "POST";
    r.body = Body{BodyKind::Raw, "user=a", "", {}, {}};
    SendOptions on;
    on.followRedirects = true;
    const auto result = mr::http::send(r, on, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->status, 200);
    EXPECT_EQ(result.response->body, "hi");
    EXPECT_EQ(seenMethod.get(), "GET");
}

TEST(HttpClient, TimeoutZeroMeansNoTimeout) {
    TestServer s;
    s.server().Get("/slow", [&](const httplib::Request&, httplib::Response& res) {
        s.sleepInterruptibly(1500ms);
        res.set_content("late", "text/plain");
    });
    SendOptions o;
    o.timeout = 0ms;
    const auto result = mr::http::send(get(s.url("/slow")), o, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->body, "late");
}

TEST(HttpClient, MaxRedirectsIsEnforced) {
    TestServer s;
    addHello(s);
    s.server().Get("/r1", [](const httplib::Request&, httplib::Response& res) {
        res.set_redirect("/r2", 302);
    });
    s.server().Get("/r2", [](const httplib::Request&, httplib::Response& res) {
        res.set_redirect("/r3", 302);
    });
    s.server().Get("/r3", [](const httplib::Request&, httplib::Response& res) {
        res.set_redirect("/hello", 302);
    });
    SendOptions limited;
    limited.maxRedirects = 2;
    const auto a = mr::http::send(get(s.url("/r1")), limited, CancelToken{});
    EXPECT_EQ(a.error, ErrorKind::Other) << a.message;
    EXPECT_NE(a.message.find("redirect"), std::string::npos) << a.message;
    SendOptions unlimited;
    unlimited.maxRedirects = -1;
    const auto b = mr::http::send(get(s.url("/r1")), unlimited, CancelToken{});
    ASSERT_EQ(b.error, ErrorKind::None) << b.message;
    EXPECT_EQ(b.response->body, "hi");
}

TEST(HttpClient, PostWithNoBodySendsNoContentType) {
    std::atomic<bool> hasType{true};
    Shared length;
    TestServer s;
    s.server().Post("/p", [&](const httplib::Request& req, httplib::Response& res) {
        hasType = req.has_header("Content-Type");
        length.set(req.get_header_value("Content-Length"));
        res.set_content("ok", "text/plain");
    });
    Request r = get(s.url("/p"));
    r.method = "POST";
    const auto result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_FALSE(hasType);
    EXPECT_EQ(length.get(), "0");
}

TEST(HttpClient, StandardMethodsAreUpperCased) {
    Shared seen;
    TestServer s;
    s.server().set_pre_routing_handler([&](const httplib::Request& req, httplib::Response& res) {
        seen.set(req.method);
        res.status = 204;
        return httplib::Server::HandlerResponse::Handled;
    });
    const std::pair<const char*, const char*> cases[] = {
        {"get", "GET"},     {"head", "HEAD"},     {"post", "POST"},       {"put", "PUT"},
        {"patch", "PATCH"}, {"delete", "DELETE"}, {"options", "OPTIONS"}, {"trace", "TRACE"},
    };
    for (const auto& [typed, expected] : cases) {
        Request r = get(s.url("/m"));
        r.method = typed;
        const auto result = mr::http::send(r, {}, CancelToken{});
        ASSERT_EQ(result.error, ErrorKind::None) << typed << ": " << result.message;
        EXPECT_EQ(seen.get(), expected) << typed;
    }
    // cpp-httplib only parses standard method names (case-sensitively), so a custom method that
    // is sent untouched is answered with 400 and never reaches the handler; upper-casing it
    // ("pri" -> "PRI", which httplib knows) would have been handled.
    seen.set("");
    Request custom = get(s.url("/m"));
    custom.method = "pri";
    const auto result = mr::http::send(custom, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->status, 400);
    EXPECT_EQ(seen.get(), "");
}

TEST(HttpClient, ResolveErrorHasKindResolve) {
    const auto result = mr::http::send(get("http://nonexistent.invalid/"), {}, CancelToken{});
    if (result.error != ErrorKind::Resolve) {
        GTEST_SKIP() << "resolver did not report a resolve failure: " << result.message;
    }
    EXPECT_NE(result.message.find("nonexistent.invalid"), std::string::npos) << result.message;
}

TEST(HttpClient, TlsErrorHasKindTls) {
    TestServer s;
    s.setReadTimeout(200ms); // the TLS hello gets no answer: drop it soon
    addHello(s);
    const auto result = mr::http::send(
        get("https://127.0.0.1:" + std::to_string(s.port()) + "/hello"), {}, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::Tls) << result.message;
}

TEST(HttpClient, ReasonPhraseIsReported) {
    TestServer s;
    s.server().Get("/missing",
                   [](const httplib::Request&, httplib::Response& res) { res.status = 404; });
    const auto result = mr::http::send(get(s.url("/missing")), {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->status, 404);
    EXPECT_EQ(result.response->reason, "Not Found");
}

TEST(HttpClient, Ipv6HostIsBracketedInMessages) {
    const auto result = mr::http::send(get("http://[::1]:1/"), {}, CancelToken{});
    EXPECT_NE(result.error, ErrorKind::None);
    EXPECT_NE(result.message.find("[::1]:1"), std::string::npos) << result.message;
}

TEST(HttpClient, HttpVersionIsReported) {
    TestServer s;
    addHello(s);
    const auto result = mr::http::send(get(s.url("/hello")), {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->httpVersion, "HTTP/1.1");
}

TEST(HttpClient, ExplicitHttp2WithoutSupportIsReported) {
    if (mr::http::http2Available()) {
        GTEST_SKIP() << "this libcurl build supports HTTP/2";
    }
    TestServer s;
    addHello(s);
    SendOptions o;
    o.httpVersion = mr::http::HttpVersion::Http2;
    const auto result = mr::http::send(get(s.url("/hello")), o, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::Other);
    EXPECT_EQ(result.message, "HTTP/2 is not available in this build of libcurl");
}

TEST(HttpClient, AutoVersionOverPlainHttpIsHttp1_1) {
    TestServer s;
    addHello(s);
    const auto result = mr::http::send(get(s.url("/hello")), {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->httpVersion, "HTTP/1.1");
}

TEST(HttpClient, ResponseIsTruncatedAtCap) {
    TestServer server;
    server.server().Get("/big", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(std::string(2 * 1024 * 1024, 'x'), "text/plain");
    });
    SendOptions options;
    options.maxResponseBytes = 1024 * 1024;
    CancelToken token;
    const auto result = mr::http::send(get(server.url("/big")), options, token);
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    ASSERT_TRUE(result.response.has_value());
    EXPECT_TRUE(result.response->truncated);
    EXPECT_EQ(result.response->body.size(), std::size_t{1024 * 1024});
    EXPECT_EQ(result.response->status, 200);
    // A body that fits is not marked.
    options.maxResponseBytes = 4 * 1024 * 1024;
    const auto whole = mr::http::send(get(server.url("/big")), options, token);
    ASSERT_TRUE(whole.response.has_value());
    EXPECT_FALSE(whole.response->truncated);
    EXPECT_EQ(whole.response->body.size(), std::size_t{2 * 1024 * 1024});
}

namespace {
/// The token `cancelAtCap` cancels; set by the test that installs it.
CancelToken* capToken = nullptr;
void cancelAtCap() { capToken->cancel(); }
} // namespace

TEST(HttpClient, CancelAtTheSizeCapIsCancelled) {
    TestServer server;
    server.server().Get("/big", [](const httplib::Request&, httplib::Response& res) {
        res.set_content(std::string(2 * 1024 * 1024, 'x'), "text/plain");
    });
    SendOptions options;
    options.maxResponseBytes = 1024 * 1024;
    CancelToken token;
    capToken = &token;
    // The user's cancel lands at the moment the cap trips; the cancel must win.
    mr::http::detail::sizeCapHookForTest = cancelAtCap;
    const auto result = mr::http::send(get(server.url("/big")), options, token);
    mr::http::detail::sizeCapHookForTest = nullptr;
    capToken = nullptr;
    EXPECT_EQ(result.error, ErrorKind::Cancelled) << result.message;
    EXPECT_EQ(result.message, mr::http::kCancelledMessage);
    EXPECT_FALSE(result.response.has_value());
}

#if GTEST_HAS_DEATH_TEST
TEST(HttpClient, QuitDuringALoginLeavesNoCrash) {
    const std::string savedStyle = GTEST_FLAG_GET(death_test_style);
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            // Leaked on purpose: the child exits while the request is still in flight.
            auto* server = new TestServer;
            server->server().Get("/token", [server](const httplib::Request&, httplib::Response&) {
                server->sleepInterruptibly(60s); // accepts, never answers
            });
            std::atomic<bool> started{false};
            std::thread([server, &started] {
                started = true;
                const auto result = mr::http::send(get(server->url("/token")), {}, CancelToken{});
                std::ignore = result;
            }).detach();
            while (!started) {
                std::this_thread::sleep_for(10ms);
            }
            std::this_thread::sleep_for(200ms); // the request is now waiting for an answer
            std::exit(0);
        },
        ::testing::ExitedWithCode(0), "");
    GTEST_FLAG_SET(death_test_style, savedStyle);
}
#else
TEST(HttpClient, QuitDuringALoginLeavesNoCrash) { GTEST_SKIP() << "no death tests here"; }
#endif

TEST(HttpVersionChoice, CoversEveryCombination) {
    using mr::http::HttpVersion;
    using mr::http::detail::chooseHttpVersion;
    const auto autoYes = chooseHttpVersion(HttpVersion::Auto, true);
    EXPECT_EQ(autoYes.curlValue, static_cast<long>(CURL_HTTP_VERSION_2TLS));
    EXPECT_TRUE(autoYes.error.empty());
    const auto autoNo = chooseHttpVersion(HttpVersion::Auto, false);
    EXPECT_FALSE(autoNo.curlValue.has_value());
    EXPECT_TRUE(autoNo.error.empty());
    for (const bool avail : {true, false}) {
        const auto h1 = chooseHttpVersion(HttpVersion::Http1_1, avail);
        EXPECT_EQ(h1.curlValue, static_cast<long>(CURL_HTTP_VERSION_1_1));
        EXPECT_TRUE(h1.error.empty());
    }
    const auto h2Yes = chooseHttpVersion(HttpVersion::Http2, true);
    EXPECT_EQ(h2Yes.curlValue, static_cast<long>(CURL_HTTP_VERSION_2_0));
    EXPECT_TRUE(h2Yes.error.empty());
    const auto h2No = chooseHttpVersion(HttpVersion::Http2, false);
    EXPECT_FALSE(h2No.curlValue.has_value());
    EXPECT_EQ(h2No.error, "HTTP/2 is not available in this build of libcurl");
}

// cpp-httplib refuses methods it does not know (400 before any handler), so a raw socket reads
// what a custom method puts on the wire.
TEST(HttpClient, CustomMethodReachesTheServerAsTyped) {
    [[maybe_unused]] const socket_test::Network network;
    const socket_test::Socket listener;
    ASSERT_EQ(listener.bindTo("127.0.0.1", 0), 0);
    ASSERT_EQ(::listen(listener.get(), 1), 0);
    const int port = listener.localPort();
    std::string received;
    std::thread server([&] {
        if (!socket_test::readableWithin(listener.get(), 10s)) {
            return; // the client never came: the assertions below fail
        }
        const socket_test::Native client = ::accept(listener.get(), nullptr, nullptr);
        if (client == socket_test::kNone) {
            return;
        }
        std::string in;
        char buffer[4096];
        for (;;) {
            const auto end = in.find("\r\n\r\n");
            if (end != std::string::npos) {
                std::size_t length = 0;
                if (const auto at = in.find("Content-Length: "); at != std::string::npos) {
                    length = std::stoul(in.substr(at + 16));
                }
                if (in.size() >= end + 4 + length) {
                    break;
                }
            }
            if (!socket_test::readableWithin(client, 10s)) {
                break;
            }
            const long long n = socket_test::receiveSome(client, buffer, sizeof(buffer));
            if (n <= 0) {
                break;
            }
            in.append(buffer, static_cast<std::size_t>(n));
        }
        received = in;
        const std::string reply =
            "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok";
        std::ignore = socket_test::sendSome(client, reply.data(), reply.size());
        socket_test::closeNative(client);
    });
    Request r = get("http://127.0.0.1:" + std::to_string(port) + "/cache/item?x=1");
    r.method = "PURGE";
    r.body = Body{BodyKind::Raw, "payload", "text/plain", {}, {}};
    const auto result = mr::http::send(r, {}, CancelToken{});
    server.join();
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->status, 200);
    EXPECT_EQ(result.response->body, "ok");
    EXPECT_TRUE(received.starts_with("PURGE /cache/item?x=1 HTTP/1.1\r\n")) << received;
    EXPECT_NE(received.find("\r\nContent-Type: text/plain\r\n"), std::string::npos) << received;
    EXPECT_NE(received.find("\r\nContent-Length: 7\r\n"), std::string::npos) << received;
    EXPECT_TRUE(received.ends_with("\r\n\r\npayload")) << received;
}
