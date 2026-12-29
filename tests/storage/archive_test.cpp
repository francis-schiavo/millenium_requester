#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <map>
#include <miniz.h>
#include <mr/core/collection.h>
#include <mr/core/environment.h>
#include <mr/core/model.h>
#include <mr/storage/archive.h>
#include <mr/storage/redact.h>
#include <mr/storage/store.h>
#include <optional>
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

/// `text` as a path, read as UTF-8.
fs::path u8path(const std::string& text) { return {std::u8string(text.begin(), text.end())}; }

/// Writes each zip entry under `dir` (names are UTF-8).
void extract(const std::map<std::string, std::string>& entries, const fs::path& dir) {
    for (const auto& [name, bytes] : entries) {
        if (name.ends_with('/')) {
            fs::create_directories(dir / u8path(name));
        } else {
            spit(dir / u8path(name), bytes);
        }
    }
}

/// True when `text` is well-formed UTF-8.
bool validUtf8(const std::string& text) {
    std::size_t i = 0;
    while (i < text.size()) {
        const auto c = static_cast<unsigned char>(text[i]);
        const std::size_t n = c < 0x80           ? 1
                              : (c >> 5) == 0x6  ? 2
                              : (c >> 4) == 0xE  ? 3
                              : (c >> 3) == 0x1E ? 4
                                                 : 0;
        if (n == 0 || i + n > text.size()) {
            return false;
        }
        for (std::size_t k = 1; k < n; ++k) {
            if ((static_cast<unsigned char>(text[i + k]) >> 6) != 0x2) {
                return false;
            }
        }
        i += n;
    }
    return true;
}

core::Collection pets() {
    core::Collection c;
    c.name = "Pets API";
    c.auth.kind = core::AuthKind::Bearer;
    c.auth.token = "top";
    c.variables = {core::Variable{.name = "api_token", .value = "v", .secret = true},
                   core::Variable{.name = "base_url", .value = "https://x"}};
    core::Environment dev;
    dev.slug = "dev";
    dev.name = "dev";
    c.environments.push_back(dev);
    core::RequestItem list;
    list.slug = "list";
    list.name = "list";
    list.request.url = "{{base_url}}/pets";
    list.request.auth.kind = core::AuthKind::Bearer;
    list.request.auth.token = "{{api_token}}";
    list.request.headers = {{"Authorization", "abc", true}};
    list.testScript = "test('ok')";
    core::Folder folder;
    folder.slug = "pets";
    folder.name = "pets";
    folder.auth.kind = core::AuthKind::Basic;
    folder.auth.username = "bob";
    folder.auth.password = "pw";
    folder.requests.push_back(list);
    folder.order = {"list"};
    c.root.folders.push_back(folder);
    c.root.order = {"pets"};
    return c;
}

/// How many `mr-zip-*` entries the system temp folder holds.
int tempFolders() {
    int n = 0;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(fs::temp_directory_path(), ec)) {
        n += e.path().filename().string().starts_with("mr-zip-") ? 1 : 0;
    }
    return n;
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

TEST_F(Archive, ExportZipLeavesCredentialsOut) {
    std::string error;
    ASSERT_TRUE(storage::exportCollectionZip(pets(), {}, root_ / "p.zip", error)) << error;
    const auto entries = readZip(root_ / "p.zip");
    for (const char* name :
         {"pets-api/collection.yaml", "pets-api/.gitignore", "pets-api/pets/folder.yaml",
          "pets-api/pets/list.request.yaml", "pets-api/pets/list.test.js"}) {
        EXPECT_TRUE(entries.contains(name)) << name;
    }
    for (const auto& [name, bytes] : entries) {
        EXPECT_TRUE(name.starts_with("pets-api/")) << name;
        EXPECT_FALSE(name.ends_with(".local.yaml")) << name;
        EXPECT_EQ(bytes.find("top"), std::string::npos) << name;
        EXPECT_EQ(bytes.find("pw"), std::string::npos) << name;
        EXPECT_EQ(bytes.find("abc"), std::string::npos) << name;
        EXPECT_EQ(bytes.find("value: v"), std::string::npos) << name;
    }
    EXPECT_NE(entries.at("pets-api/pets/list.request.yaml").find("{{api_token}}"),
              std::string::npos);
    EXPECT_NE(entries.at("pets-api/pets/folder.yaml").find("bob"), std::string::npos);
    EXPECT_EQ(entries.at("pets-api/pets/list.test.js"), "test('ok')");
}

TEST_F(Archive, ExportZipRoundTrips) {
    std::string error;
    ASSERT_TRUE(storage::exportCollectionZip(pets(), {}, root_ / "p.zip", error)) << error;
    extract(readZip(root_ / "p.zip"), root_ / "out");
    const storage::LoadResult loaded = storage::loadCollection(root_ / "out" / "pets-api");
    ASSERT_TRUE(loaded.collection) << loaded.error;
    core::Collection want = pets();
    storage::redactCollectionCredentials(want);
    want.variables[0].value.clear();
    EXPECT_EQ(*loaded.collection, want);
}

TEST_F(Archive, ExportZipOfFolder) {
    std::string error;
    ASSERT_TRUE(storage::exportCollectionZip(pets(), {"pets"}, root_ / "f.zip", error)) << error;
    const auto entries = readZip(root_ / "f.zip");
    for (const auto& [name, bytes] : entries) {
        EXPECT_TRUE(name.starts_with("pets/")) << name;
    }
    extract(entries, root_ / "out");
    const storage::LoadResult loaded = storage::loadCollection(root_ / "out" / "pets");
    ASSERT_TRUE(loaded.collection) << loaded.error;
    const core::Collection& c = *loaded.collection;
    EXPECT_EQ(c.name, "pets");
    ASSERT_EQ(c.root.folders.size(), 1U);
    EXPECT_EQ(c.root.folders[0].slug, "pets");
    ASSERT_EQ(c.root.folders[0].requests.size(), 1U);
    EXPECT_EQ(c.root.folders[0].requests[0].slug, "list");
    EXPECT_EQ(c.variables.size(), 2U);
    ASSERT_EQ(c.environments.size(), 1U);
    EXPECT_EQ(c.environments[0].slug, "dev");
    EXPECT_EQ(c.auth.token, "");
}

TEST_F(Archive, ExportZipMissingFolderFails) {
    std::string error;
    EXPECT_FALSE(storage::exportCollectionZip(pets(), {"gone"}, root_ / "g.zip", error));
    EXPECT_EQ(error, "The folder no longer exists");
    EXPECT_FALSE(fs::exists(root_ / "g.zip"));
}

TEST_F(Archive, ExportZipKeepsUnicodeNames) {
    core::Collection c;
    c.name = "Café ☕";
    core::RequestItem r;
    r.name = "Tést";
    r.slug = core::slugify(r.name);
    c.root.requests.push_back(r);
    c.root.order = {r.slug};
    std::string error;
    ASSERT_TRUE(storage::exportCollectionZip(c, {}, root_ / "u.zip", error)) << error;
    const auto entries = readZip(root_ / "u.zip");
    for (const auto& [name, bytes] : entries) {
        EXPECT_TRUE(validUtf8(name)) << name;
    }
    extract(entries, root_ / "out");
    const storage::LoadResult loaded =
        storage::loadCollection(root_ / "out" / u8path(storage::zipSlug(c, {})));
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_EQ(loaded.collection->name, "Café ☕");
    ASSERT_EQ(loaded.collection->root.requests.size(), 1U);
    EXPECT_EQ(loaded.collection->root.requests[0].name, "Tést");
}

TEST_F(Archive, ExportZipLeavesNoTempFolder) {
    // A temp folder of this test alone: other tests and programs use the system one.
    const fs::path temp = root_ / "tmp";
    fs::create_directories(temp);
    // Put back afterwards: later tests in this process use the system temp folder.
    struct Restore {
#ifdef _WIN32
        const wchar_t* key = L"TMP";
        std::optional<std::wstring> old;
        Restore() {
            wchar_t* v = nullptr;
            std::size_t length = 0;
            if (_wdupenv_s(&v, &length, key) == 0 && v != nullptr) {
                old = v;
            }
            std::free(v);
        }
        ~Restore() { _wputenv_s(key, old ? old->c_str() : L""); }
#else
        const char* key = "TMPDIR";
        std::optional<std::string> old;
        Restore() {
            if (const char* v = std::getenv(key)) {
                old = v;
            }
        }
        ~Restore() {
            if (old) {
                setenv(key, old->c_str(), 1);
            } else {
                unsetenv(key);
            }
        }
#endif
        Restore(const Restore&) = delete;
        Restore& operator=(const Restore&) = delete;
        Restore(Restore&&) = delete;
        Restore& operator=(Restore&&) = delete;
    } restore;
#ifdef _WIN32
    _wputenv_s(L"TMP", temp.wstring().c_str());
#else
    setenv("TMPDIR", temp.c_str(), 1);
#endif
    // Windows adds a trailing separator.
    ASSERT_TRUE(fs::equivalent(fs::temp_directory_path(), temp)) << fs::temp_directory_path();
    const int before = tempFolders();
    std::string error;
    EXPECT_TRUE(storage::exportCollectionZip(pets(), {}, root_ / "ok.zip", error)) << error;
    EXPECT_FALSE(storage::exportCollectionZip(pets(), {}, root_ / "missing" / "x.zip", error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(tempFolders(), before);
}

TEST_F(Archive, ExportZipNamesCarryUnicodePathField) {
    core::Collection c;
    c.name = "C";
    core::Folder f;
    f.slug = "dossier-\u00e9";
    f.name = "dossier \u00e9";
    core::RequestItem r;
    r.slug = "t\u00e9st";
    r.name = "t\u00e9st";
    f.requests.push_back(r);
    f.order = {r.slug};
    c.root.folders.push_back(f);
    c.root.order = {f.slug};
    std::string error;
    ASSERT_TRUE(storage::exportCollectionZip(c, {f.slug}, root_ / "u.zip", error)) << error;
    const auto entries = readZip(root_ / "u.zip");
    const std::string name = "dossier-\u00e9/dossier-\u00e9/t\u00e9st.request.yaml";
    ASSERT_TRUE(entries.contains(name));
    // Info-ZIP Unicode Path field (0x7075): size, version 1, CRC-32 of the name, the name.
    const auto crc = static_cast<std::uint32_t>(
        mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(name.data()), name.size()));
    std::string field = "\x75\x70";
    const auto size = static_cast<std::uint16_t>(5 + name.size());
    field.push_back(static_cast<char>(size & 0xFF));
    field.push_back(static_cast<char>(size >> 8));
    field.push_back('\x01');
    for (int i = 0; i < 4; ++i) {
        field.push_back(static_cast<char>((crc >> (8 * i)) & 0xFF));
    }
    field += name;
    const std::string bytes = slurp(root_ / "u.zip");
    const auto first = bytes.find(field);
    ASSERT_NE(first, std::string::npos) << "no Unicode Path field";
    EXPECT_NE(bytes.find(field, first + 1), std::string::npos) << "only in one header";
    // ASCII names need none.
    EXPECT_EQ(bytes.find(std::string("\x75\x70\x0E\x00\x01", 5)), std::string::npos);
}
