#include "mr/core/cookies.h"

#include <gtest/gtest.h>

namespace {

using mr::core::Cookie;
using mr::core::cookieHeaderFor;

Cookie cookie(std::string domain, std::string name, std::string value) {
    Cookie c;
    c.domain = std::move(domain);
    c.name = std::move(name);
    c.value = std::move(value);
    return c;
}

} // namespace

TEST(Cookies, HeaderMatchesHostAndPath) {
    Cookie a = cookie("example.com", "a", "1");
    Cookie b = cookie("example.com", "b", "2");
    b.path = "/api";
    Cookie sub = cookie(".example.com", "s", "3");
    const std::vector<Cookie> jar{a, b, sub, cookie("other.org", "o", "4")};
    EXPECT_EQ(cookieHeaderFor("http://example.com/x", jar, 0), "a=1; s=3");
    EXPECT_EQ(cookieHeaderFor("http://example.com/api/v1?q=1", jar, 0), "b=2; a=1; s=3");
    EXPECT_EQ(cookieHeaderFor("http://www.example.com/", jar, 0), "s=3");
    EXPECT_EQ(cookieHeaderFor("http://example.com/apix", jar, 0), "a=1; s=3");
}

TEST(Cookies, HeaderSkipsSecureOnHttpAndExpired) {
    Cookie secure = cookie("example.com", "s", "1");
    secure.secure = true;
    Cookie old = cookie("example.com", "old", "2");
    old.expires = 100;
    const std::vector<Cookie> jar{secure, old};
    EXPECT_EQ(cookieHeaderFor("http://example.com/", jar, 200), "");
    EXPECT_EQ(cookieHeaderFor("https://example.com/", jar, 200), "s=1");
    EXPECT_EQ(cookieHeaderFor("https://example.com/", jar, 50), "s=1; old=2");
}

TEST(Cookies, SecureCookiesGoOverHttpToLoopbackOnly) {
    Cookie secure = cookie("127.0.0.1", "s", "1");
    secure.secure = true;
    Cookie local = cookie("localhost", "l", "2");
    local.secure = true;
    Cookie other = cookie("example.com", "o", "3");
    other.secure = true;
    const std::vector<Cookie> jar{secure, local, other};
    EXPECT_EQ(cookieHeaderFor("http://127.0.0.1:8080/", jar, 0), "s=1");
    EXPECT_EQ(cookieHeaderFor("http://localhost/", jar, 0), "l=2");
    EXPECT_EQ(cookieHeaderFor("http://example.com/", jar, 0), "");
    Cookie v6 = cookie("::1", "v", "4");
    v6.secure = true;
    EXPECT_EQ(cookieHeaderFor("http://[::1]:80/", {v6}, 0), "v=4");
}

TEST(Cookies, LongestPathComesFirst) {
    Cookie root = cookie("example.com", "r", "1");
    Cookie deep = cookie("example.com", "d", "2");
    deep.path = "/a/b";
    Cookie mid = cookie("example.com", "m", "3");
    mid.path = "/a";
    EXPECT_EQ(cookieHeaderFor("http://example.com/a/b/c", {root, mid, deep}, 0), "d=2; m=3; r=1");
}
