#include <fstream>
#include <gtest/gtest.h>
#include <mr/storage/app_data.h>
#include <optional>
#include <random>
#include <sstream>
#include <string>

namespace fs = std::filesystem;
using namespace mr;

namespace {

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

core::HistoryEntry entry(int n, std::string body = "ok") {
    core::HistoryEntry e;
    e.sentAtMs = 1000 + n;
    e.collectionDir = "/c";
    e.itemPath = {"a", "b"};
    e.environment = "dev";
    e.request.method = "POST";
    e.request.url = "{{base}}/x" + std::to_string(n);
    e.request.headers = {{"X-A", "1", false}};
    e.request.body.kind = core::BodyKind::Json;
    e.request.body.text = "{\"a\":\n1}";
    e.request.auth.kind = core::AuthKind::Bearer;
    e.request.auth.token = "{{token}}";
    e.request.options.timeoutMs = 5;
    e.request.options.proxy = core::ProxyMode::None;
    core::Response r;
    r.status = 200;
    r.reason = "OK";
    r.headers = {{"Content-Type", "text/plain", true}};
    r.body = std::move(body);
    e.response = std::move(r);
    return e;
}

class History : public ::testing::Test {
  protected:
    void SetUp() override {
        std::random_device rd;
        dir = fs::temp_directory_path() / ("mr-history-test-" + std::to_string(rd()));
        fs::create_directories(dir);
    }
    void TearDown() override {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::path dir;
    std::string error;
};

} // namespace

TEST_F(History, AppendAndLoadInOrder) {
    const storage::HistoryLimits limits;
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(storage::appendHistory(dir, entry(i), limits, error)) << error;
    }
    const auto loaded = storage::loadHistory(dir, error);
    EXPECT_EQ(error, "");
    ASSERT_EQ(loaded.size(), 3U);
    EXPECT_EQ(loaded[0].sentAtMs, 1000);
    EXPECT_EQ(loaded[2].request.url, "{{base}}/x2");
    EXPECT_EQ(loaded[1].request, entry(1).request);
    EXPECT_EQ(loaded[1].itemPath, (std::vector<std::string>{"a", "b"}));
    EXPECT_EQ(loaded[1].environment, "dev");
    ASSERT_TRUE(loaded[1].response);
    EXPECT_EQ(loaded[1].response->status, 200);
    EXPECT_EQ(loaded[1].response->body, "ok");
    EXPECT_EQ(loaded[1].response->headers, entry(1).response->headers);
}

TEST_F(History, MaxEntriesTrimsOldest) {
    storage::HistoryLimits limits;
    limits.maxEntries = 3;
    for (int i = 0; i < 5; ++i) {
        ASSERT_TRUE(storage::appendHistory(dir, entry(i), limits, error)) << error;
    }
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_EQ(loaded.size(), 3U);
    EXPECT_EQ(loaded[0].sentAtMs, 1002);
    EXPECT_EQ(loaded[2].sentAtMs, 1004);
}

TEST_F(History, LargeBodyIsCut) {
    storage::HistoryLimits limits;
    limits.maxBodyBytes = 10;
    ASSERT_TRUE(storage::appendHistory(dir, entry(0, std::string(25, 'x')), limits, error));
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_EQ(loaded.size(), 1U);
    EXPECT_EQ(loaded[0].response->body, std::string(10, 'x'));
    EXPECT_TRUE(loaded[0].bodyTruncated);
}

TEST_F(History, FileCapTrims) {
    storage::HistoryLimits limits;
    limits.maxFileBytes = 3000;
    for (int i = 0; i < 20; ++i) {
        ASSERT_TRUE(storage::appendHistory(dir, entry(i, std::string(500, 'x')), limits, error));
    }
    EXPECT_LE(fs::file_size(storage::historyFile(dir)), 3000U);
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_FALSE(loaded.empty());
    EXPECT_LT(loaded.size(), 20U);
    EXPECT_EQ(loaded.back().sentAtMs, 1019); // the newest survives
}

TEST_F(History, CorruptLineIsSkipped) {
    const storage::HistoryLimits limits;
    ASSERT_TRUE(storage::appendHistory(dir, entry(0), limits, error));
    {
        std::ofstream out(storage::historyFile(dir), std::ios::binary | std::ios::app);
        out << "this is not json\n{\"half\": tru"; // and no final line feed
    }
    ASSERT_TRUE(storage::appendHistory(dir, entry(1), limits, error));
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_EQ(loaded.size(), 2U);
    EXPECT_EQ(loaded[1].sentAtMs, 1001);
    EXPECT_EQ(error, "2 unreadable history lines were skipped");
    // Unreadable lines are not dropped by appending.
    EXPECT_NE(slurp(storage::historyFile(dir)).find("this is not json"), std::string::npos);
}

TEST_F(History, DeeplyNestedLineIsSkipped) {
    const storage::HistoryLimits limits;
    ASSERT_TRUE(storage::appendHistory(dir, entry(0), limits, error));
    {
        std::ofstream out(storage::historyFile(dir), std::ios::binary | std::ios::app);
        out << R"({"sentAtMs":1,"request":)" << std::string(100000, '[') << std::string(100000, ']')
            << "}\n";
    }
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_EQ(loaded.size(), 1U);
    EXPECT_EQ(error, "1 unreadable history line was skipped");
}

TEST_F(History, ClearEmptiesHistory) {
    const storage::HistoryLimits limits;
    ASSERT_TRUE(storage::clearHistory(dir, error)); // nothing to clear yet
    EXPECT_FALSE(fs::exists(storage::historyFile(dir)));
    ASSERT_TRUE(storage::appendHistory(dir, entry(0), limits, error));
    ASSERT_TRUE(storage::clearHistory(dir, error)) << error;
    EXPECT_TRUE(storage::loadHistory(dir, error).empty());
    EXPECT_EQ(error, "");
    ASSERT_TRUE(storage::appendHistory(dir, entry(1), limits, error));
    EXPECT_EQ(storage::loadHistory(dir, error).size(), 1U);
}

TEST_F(History, TrimLeavesHeadroom) {
    storage::HistoryLimits limits;
    limits.maxEntries = 10;
    bool trimmed = false;
    for (int i = 0; i < 10; ++i) {
        ASSERT_TRUE(storage::appendHistory(dir, entry(i), limits, error, &trimmed));
        EXPECT_FALSE(trimmed);
    }
    ASSERT_TRUE(storage::appendHistory(dir, entry(10), limits, error, &trimmed));
    EXPECT_TRUE(trimmed);
    EXPECT_EQ(storage::loadHistory(dir, error).size(), 9U); // 90% of 10
    ASSERT_TRUE(storage::appendHistory(dir, entry(11), limits, error, &trimmed));
    EXPECT_FALSE(trimmed); // room again: no rewrite
    EXPECT_EQ(storage::loadHistory(dir, error).size(), 10U);
}

TEST_F(History, LargeBodyIsCutAtCharacter) {
    storage::HistoryLimits limits;
    limits.maxBodyBytes = 4;
    // "ab" + two 3-byte characters: 4 bytes would end inside the first character.
    ASSERT_TRUE(storage::appendHistory(dir, entry(0, "ab\xE2\x82\xAC\xE2\x82\xAC"), limits, error));
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_EQ(loaded.size(), 1U);
    EXPECT_EQ(loaded[0].response->body, "ab");
    EXPECT_TRUE(loaded[0].bodyTruncated);
}

TEST_F(History, TypedCredentialsAreNotStored) {
    core::HistoryEntry e = entry(0);
    e.request.auth.kind = core::AuthKind::Basic;
    e.request.auth.username = "alice";
    e.request.auth.password = "hunter2";
    e.request.auth.token = "tok-123";
    e.request.auth.keyValue = "key-456";
    e.request.options.clientKeyPassphrase = "pass-789";
    e.request.headers = {{"Authorization", "Bearer abc.def", true},
                         {"proxy-authorization", "Basic Zm9v", true},
                         {"Cookie", "a=b; sid={{sid}}", true},
                         {"X-Other", "keep-me", true}};
    ASSERT_TRUE(storage::appendHistory(dir, e, {}, error));
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_EQ(loaded.size(), 1U);
    const core::Request& r = loaded[0].request;
    EXPECT_EQ(r.auth.username, "alice"); // not a secret
    EXPECT_EQ(r.auth.password, "");
    EXPECT_EQ(r.auth.token, "");
    EXPECT_EQ(r.auth.keyValue, "");
    EXPECT_EQ(r.options.clientKeyPassphrase, std::optional<std::string>(""));
    EXPECT_EQ(r.headers[0].value, "");
    EXPECT_EQ(r.headers[1].value, "");
    EXPECT_EQ(r.headers[2].value, ""); // `a=b` is typed text
    EXPECT_EQ(r.headers[3].value, "keep-me");
    const std::string text = slurp(storage::historyFile(dir));
    for (const char* secret : {"hunter2", "tok-123", "key-456", "pass-789", "abc.def", "Zm9v"}) {
        EXPECT_EQ(text.find(secret), std::string::npos) << secret;
    }
}

TEST_F(History, PlaceholderCredentialsAreKept) {
    core::HistoryEntry e = entry(0);
    e.request.auth.password = "{{pw}}";
    e.request.auth.token = "{{a}}{{b}}";
    e.request.auth.keyValue = "{{key}}";
    e.request.options.clientKeyPassphrase = "{{pass}}";
    e.request.headers = {{"Authorization", "Bearer {{token}}", true},
                         {"Cookie", "sid={{sid}}", true}};
    ASSERT_TRUE(storage::appendHistory(dir, e, {}, error));
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_EQ(loaded.size(), 1U);
    const core::Request& r = loaded[0].request;
    EXPECT_EQ(r.auth.password, "{{pw}}");
    EXPECT_EQ(r.auth.token, "{{a}}{{b}}");
    EXPECT_EQ(r.auth.keyValue, "{{key}}");
    EXPECT_EQ(r.options.clientKeyPassphrase, std::optional<std::string>("{{pass}}"));
    EXPECT_EQ(r.headers[0].value, "Bearer {{token}}");
    EXPECT_EQ(r.headers[1].value, "sid={{sid}}");
}

TEST_F(History, SetCookieIsNotStored) {
    core::HistoryEntry e = entry(0);
    e.response->headers = {{"Set-Cookie", "sid=SECRETSID; Path=/", true},
                           {"set-cookie2", "x=y", true},
                           {"Content-Type", "text/plain", true}};
    ASSERT_TRUE(storage::appendHistory(dir, e, {}, error));
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_EQ(loaded.size(), 1U);
    ASSERT_EQ(loaded[0].response->headers.size(), 1U);
    EXPECT_EQ(loaded[0].response->headers[0].name, "Content-Type");
    EXPECT_EQ(slurp(storage::historyFile(dir)).find("SECRETSID"), std::string::npos);
}

TEST_F(History, PlaceholderGrammarDecidesWhatIsKept) {
    struct Case {
        const char* header; // "" tests the auth token field instead
        const char* value;
        bool kept;
    };
    const Case cases[] = {
        {"", "{{a}}secret", false},
        {"", "secret{{a}}", false},
        {"", "{{hunter2", false},
        {"", "{{x}}", true},
        {"", "{{a}}{{b}}", true},
        {"", "{{ a }} {{b}}", true},
        {"Authorization", "Bearer secret{{a}}", false},
        {"Authorization", "Basic {{u}}:hunter2", false},
        {"Authorization", "{{hunter2", false},
        {"Authorization", "Bearer {{hunter2", false},
        {"Authorization", "Bearer abc {{t}}", false},
        {"Authorization", "{{x}}", true},
        {"Authorization", "Bearer {{t}}", true},
        {"Authorization", "bearer  {{ t }}", true},
        {"Cookie", "sid=abc{{x}}", false},
        {"Cookie", "a=b; sid={{x}}", false},
        {"Cookie", "{{unterminated", false},
        {"Cookie", "sid={{sid}}; a={{a}}", true},
        {"Cookie", "{{all}}", true},
    };
    for (const Case& c : cases) {
        core::HistoryEntry e = entry(0);
        e.request.headers.clear();
        e.request.auth.token.clear();
        if (std::string(c.header).empty()) {
            e.request.auth.token = c.value;
        } else {
            e.request.headers = {{c.header, c.value, true}};
        }
        ASSERT_TRUE(storage::clearHistory(dir, error));
        ASSERT_TRUE(storage::appendHistory(dir, e, {}, error));
        const auto loaded = storage::loadHistory(dir, error);
        ASSERT_EQ(loaded.size(), 1U);
        const std::string stored = std::string(c.header).empty()
                                       ? loaded[0].request.auth.token
                                       : loaded[0].request.headers.at(0).value;
        EXPECT_EQ(stored, c.kept ? std::string(c.value) : std::string())
            << c.header << ": " << c.value;
    }
}

TEST_F(History, NonUtf8BodyIsCutExactly) {
    storage::HistoryLimits limits;
    limits.maxBodyBytes = 10;
    ASSERT_TRUE(storage::appendHistory(dir, entry(0, std::string(30, '\x80')), limits, error));
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_EQ(loaded.size(), 1U);
    // 0x80 bytes are replaced by U+FFFD when written, but there are 10 of them, not 0 or 7.
    EXPECT_TRUE(loaded[0].bodyTruncated);
    EXPECT_EQ(loaded[0].response->body.size(), 10U * 3U);
}

TEST_F(History, KindsAreStoredByTheNamesOfTheYamlFormat) {
    auto e = entry(0);
    e.request.auth.kind = core::AuthKind::ApiKey;
    e.request.auth.in = core::ApiKeyIn::Query;
    e.request.body.kind = core::BodyKind::Multipart;
    e.request.options.proxy = core::ProxyMode::Manual;
    ASSERT_TRUE(storage::appendHistory(dir, e, {}, error)) << error;
    const auto text = slurp(storage::historyFile(dir));
    EXPECT_NE(text.find("\"kind\":\"multipart\""), std::string::npos) << text;
    EXPECT_NE(text.find("\"kind\":\"apikey\""), std::string::npos) << text;
    EXPECT_NE(text.find("\"in\":\"query\""), std::string::npos) << text;
    EXPECT_NE(text.find("\"proxy\":\"manual\""), std::string::npos) << text;
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_EQ(loaded.size(), 1U);
    EXPECT_EQ(loaded[0].request, e.request);
}

TEST_F(History, OldIntegerKindsStillLoad) {
    const std::string old =
        R"({"sentAtMs":5,"request":{"method":"GET","url":"u","body":{"kind":4},)"
        R"("auth":{"kind":4,"in":1},"options":{"proxy":2}}})"
        "\n"
        R"({"sentAtMs":6,"request":{"method":"GET","url":"v","body":{"kind":99},)"
        R"("auth":{"kind":"nonsense"},"options":{"proxy":-1}}})"
        "\n";
    fs::create_directories(storage::historyFile(dir).parent_path());
    {
        std::ofstream out(storage::historyFile(dir), std::ios::binary);
        out << old;
    }
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_EQ(loaded.size(), 2U);
    EXPECT_EQ(loaded[0].request.body.kind, core::BodyKind::Multipart);
    EXPECT_EQ(loaded[0].request.auth.kind, core::AuthKind::ApiKey);
    EXPECT_EQ(loaded[0].request.auth.in, core::ApiKeyIn::Query);
    EXPECT_EQ(loaded[0].request.options.proxy, core::ProxyMode::Manual);
    EXPECT_EQ(loaded[1].request.body.kind, core::BodyKind::None);
    EXPECT_EQ(loaded[1].request.auth.kind, core::AuthKind::Inherit);
}

TEST_F(History, OAuth2ClientSecretEmptied) {
    core::HistoryEntry e = entry(0);
    core::Auth& a = e.request.auth;
    a.kind = core::AuthKind::OAuth2;
    a.oauth2.grant = core::OAuth2Grant::AuthorizationCode;
    a.oauth2.authUrl = "https://id.test/authorize";
    a.oauth2.tokenUrl = "https://id.test/token";
    a.oauth2.clientId = "app";
    a.oauth2.clientSecret = "typed-secret-xyz";
    a.oauth2.scope = "openid profile";
    a.oauth2.callbackUrl = "http://127.0.0.1:8765/callback";
    a.oauth2.clientAuth = core::OAuth2ClientAuth::Body;
    ASSERT_TRUE(storage::appendHistory(dir, e, {}, error));
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_EQ(loaded.size(), 1U);
    core::OAuth2Settings expected = a.oauth2;
    expected.clientSecret.clear();
    EXPECT_EQ(loaded[0].request.auth.kind, core::AuthKind::OAuth2);
    EXPECT_EQ(loaded[0].request.auth.oauth2, expected);
    EXPECT_EQ(slurp(storage::historyFile(dir)).find("typed-secret-xyz"), std::string::npos);

    // Like the other credentials, a secret made only of placeholders is kept as typed.
    a.oauth2.clientSecret = "{{client_secret}}";
    ASSERT_TRUE(storage::appendHistory(dir, e, {}, error));
    const auto again = storage::loadHistory(dir, error);
    ASSERT_EQ(again.size(), 2U);
    EXPECT_EQ(again[1].request.auth.oauth2.clientSecret, "{{client_secret}}");
}

TEST_F(History, BearerLineHasNoOAuth2Key) {
    auto bearer = entry(0);
    auto oauth = entry(1);
    oauth.request.auth = {};
    oauth.request.auth.kind = core::AuthKind::OAuth2;
    oauth.request.auth.oauth2.tokenUrl = "https://id.test/token";
    ASSERT_TRUE(storage::appendHistory(dir, bearer, {}, error)) << error;
    ASSERT_TRUE(storage::appendHistory(dir, oauth, {}, error)) << error;
    const auto text = slurp(storage::historyFile(dir));
    const auto firstEnd = text.find('\n');
    ASSERT_NE(firstEnd, std::string::npos);
    const auto first = text.substr(0, firstEnd);
    const auto second = text.substr(firstEnd + 1);
    EXPECT_EQ(first.find("\"oauth2\""), std::string::npos) << first;
    EXPECT_NE(second.find("\"oauth2\""), std::string::npos) << second;
    const auto loaded = storage::loadHistory(dir, error);
    ASSERT_EQ(loaded.size(), 2U);
    EXPECT_EQ(loaded[0].request.auth.oauth2, core::OAuth2Settings{});
    EXPECT_EQ(loaded[0].request, bearer.request);
    EXPECT_EQ(loaded[1].request.auth.oauth2.tokenUrl, "https://id.test/token");
}
