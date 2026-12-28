#include <cstddef>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <map>
#include <miniz.h>
#include <mr/storage/archive.h>
#include <random>
#include <sstream>
#include <string>
#include <system_error>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace mr;

namespace {

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void spit(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

/// Every entry of the zip at `file`: name → bytes (directories map to "").
std::map<std::string, std::string> readZip(const fs::path& file) {
    std::map<std::string, std::string> out;
    const std::string bytes = slurp(file);
    mz_zip_archive zip{};
    if (mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0) == 0) {
        ADD_FAILURE() << "not a zip: " << file;
        return out;
    }
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat st{};
        mz_zip_reader_file_stat(&zip, i, &st);
        std::string data;
        if (mz_zip_reader_is_file_a_directory(&zip, i) == 0) {
            std::size_t size = 0;
            void* p = mz_zip_reader_extract_to_heap(&zip, i, &size, 0);
            data.assign(static_cast<const char*>(p), size);
            mz_free(p);
        }
        out[st.m_filename] = data;
    }
    mz_zip_reader_end(&zip);
    return out;
}

class Archive : public ::testing::Test {
  protected:
    void SetUp() override {
        root_ = fs::temp_directory_path() /
                ("mr-archive-test-" + std::to_string(std::random_device{}()));
        fs::create_directories(root_);
    }
    void TearDown() override {
        std::error_code ec;
        fs::permissions(root_ / "ro", fs::perms::owner_all, ec);
        fs::remove_all(root_, ec);
    }
    fs::path root_;
};

} // namespace

TEST_F(Archive, WriteZipHoldsTreeUnderTopFolder) {
    const fs::path src = root_ / "src";
    spit(src / "a.yaml", "x: 1\n");
    spit(src / "sub" / "b.js", "//b");
    fs::create_directories(src / "env");
    std::string error;
    ASSERT_TRUE(storage::writeZip(src, root_ / "out.zip", "top", error)) << error;
    const auto entries = readZip(root_ / "out.zip");
    const std::map<std::string, std::string> want{
        {"top/a.yaml", "x: 1\n"}, {"top/env/", ""}, {"top/sub/", ""}, {"top/sub/b.js", "//b"}};
    EXPECT_EQ(entries, want);
}

TEST_F(Archive, WriteZipReplacesExistingFile) {
    spit(root_ / "one" / "first.txt", "1");
    spit(root_ / "two" / "second.txt", "2");
    std::string error;
    ASSERT_TRUE(storage::writeZip(root_ / "one", root_ / "out.zip", "c", error)) << error;
    ASSERT_TRUE(storage::writeZip(root_ / "two", root_ / "out.zip", "c", error)) << error;
    const std::map<std::string, std::string> want{{"c/second.txt", "2"}};
    EXPECT_EQ(readZip(root_ / "out.zip"), want);
}

#ifndef _WIN32
TEST_F(Archive, WriteZipFailureKeepsOldFile) {
    if (geteuid() == 0) {
        GTEST_SKIP() << "root ignores permissions";
    }
    spit(root_ / "src" / "a.txt", "a");
    spit(root_ / "ro" / "out.zip", "old");
    fs::permissions(root_ / "ro", fs::perms::owner_read | fs::perms::owner_exec);
    std::string error;
    EXPECT_FALSE(storage::writeZip(root_ / "src", root_ / "ro" / "out.zip", "c", error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(slurp(root_ / "ro" / "out.zip"), "old");
}
#endif
