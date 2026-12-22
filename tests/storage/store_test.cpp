#include <chrono>
#include <fstream>
#include <gtest/gtest.h>
#include <mr/storage/format.h>
#include <mr/storage/store.h>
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

void spit(const fs::path& p, const std::string& s) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out << s;
}

core::RequestItem makeRequest(std::string slug, std::string name) {
    core::RequestItem item;
    item.slug = std::move(slug);
    item.name = std::move(name);
    item.request.method = "GET";
    item.request.url = "https://example.com/" + item.slug;
    return item;
}

core::Collection sampleCollection() {
    core::Collection c;
    c.name = "Petstore";
    core::Folder pets;
    pets.slug = "pets";
    pets.name = "Pets";
    auto create = makeRequest("create-pet", "Create pet");
    create.request.method = "POST";
    create.preRequestScript = "console.log('pre');\r\nline2";
    auto list = makeRequest("list-pets", "List pets");
    list.testScript = "check(1);\n";
    pets.requests = {create, list};
    pets.order = {"list-pets", "create-pet"};
    c.root.folders.push_back(pets);
    c.root.requests.push_back(makeRequest("health", "Health"));
    c.root.order = {"pets", "health"};
    return c;
}

class Store : public ::testing::Test {
  protected:
    void SetUp() override {
        std::random_device rd;
        dir = fs::temp_directory_path() / ("mr-store-test-" + std::to_string(rd()));
        fs::create_directories(dir);
    }
    void TearDown() override {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::path dir;
};

} // namespace

TEST_F(Store, CreateThenLoadEmptyCollection) {
    const auto made = storage::createCollection(dir / "c", "Petstore");
    ASSERT_TRUE(made.ok) << made.error;
    const auto loaded = storage::loadCollection(dir / "c");
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_EQ(loaded.collection->name, "Petstore");
    EXPECT_TRUE(loaded.collection->root.folders.empty());
    EXPECT_TRUE(loaded.collection->root.requests.empty());
    EXPECT_EQ(slurp(dir / "c" / ".gitignore"), "*.local.yaml\n");
}

TEST_F(Store, CreateRefusesNonEmptyFolder) {
    spit(dir / "x.txt", "hi");
    const auto r = storage::createCollection(dir, "N");
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.error, "Folder is not empty: " + dir.generic_string());
    EXPECT_FALSE(fs::exists(dir / "collection.yaml"));
}

TEST_F(Store, SaveThenLoadRoundTripsTree) {
    const auto model = sampleCollection();
    const auto saved = storage::saveCollection(dir, model);
    ASSERT_TRUE(saved.ok) << saved.error;
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_EQ(*loaded.collection, model);
    EXPECT_TRUE(loaded.warnings.empty());
    EXPECT_EQ(slurp(dir / "pets" / "create-pet.pre.js"),
              model.root.folders[0].requests[0].preRequestScript);
}

TEST_F(Store, SaveWritesOnlyChangedFiles) {
    auto model = sampleCollection();
    ASSERT_TRUE(storage::saveCollection(dir, model).ok);
    const auto before = fs::last_write_time(dir / "health.request.yaml");
    const auto second = storage::saveCollection(dir, model);
    EXPECT_TRUE(second.ok);
    EXPECT_TRUE(second.written.empty());
    EXPECT_EQ(fs::last_write_time(dir / "health.request.yaml"), before);

    model.root.folders[0].requests[1].request.url = "https://changed";
    const auto third = storage::saveCollection(dir, model);
    ASSERT_EQ(third.written.size(), 1u);
    EXPECT_EQ(third.written[0], fs::path("pets/list-pets.request.yaml"));
}

TEST_F(Store, EmptyScriptRemovesScriptFile) {
    auto model = sampleCollection();
    ASSERT_TRUE(storage::saveCollection(dir, model).ok);
    ASSERT_TRUE(fs::exists(dir / "pets" / "create-pet.pre.js"));
    model.root.folders[0].requests[0].preRequestScript.clear();
    ASSERT_TRUE(storage::saveCollection(dir, model).ok);
    EXPECT_FALSE(fs::exists(dir / "pets" / "create-pet.pre.js"));
    EXPECT_TRUE(fs::exists(dir / "pets" / "list-pets.test.js"));
}

TEST_F(Store, LoadSkipsMalformedRequestAndWarns) {
    ASSERT_TRUE(storage::saveCollection(dir, sampleCollection()).ok);
    spit(dir / "pets" / "bad.request.yaml", "name: [oops\n");
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection) << loaded.error;
    const auto* pets = core::findFolder(*loaded.collection, {"pets"});
    ASSERT_NE(pets, nullptr);
    EXPECT_EQ(pets->requests.size(), 2u);
    EXPECT_EQ(core::findRequest(*loaded.collection, {"pets", "bad"}), nullptr);
    ASSERT_EQ(loaded.warnings.size(), 1u);
    EXPECT_EQ(loaded.warnings[0].rfind("Skipped pets/bad.request.yaml", 0), 0u)
        << loaded.warnings[0];
    ASSERT_EQ(loaded.unreadable.size(), 1u);
    EXPECT_EQ(loaded.unreadable[0], fs::path("pets/bad.request.yaml"));
}

TEST_F(Store, SaveNeverTouchesUnreadableFile) {
    ASSERT_TRUE(storage::saveCollection(dir, sampleCollection()).ok);
    const auto bad = dir / "pets" / "bad.request.yaml";
    spit(bad, "name: [oops\n");
    const auto before = fs::last_write_time(bad);
    auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    // The model gets a request with the same slug (e.g. user created one meanwhile).
    loaded.collection->root.folders[0].requests.push_back(makeRequest("bad", "Bad"));
    const auto r = storage::saveCollection(dir, *loaded.collection);
    EXPECT_TRUE(r.ok) << r.error;
    EXPECT_EQ(slurp(bad), "name: [oops\n");
    EXPECT_EQ(fs::last_write_time(bad), before);
}

TEST_F(Store, MalformedFolderYamlSkipsWholeFolderOnLoadAndSave) {
    auto model = sampleCollection();
    ASSERT_TRUE(storage::saveCollection(dir, model).ok);
    spit(dir / "pets" / "folder.yaml", "name: [oops\n");
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    EXPECT_EQ(core::findFolder(*loaded.collection, {"pets"}), nullptr);
    ASSERT_EQ(loaded.unreadable.size(), 1u);
    EXPECT_EQ(loaded.unreadable[0], fs::path("pets/folder.yaml"));
    model.root.folders[0].requests[0].request.url = "https://changed";
    ASSERT_TRUE(storage::saveCollection(dir, model).ok);
    EXPECT_EQ(slurp(dir / "pets" / "folder.yaml"), "name: [oops\n");
    EXPECT_EQ(core::findRequest(*storage::loadCollection(dir).collection, {"health"})->slug,
              "health");
    EXPECT_EQ(slurp(dir / "pets" / "create-pet.request.yaml").find("https://changed"),
              std::string::npos);
}

TEST_F(Store, SaveNeverDeletesUnknownFiles) {
    auto model = sampleCollection();
    ASSERT_TRUE(storage::saveCollection(dir, model).ok);
    spit(dir / "notes.txt", "keep me");
    spit(dir / "stray" / "a.txt", "keep me too");
    model.root.requests.clear();
    model.root.order = {"pets"};
    ASSERT_TRUE(storage::saveCollection(dir, model).ok);
    EXPECT_EQ(slurp(dir / "notes.txt"), "keep me");
    EXPECT_EQ(slurp(dir / "stray" / "a.txt"), "keep me too");
    EXPECT_TRUE(fs::exists(dir / "health.request.yaml"));
}

TEST_F(Store, RefusesNewerFormatVersion) {
    const std::string text = "version: 2\nname: Future\n";
    spit(dir / "collection.yaml", text);
    const auto loaded = storage::loadCollection(dir);
    EXPECT_FALSE(loaded.collection);
    EXPECT_EQ(loaded.error, "This collection was saved by a newer version of Millenium Requester");
    const auto saved = storage::saveCollection(dir, sampleCollection());
    EXPECT_FALSE(saved.ok);
    EXPECT_EQ(slurp(dir / "collection.yaml"), text);
    EXPECT_FALSE(fs::exists(dir / "health.request.yaml"));
}

TEST_F(Store, NotACollectionError) {
    const auto loaded = storage::loadCollection(dir);
    EXPECT_FALSE(loaded.collection);
    EXPECT_EQ(loaded.error.rfind("Not a collection:", 0), 0u);
}

TEST_F(Store, RemoveItemFilesDeletesRequestAndScripts) {
    ASSERT_TRUE(storage::saveCollection(dir, sampleCollection()).ok);
    spit(dir / "pets" / "create-pet.test.js", "x");
    const auto r = storage::removeItemFiles(dir, {"pets", "create-pet"}, false);
    EXPECT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(fs::exists(dir / "pets" / "create-pet.request.yaml"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "create-pet.pre.js"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "create-pet.test.js"));
    EXPECT_TRUE(fs::exists(dir / "pets" / "list-pets.request.yaml"));
}

TEST_F(Store, RemoveFolderDeletesDirectoryWithFolderYaml) {
    ASSERT_TRUE(storage::saveCollection(dir, sampleCollection()).ok);
    EXPECT_TRUE(storage::removeItemFiles(dir, {"pets"}, true).ok);
    EXPECT_FALSE(fs::exists(dir / "pets"));
}

TEST_F(Store, RemoveFolderRequiresFolderYaml) {
    spit(dir / "plain" / "a.txt", "x");
    const auto r = storage::removeItemFiles(dir, {"plain"}, true);
    EXPECT_FALSE(r.ok);
    EXPECT_FALSE(r.error.empty());
    EXPECT_TRUE(fs::exists(dir / "plain" / "a.txt"));
}

TEST_F(Store, WritesAtomicallyLeavingNoTempFiles) {
    auto model = sampleCollection();
    for (int i = 0; i < 20; ++i) {
        model.root.folders[0].requests[0].request.url = "https://example.com/" + std::to_string(i);
        ASSERT_TRUE(storage::saveCollection(dir, model).ok);
    }
    for (const auto& e : fs::recursive_directory_iterator(dir)) {
        EXPECT_EQ(e.path().filename().string().find(".tmp-"), std::string::npos) << e.path();
    }
    std::string error;
    EXPECT_FALSE(storage::writeFileAtomically(dir / "no-such-dir" / "f", "x", error));
    EXPECT_FALSE(error.empty());
}

class StoreTiming : public Store {
  protected:
    void SetUp() override {
        Store::SetUp();
        core::Collection c;
        c.name = "Big";
        for (int f = 0; f < 10; ++f) {
            core::Folder folder;
            folder.slug = "folder-" + std::to_string(f);
            folder.name = folder.slug;
            for (int r = 0; r < 100; ++r) {
                const auto slug = "request-" + std::to_string(1000 + r);
                folder.requests.push_back(makeRequest(slug, "Request " + std::to_string(r)));
            }
            c.root.folders.push_back(std::move(folder));
        }
        ASSERT_TRUE(storage::saveCollection(dir, c).ok);
    }
};

TEST_F(StoreTiming, LoadsThousandRequestsQuickly) {
    const auto start = std::chrono::steady_clock::now();
    const auto loaded = storage::loadCollection(dir);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count();
    ASSERT_TRUE(loaded.collection) << loaded.error;
#ifdef NDEBUG
    constexpr long long kLimit = 300;
#else
    constexpr long long kLimit = 1500;
#endif
    EXPECT_LT(ms, kLimit);
    std::size_t total = 0;
    for (const auto& f : loaded.collection->root.folders) {
        total += f.requests.size();
    }
    EXPECT_EQ(total, 1000u);
}
