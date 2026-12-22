#include "mr/http/client.h"
#include "test_server.h"

#include <gtest/gtest.h>
#include <mutex>
#include <string>

namespace {

using mr::core::Cookie;
using mr::http::CancelToken;
using mr::http::ErrorKind;
using mr::http::SendOptions;

mr::core::Request get(std::string url) {
    mr::core::Request r;
    r.url = std::move(url);
    return r;
}

const Cookie* find(const std::vector<Cookie>& jar, const std::string& name) {
    for (const Cookie& c : jar) {
        if (c.name == name) {
            return &c;
        }
    }
    return nullptr;
}

} // namespace

TEST(HttpCookies, ServerCookieIsReturned) {
    TestServer s;
    s.server().Get("/login", [](const httplib::Request&, httplib::Response& res) {
        res.set_header("Set-Cookie", "sid=abc123; Path=/; HttpOnly");
        res.set_header("Set-Cookie", "theme=dark; Path=/app; Max-Age=3600");
        res.set_content("ok", "text/plain");
    });
    const auto result = mr::http::send(get(s.url("/login")), {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    const Cookie* sid = find(result.cookies, "sid");
    ASSERT_NE(sid, nullptr);
    EXPECT_EQ(sid->value, "abc123");
    EXPECT_EQ(sid->domain, "127.0.0.1");
    EXPECT_EQ(sid->path, "/");
    EXPECT_EQ(sid->expires, 0);
    EXPECT_TRUE(sid->httpOnly);
    const Cookie* theme = find(result.cookies, "theme");
    ASSERT_NE(theme, nullptr);
    EXPECT_EQ(theme->path, "/app");
    EXPECT_GT(theme->expires, 0);
    EXPECT_FALSE(theme->httpOnly);
}

TEST(HttpCookies, JarCookieIsSent) {
    TestServer s;
    std::mutex mutex;
    std::string seen;
    s.server().Get("/echo", [&](const httplib::Request& req, httplib::Response& res) {
        {
            const std::scoped_lock lock(mutex);
            seen = req.get_header_value("Cookie");
        }
        res.set_content("ok", "text/plain");
    });
    SendOptions options;
    options.cookies.push_back(
        Cookie{.domain = "127.0.0.1", .path = "/", .name = "a", .value = "1"});
    // A cookie for another host must not be sent.
    options.cookies.push_back(
        Cookie{.domain = "example.org", .path = "/", .name = "b", .value = "2"});
    const auto result = mr::http::send(get(s.url("/echo")), options, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    {
        const std::scoped_lock lock(mutex);
        EXPECT_EQ(seen, "a=1");
    }
    // The jar comes back whole, including the cookie that was not sent.
    EXPECT_NE(find(result.cookies, "a"), nullptr);
    EXPECT_NE(find(result.cookies, "b"), nullptr);
}

TEST(HttpCookies, RedirectCookiesAreKept) {
    TestServer s;
    std::mutex mutex;
    std::string seen;
    s.server().Get("/start", [](const httplib::Request&, httplib::Response& res) {
        res.set_header("Set-Cookie", "hop=1; Path=/");
        res.set_redirect("/end");
    });
    s.server().Get("/end", [&](const httplib::Request& req, httplib::Response& res) {
        {
            const std::scoped_lock lock(mutex);
            seen = req.get_header_value("Cookie");
        }
        res.set_header("Set-Cookie", "final=2; Path=/");
        res.set_content("ok", "text/plain");
    });
    const auto result = mr::http::send(get(s.url("/start")), {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    {
        const std::scoped_lock lock(mutex);
        EXPECT_EQ(seen, "hop=1");
    }
    EXPECT_NE(find(result.cookies, "hop"), nullptr);
    EXPECT_NE(find(result.cookies, "final"), nullptr);
}

TEST(HttpCookies, ExpiredByServerLeavesTheJar) {
    TestServer s;
    s.server().Get("/logout", [](const httplib::Request&, httplib::Response& res) {
        res.set_header("Set-Cookie", "sid=; Path=/; Max-Age=0");
        res.set_content("ok", "text/plain");
    });
    SendOptions options;
    options.cookies.push_back(
        Cookie{.domain = "127.0.0.1", .path = "/", .name = "sid", .value = "x"});
    const auto result = mr::http::send(get(s.url("/logout")), options, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(find(result.cookies, "sid"), nullptr);
}
