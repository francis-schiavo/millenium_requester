#include <gtest/gtest.h>
#include <mr/core/url.h>
#include <string>
#include <vector>

using namespace mr::core;

TEST(Url, SplitQueryDecodes) {
    const auto params = splitQuery("http://h/p?a=1&b=x%20y&c=+&d");
    ASSERT_EQ(params.size(), 4U);
    EXPECT_EQ(params[0].name, "a");
    EXPECT_EQ(params[0].value, "1");
    EXPECT_EQ(params[1].name, "b");
    EXPECT_EQ(params[1].value, "x y");
    EXPECT_EQ(params[2].name, "c");
    EXPECT_EQ(params[2].value, " ");
    EXPECT_EQ(params[3].name, "d");
    EXPECT_EQ(params[3].value, "");
    EXPECT_TRUE(params[3].enabled);
}

TEST(Url, SplitQueryIgnoresFragmentAndMissingQuery) {
    EXPECT_TRUE(splitQuery("http://h/p").empty());
    EXPECT_TRUE(splitQuery("http://h/p#a=1").empty());
    const auto params = splitQuery("http://h/p?a=1#b=2");
    ASSERT_EQ(params.size(), 1U);
    EXPECT_EQ(params[0].name, "a");
}

TEST(Url, QueryRoundTripsSpecialCharacters) {
    for (const std::string value :
         {"a&b", "x=y", "sp ace", "#frag", "1+1", "é✓", "50%", "{{v}}&"}) {
        const std::vector<QueryParam> in{{"k&=", value, true}, {"plain", value, true}};
        const auto url = withQuery("http://h/p", in);
        const auto out = splitQuery(url);
        ASSERT_EQ(out.size(), 2U) << url;
        EXPECT_EQ(out[0].name, "k&=") << url;
        EXPECT_EQ(out[0].value, value) << url;
        EXPECT_EQ(out[1].value, value) << url;
    }
    EXPECT_EQ(withQuery("http://h/p#top", {{"q", "a b", true}}), "http://h/p?q=a%20b#top");
}

TEST(Url, WithQueryReplacesExistingQuery) {
    EXPECT_EQ(withQuery("http://h/p?old=1#f", {{"n", "2", true}}), "http://h/p?n=2#f");
    EXPECT_EQ(withQuery("http://h/p?old=1#f", {}), "http://h/p#f");
}

TEST(Url, VariablesAreNeverEncoded) {
    EXPECT_EQ(withQuery("http://h", {{"t", "{{token}}", true}}), "http://h?t={{token}}");
    EXPECT_EQ(withQuery("http://h", {{"{{k}}", "a {{v w}}", true}}), "http://h?{{k}}=a%20{{v w}}");
    const auto params = splitQuery("http://h?t={{a&b=c}}&u=1");
    ASSERT_EQ(params.size(), 2U);
    EXPECT_EQ(params[0].value, "{{a&b=c}}");
}

TEST(Url, DisabledParamsAreLeftOut) {
    EXPECT_EQ(withQuery("http://h", {{"a", "1", false}, {"b", "2", true}}), "http://h?b=2");
    EXPECT_EQ(withQuery("http://h", {{"a", "1", false}}), "http://h");
}

TEST(Url, PercentEncodeDecode) {
    EXPECT_EQ(percentEncode("a b/é"), "a%20b%2F%C3%A9");
    EXPECT_EQ(percentDecode("a%20b+%zz%4"), "a b+%zz%4");
    EXPECT_EQ(percentDecode("%C3%A9"), "é");
}

TEST(Url, IsHttpUrlAcceptsOnlyHttpAndHttps) {
    EXPECT_TRUE(mr::core::isHttpUrl("http://example.com/authorize"));
    EXPECT_TRUE(mr::core::isHttpUrl("https://example.com"));
    EXPECT_TRUE(mr::core::isHttpUrl("HTTPS://Example.com/a?b=c"));
    EXPECT_TRUE(mr::core::isHttpUrl("HtTp://x"));
    EXPECT_FALSE(mr::core::isHttpUrl(""));
    EXPECT_FALSE(mr::core::isHttpUrl("file:///tmp/x.exe"));
    EXPECT_FALSE(mr::core::isHttpUrl("search-ms:query=x"));
    EXPECT_FALSE(mr::core::isHttpUrl("ms-msdt:/id"));
    EXPECT_FALSE(mr::core::isHttpUrl("http:example.com"));
    EXPECT_FALSE(mr::core::isHttpUrl("https:/example.com"));
    EXPECT_FALSE(mr::core::isHttpUrl("httpx://example.com"));
    EXPECT_FALSE(mr::core::isHttpUrl(" https://example.com"));
    EXPECT_FALSE(mr::core::isHttpUrl("/authorize"));
    EXPECT_FALSE(mr::core::isHttpUrl("example.com"));
}
