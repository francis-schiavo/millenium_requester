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
    EXPECT_EQ(cookieHeaderFor("http://example.com/api/v1?q=1", jar, 0), "a=1; b=2; s=3");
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
