#include <cstdint>
#include <cstdio>
#include <fstream>
#include <gtest/gtest.h>
#include <mr/storage/app_data.h>
#include <random>
#include <sstream>

namespace fs = std::filesystem;
using namespace mr;

namespace {

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

class AppData : public ::testing::Test {
  protected:
    void SetUp() override {
        std::random_device rd;
        dir = fs::temp_directory_path() / ("mr-appdata-test-" + std::to_string(rd()));
        fs::create_directories(dir);
    }
    void TearDown() override {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::path dir;
};

} // namespace

TEST_F(AppData, GlobalsRoundTrip) {
    core::Globals g;
    g.variables = {{.name = "base", .value = "http://x", .secret = false},
                   {.name = "key", .value = "", .secret = true}};
    g.current = {{"key", "k1"}, {"base", ""}};
    const auto file = dir / "sub" / "globals.yaml";
    std::string error;
    ASSERT_TRUE(storage::saveGlobals(file, g, error)) << error;
    EXPECT_EQ(slurp(file).find("k1") != std::string::npos, true);
    const auto loaded = storage::loadGlobals(file, error);
    EXPECT_EQ(error, "");
    EXPECT_EQ(loaded, g);
    // Same meaning: the file is not rewritten.
    std::ofstream(file, std::ios::binary | std::ios::app) << "# note\n";
    ASSERT_TRUE(storage::saveGlobals(file, g, error)) << error;
    EXPECT_NE(slurp(file).find("# note"), std::string::npos);
}

TEST_F(AppData, MissingGlobalsFileIsEmpty) {
    std::string error = "stale";
    const auto g = storage::loadGlobals(dir / "nope.yaml", error);
    EXPECT_EQ(error, "");
    EXPECT_EQ(g, core::Globals{});
    EXPECT_FALSE(fs::exists(dir / "nope.yaml"));
}

TEST_F(AppData, BrokenGlobalsFileIsReportedAndNeverOverwritten) {
    const auto file = dir / "globals.yaml";
    std::ofstream(file, std::ios::binary) << "variables: [oops\n";
    std::string error;
    const auto g = storage::loadGlobals(file, error);
    EXPECT_NE(error, "");
    EXPECT_EQ(g, core::Globals{});
    EXPECT_FALSE(storage::saveGlobals(file, core::Globals{}, error));
    EXPECT_NE(error, "");
    EXPECT_EQ(slurp(file), "variables: [oops\n");
}

namespace {

core::Cookie persistent(std::string name, std::string value) {
    core::Cookie c;
    c.domain = "127.0.0.1";
    c.path = "/api";
    c.secure = true;
    c.expires = 4102444800; // 2100-01-01
    c.name = std::move(name);
    c.value = std::move(value);
    c.httpOnly = true;
    return c;
}

} // namespace

TEST_F(AppData, CookieJarKeyIsStableHex) {
    const auto a = storage::cookieJarKey("", "-");
    const auto b = storage::cookieJarKey("/c", "dev");
    ASSERT_EQ(a.size(), 16U);
    ASSERT_EQ(b.size(), 16U);
    EXPECT_NE(a, b);
    EXPECT_EQ(a, storage::cookieJarKey("", "-"));
    EXPECT_EQ(a.find_first_not_of("0123456789abcdef"), std::string::npos);
    // Independent FNV-1a 64-bit computation of the same bytes.
    std::uint64_t h = 14695981039346656037ULL;
    for (const char ch : std::string("/c\ndev")) {
        h ^= static_cast<unsigned char>(ch);
        h *= 1099511628211ULL;
    }
    char expected[17];
    std::snprintf(expected, sizeof expected, "%016llx", static_cast<unsigned long long>(h));
    EXPECT_EQ(b, expected);
}

TEST_F(AppData, CookieJarRoundTrip) {
    const auto file = dir / "cookies" / "k.json";
    const std::vector<core::Cookie> jar{persistent("a", "1"), persistent("b", "two words")};
    std::string error;
    ASSERT_TRUE(storage::saveCookieJar(file, "/c", "dev", jar, error)) << error;
    EXPECT_TRUE(fs::exists(file));
    const auto back = storage::loadCookieJar(file, error);
    EXPECT_EQ(error, "");
    EXPECT_EQ(back, jar);
    // Unchanged meaning: not rewritten.
    const auto before = fs::last_write_time(file);
    const auto text = slurp(file);
    ASSERT_TRUE(storage::saveCookieJar(file, "/c", "dev", jar, error)) << error;
    EXPECT_EQ(slurp(file), text);
    EXPECT_EQ(fs::last_write_time(file), before);
}

TEST_F(AppData, SessionCookiesAreNotWritten) {
    const auto file = dir / "k.json";
    core::Cookie session = persistent("s", "x");
    session.expires = 0;
    std::string error;
    ASSERT_TRUE(storage::saveCookieJar(file, "", "", {session}, error)) << error;
    EXPECT_FALSE(fs::exists(file)); // nothing to write, no file
    ASSERT_TRUE(storage::saveCookieJar(file, "", "", {session, persistent("p", "1")}, error));
    const auto back = storage::loadCookieJar(file, error);
    ASSERT_EQ(back.size(), 1U);
    EXPECT_EQ(back[0].name, "p");
    EXPECT_EQ(slurp(file).find("\"s\""), std::string::npos);
    // Emptying the jar empties the file.
    ASSERT_TRUE(storage::saveCookieJar(file, "", "", {session}, error));
    EXPECT_TRUE(storage::loadCookieJar(file, error).empty());
    EXPECT_EQ(error, "");
}

TEST_F(AppData, DeeplyNestedCookieJarIsReportedNotParsed) {
    const auto file = dir / "k.json";
    {
        std::ofstream out(file, std::ios::binary);
        out << R"({"version":1,"cookies":)" << std::string(100000, '[') << std::string(100000, ']')
            << "}";
    }
    std::string error;
    EXPECT_TRUE(storage::loadCookieJar(file, error).empty());
    EXPECT_NE(error.find("not a cookie jar (invalid JSON)"), std::string::npos) << error;
}

TEST_F(AppData, UnreadableCookieJarIsKeptAndReported) {
    const auto file = dir / "k.json";
    {
        std::ofstream out(file, std::ios::binary);
        out << "{ not json";
    }
    std::string error;
    EXPECT_TRUE(storage::loadCookieJar(file, error).empty());
    EXPECT_NE(error, "");
    error.clear();
    EXPECT_FALSE(storage::saveCookieJar(file, "", "", {persistent("a", "1")}, error));
    EXPECT_NE(error, "");
    EXPECT_EQ(slurp(file), "{ not json");
}

TEST_F(AppData, BadGlobalNameRefusesGlobals) {
    const auto file = dir / "globals.yaml";
    const std::string text = "version: 1\nvariables:\n  - name: baseUrl\n    value: h\n  - name: "
                             "ok\nvalues:\n  Token: t\n";
    std::ofstream(file, std::ios::binary) << text;
    std::string error;
    const auto g = storage::loadGlobals(file, error);
    EXPECT_EQ(g, core::Globals{});
    EXPECT_EQ(error,
              "Variable names must be snake_case (lowercase letters, digits and _, starting "
              "with a letter; one namespace before a colon is allowed): baseUrl (globals.yaml), "
              "Token (globals.yaml)");
    core::Globals good;
    good.variables = {{.name = "base_url", .value = "h", .secret = false}};
    EXPECT_FALSE(storage::saveGlobals(file, good, error));
    EXPECT_NE(error.find("baseUrl"), std::string::npos) << error;
    EXPECT_EQ(slurp(file), text);
}
