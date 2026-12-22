#include "mr/http/client.h"
#include "test_server.h"

#include <chrono>
#include <gtest/gtest.h>
#include <string>
#include <thread>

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
    TestServer s;
    std::string seenType;
    s.server().Post("/echo", [&](const httplib::Request& req, httplib::Response& res) {
        seenType = req.get_header_value("Content-Type");
        res.set_content(req.body, "text/plain");
    });
    Request r = get(s.url("/echo"));
    r.method = "POST";
    r.body = Body{BodyKind::Json, R"({"a":1})", ""};
    const auto result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->body, R"({"a":1})");
    EXPECT_EQ(seenType, "application/json");
}

TEST(HttpClient, DisabledHeadersAreNotSent) {
    TestServer s;
    bool off = true;
    bool on = false;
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
    TestServer s;
    std::string seenMethod;
    std::string seenLength;
    s.server().Get("/g", [&](const httplib::Request& req, httplib::Response& res) {
        // cpp-httplib does not read GET bodies, so check the announced length instead.
        seenMethod = req.method;
        seenLength = req.get_header_value("Content-Length");
        res.set_content("ok", "text/plain");
    });
    Request r = get(s.url("/g"));
    r.body = Body{BodyKind::Raw, "payload", ""};
    const auto result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->status, 200);
    EXPECT_EQ(seenMethod, "GET");
    EXPECT_EQ(seenLength, "7");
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
    TestServer s;
    std::string seenMethod;
    s.server().Post("/login", [](const httplib::Request&, httplib::Response& res) {
        res.set_redirect("/hello", 303);
    });
    s.server().Get("/hello", [&](const httplib::Request& req, httplib::Response& res) {
        seenMethod = req.method;
        res.set_content("hi", "text/plain");
    });
    Request r = get(s.url("/login"));
    r.method = "POST";
    r.body = Body{BodyKind::Raw, "user=a", ""};
    SendOptions on;
    on.followRedirects = true;
    const auto result = mr::http::send(r, on, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->status, 200);
    EXPECT_EQ(result.response->body, "hi");
    EXPECT_EQ(seenMethod, "GET");
}
