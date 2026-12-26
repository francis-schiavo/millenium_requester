#include "store_internal.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <gtest/gtest.h>
#include <mr/storage/store.h>
#include <mr/storage/tokens.h>
#include <random>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;
using namespace mr;
using namespace std::chrono_literals;

namespace {

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void spit(const fs::path& p, const std::string& s) {
    std::ofstream out(p, std::ios::binary);
    out << s;
}

core::OAuth2Token token(std::string owner, std::string environment, std::string access) {
    core::OAuth2Token t;
    t.owner = std::move(owner);
    t.environment = std::move(environment);
    t.grant = core::OAuth2Grant::ClientCredentials;
    t.tokenUrl = "https://auth.example.com/token";
    t.clientId = "my-app";
    t.scope = "read write";
    t.accessToken = std::move(access);
    return t;
}

/// 2026-12-23T18:04:00Z.
std::chrono::system_clock::time_point sampleExpiry() {
    using namespace std::chrono;
    return sys_days{year{2026} / December / 23} + hours{18} + minutes{4};
}

class Tokens : public ::testing::Test {
  protected:
    void SetUp() override {
        std::random_device rd;
        dir = fs::temp_directory_path() / ("mr-tokens-test-" + std::to_string(rd()));
        fs::create_directories(dir);
        spit(dir / "collection.yaml", "version: 1\nname: x\n");
    }
    void TearDown() override {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::path file() const { return dir / std::string(storage::kTokensFile); }
    fs::path dir;
};

} // namespace

TEST_F(Tokens, MissingFileLoadsEmpty) {
    const auto loaded = storage::loadTokens(dir);
    EXPECT_TRUE(loaded.error.empty());
    EXPECT_TRUE(loaded.tokens.empty());
}

TEST_F(Tokens, SaveThenLoad) {
    auto a = token("", "dev", "aaa");
    a.expiresAt = sampleExpiry();
    a.refreshToken = "rrr";
    auto b = token("pets/list", "", "bbb");
    b.grant = core::OAuth2Grant::AuthorizationCode;
    b.authUrl = "https://auth.example.com/authorize?audience=api";
    ASSERT_TRUE(storage::saveToken(dir, a).ok);
    const auto saved = storage::saveToken(dir, b);
    ASSERT_TRUE(saved.ok) << saved.error;
    ASSERT_EQ(saved.written.size(), 1U);
    EXPECT_EQ(saved.written[0], fs::path("tokens.local.yaml"));
    const auto loaded = storage::loadTokens(dir);
    ASSERT_TRUE(loaded.error.empty()) << loaded.error;
    ASSERT_EQ(loaded.tokens.size(), 2U);
    EXPECT_EQ(loaded.tokens[0], a);
    EXPECT_EQ(loaded.tokens[1], b);
}

TEST_F(Tokens, FileShapeMatchesSpec) {
    auto a = token("", "dev", "eyJ");
    a.expiresAt = sampleExpiry();
    ASSERT_TRUE(storage::saveToken(dir, a).ok);
    EXPECT_EQ(slurp(file()), "tokens:\n"
                             "  - owner: \"\"\n"
                             "    environment: dev\n"
                             "    grant: client_credentials\n"
                             "    tokenUrl: https://auth.example.com/token\n"
                             "    clientId: my-app\n"
                             "    scope: read write\n"
                             "    accessToken: eyJ\n"
                             "    expiresAt: 2026-12-23T18:04:00Z\n");
}

TEST_F(Tokens, SaveReplacesSameOwnerAndEnvironment) {
    ASSERT_TRUE(storage::saveToken(dir, token("pets", "dev", "old")).ok);
    ASSERT_TRUE(storage::saveToken(dir, token("pets", "dev", "new")).ok);
    const auto loaded = storage::loadTokens(dir);
    ASSERT_EQ(loaded.tokens.size(), 1U);
    EXPECT_EQ(loaded.tokens[0].accessToken, "new");
}

TEST_F(Tokens, SaveMergesWithOtherWriter) {
    ASSERT_TRUE(storage::saveToken(dir, token("", "dev", "a1")).ok);
    // Another window adds entry B behind our back.
    spit(file(), slurp(file()) +
                     "  - owner: pets\n    environment: prod\n    grant: client_credentials\n"
                     "    tokenUrl: https://t\n    clientId: c\n    scope: s\n"
                     "    accessToken: b1\n");
    ASSERT_TRUE(storage::saveToken(dir, token("", "dev", "a2")).ok);
    const auto loaded = storage::loadTokens(dir);
    ASSERT_TRUE(loaded.error.empty()) << loaded.error;
    ASSERT_EQ(loaded.tokens.size(), 2U);
    EXPECT_EQ(loaded.tokens[0].accessToken, "a2");
    EXPECT_EQ(loaded.tokens[1].owner, "pets");
    EXPECT_EQ(loaded.tokens[1].accessToken, "b1");
}

TEST_F(Tokens, UnchangedSaveDoesNotRewrite) {
    const auto t = token("", "dev", "same");
    ASSERT_TRUE(storage::saveToken(dir, t).ok);
    const auto before = slurp(file());
    const auto mtime = fs::last_write_time(file());
    std::this_thread::sleep_for(20ms);
    const auto again = storage::saveToken(dir, t);
    EXPECT_TRUE(again.ok);
    EXPECT_TRUE(again.written.empty());
    EXPECT_EQ(slurp(file()), before);
    EXPECT_EQ(fs::last_write_time(file()), mtime);
}

TEST_F(Tokens, HandFormattedFileWithSameMeaningIsKept) {
    const std::string text = "# mine\ntokens:\n- owner: ''\n  environment: dev\n"
                             "  tokenUrl: https://auth.example.com/token\n  clientId: my-app\n"
                             "  scope: read write\n  accessToken: same\n";
    spit(file(), text);
    const auto saved = storage::saveToken(dir, token("", "dev", "same"));
    EXPECT_TRUE(saved.ok);
    EXPECT_TRUE(saved.written.empty());
    EXPECT_EQ(slurp(file()), text);
}

TEST_F(Tokens, UnparsableFileIsNeverOverwritten) {
    const std::string text = "tokens: [oops";
    spit(file(), text);
    const auto loaded = storage::loadTokens(dir);
    EXPECT_TRUE(loaded.tokens.empty());
    EXPECT_EQ(loaded.error.rfind("tokens.local.yaml: ", 0), 0U) << loaded.error;
    const auto saved = storage::saveToken(dir, token("", "", "x"));
    EXPECT_FALSE(saved.ok);
    EXPECT_FALSE(saved.error.empty());
    EXPECT_TRUE(saved.written.empty());
    const auto removed = storage::removeToken(dir, "", "");
    EXPECT_FALSE(removed.ok);
    EXPECT_EQ(slurp(file()), text);
}

TEST_F(Tokens, UnparsableFileBetweenReadsIsKept) {
    ASSERT_TRUE(storage::saveToken(dir, token("", "", "first")).ok);
    const std::string broken = "{not yaml";
    storage::detail::setBeforeCompareHookForTesting([&](const fs::path& f) {
        if (f.filename() == storage::kTokensFile) {
            spit(f, broken);
        }
    });
    const auto saved = storage::saveToken(dir, token("", "", "second"));
    storage::detail::setBeforeCompareHookForTesting({});
    EXPECT_EQ(slurp(file()), broken);
    EXPECT_FALSE(saved.ok);
    EXPECT_TRUE(saved.written.empty());
    ASSERT_EQ(saved.skipped.size(), 1U);
    EXPECT_EQ(saved.skipped[0], fs::path(storage::kTokensFile));
}

TEST_F(Tokens, WrongShapesAreErrors) {
    for (const std::string text : {"tokens: 3\n", "- a\n", "tokens:\n  - 3\n",
                                   "tokens:\n  - grant: password\n", "tokens:\n  - owner: [a]\n"}) {
        spit(file(), text);
        EXPECT_FALSE(storage::loadTokens(dir).error.empty()) << text;
    }
}

TEST_F(Tokens, RemoveTokenKeepsOthersAndLeavesEmptyList) {
    ASSERT_TRUE(storage::saveToken(dir, token("", "dev", "a")).ok);
    ASSERT_TRUE(storage::saveToken(dir, token("", "prod", "b")).ok);
    ASSERT_TRUE(storage::removeToken(dir, "", "dev").ok);
    auto loaded = storage::loadTokens(dir);
    ASSERT_EQ(loaded.tokens.size(), 1U);
    EXPECT_EQ(loaded.tokens[0].environment, "prod");
    const auto noop = storage::removeToken(dir, "", "dev");
    EXPECT_TRUE(noop.ok);
    EXPECT_TRUE(noop.written.empty());
    ASSERT_TRUE(storage::removeToken(dir, "", "prod").ok);
    ASSERT_TRUE(fs::exists(file()));
    EXPECT_EQ(slurp(file()), "tokens: []\n");
    EXPECT_TRUE(storage::loadTokens(dir).tokens.empty());
}

TEST_F(Tokens, RemoveWithoutFileCreatesNothing) {
    const auto removed = storage::removeToken(dir, "", "dev");
    EXPECT_TRUE(removed.ok);
    EXPECT_FALSE(fs::exists(file()));
    EXPECT_FALSE(fs::exists(dir / ".gitignore"));
}

TEST_F(Tokens, CreatesGitignoreLikeLocalFiles) {
    ASSERT_FALSE(fs::exists(dir / ".gitignore"));
    const auto saved = storage::saveToken(dir, token("", "", "x"));
    ASSERT_TRUE(saved.ok) << saved.error;
    ASSERT_TRUE(fs::exists(dir / ".gitignore"));
    EXPECT_EQ(slurp(dir / ".gitignore"), "*.local.yaml\n");
    EXPECT_TRUE(saved.warning.empty());
}

TEST_F(Tokens, WarnsWhenGitignoreDoesNotCover) {
    spit(dir / ".gitignore", "build/\n");
    const auto saved = storage::saveToken(dir, token("", "", "x"));
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_FALSE(saved.warning.empty());
    EXPECT_EQ(slurp(dir / ".gitignore"), "build/\n");
}

TEST_F(Tokens, FileIsNotARequestOrEnvironment) {
    const auto without = storage::loadCollection(dir);
    ASSERT_TRUE(without.collection) << without.error;
    ASSERT_TRUE(storage::saveToken(dir, token("", "", "x")).ok);
    fs::remove(dir / ".gitignore"); // compare like with like
    const auto with = storage::loadCollection(dir);
    ASSERT_TRUE(with.collection) << with.error;
    EXPECT_EQ(*with.collection, *without.collection);
    EXPECT_EQ(with.warnings, without.warnings);
    EXPECT_EQ(with.unreadable, without.unreadable);
    EXPECT_EQ(with.local, without.local);
    const auto names = storage::namesInUse(dir);
    EXPECT_EQ(std::ranges::find(names, "tokens"), names.end());
    EXPECT_EQ(core::uniqueSlug(with.collection->root, "Tokens"), "tokens");
}

TEST_F(Tokens, ExpiresAtRoundTripsUtc) {
    auto t = token("", "", "x");
    t.expiresAt = sampleExpiry();
    ASSERT_TRUE(storage::saveToken(dir, t).ok);
    EXPECT_NE(slurp(file()).find("expiresAt: 2026-12-23T18:04:00Z\n"), std::string::npos);
    const auto loaded = storage::loadTokens(dir);
    ASSERT_EQ(loaded.tokens.size(), 1U);
    EXPECT_EQ(loaded.tokens[0].expiresAt, sampleExpiry());

    for (const std::string bad :
         {"2026-12-23 18:04:00Z", "2026-13-01T00:00:00Z", "2026-02-30T00:00:00Z",
          "2026-12-23T24:00:00Z", "2026-12-23T18:04:00", "2026-12-23T18:04:60Z", "soon", ""}) {
        spit(file(), "tokens:\n  - owner: a\n    accessToken: x\n    expiresAt: \"" + bad +
                         "\"\n  - owner: b\n    accessToken: y\n");
        const auto broken = storage::loadTokens(dir);
        EXPECT_FALSE(broken.error.empty()) << bad;
        EXPECT_TRUE(broken.tokens.empty()) << bad;
    }
}
