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
