#include <fstream>
#include <gtest/gtest.h>
#include <mr/storage/app_data.h>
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
