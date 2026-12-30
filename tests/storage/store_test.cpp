#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <iterator>
#include <map>
#include <mr/storage/format.h>
#include <mr/storage/store.h>
#include <random>
#include <sstream>
#include <system_error>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "store_internal.h"

namespace fs = std::filesystem;
using namespace mr;

namespace {

/// True when the environment variable `name` is set (portable: no std::getenv on MSVC). Used only
/// in optimized builds (NDEBUG).
[[maybe_unused]] bool envIsSet(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t length = 0;
    const bool set = _dupenv_s(&value, &length, name) == 0 && value != nullptr;
    std::free(value);
    return set;
#else
    return ::getenv(name) != nullptr;
#endif
}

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

#ifdef __linux__
/// Runs `command` through the shell with its output dropped; true when it exits with 0.
bool quietly(const std::string& command) {
    return std::system((command + " >/dev/null 2>&1").c_str()) == 0;
}

/// A case-insensitive directory under `base` on Linux, when one can be made without asking
/// anybody: a casefold directory (`chattr +F`, ext4 or tmpfs built with casefolding), a ciopfs
/// (FUSE) mount, or a vfat loop mount (root only). `path()` is empty when none is available.
class CaseInsensitiveDir {
  public:
    explicit CaseInsensitiveDir(const fs::path& base) {
        fs::create_directories(base);
        const fs::path folded = base / "casefold";
        fs::create_directories(folded);
        if (quietly("chattr +F '" + folded.string() + "'") && caseInsensitive(folded)) {
            use(folded, "a casefold directory", {});
            return;
        }
        if (quietly("command -v ciopfs") && quietly("command -v fusermount")) {
            const fs::path backing = base / "ciopfs-backing";
            const fs::path mount = base / "ciopfs";
            fs::create_directories(backing);
            fs::create_directories(mount);
            if (quietly("ciopfs '" + backing.string() + "' '" + mount.string() + "'")) {
                use(mount, "a ciopfs mount", "fusermount -u '" + mount.string() + "'");
                if (caseInsensitive(mount)) {
                    return;
                }
                release();
            }
        }
        if (::geteuid() == 0 && quietly("command -v mkfs.vfat")) {
            const fs::path image = base / "vfat.img";
            const fs::path mount = base / "vfat";
            fs::create_directories(mount);
            if (quietly("truncate -s 16M '" + image.string() + "'") &&
                quietly("mkfs.vfat '" + image.string() + "'") &&
                quietly("mount -o loop '" + image.string() + "' '" + mount.string() + "'")) {
                use(mount, "a vfat loop mount", "umount '" + mount.string() + "'");
                if (caseInsensitive(mount)) {
                    return;
                }
                release();
            }
        }
    }

    CaseInsensitiveDir(const CaseInsensitiveDir&) = delete;
    CaseInsensitiveDir& operator=(const CaseInsensitiveDir&) = delete;

    /// Unmounts what was mounted.
    ~CaseInsensitiveDir() { release(); }

    /// The case-insensitive directory, or empty.
    [[nodiscard]] const fs::path& path() const { return path_; }

    /// What `path()` is, for the test log.
    [[nodiscard]] const std::string& how() const { return how_; }

  private:
    void use(const fs::path& path, std::string how, std::string unmount) {
        path_ = path;
        how_ = std::move(how);
        unmount_ = std::move(unmount);
    }

    void release() {
        if (!unmount_.empty()) {
            quietly(unmount_);
        }
        path_.clear();
        how_.clear();
        unmount_.clear();
    }

    /// Whether a file made as "Probe.txt" in `dir` is found as "probe.txt".
    static bool caseInsensitive(const fs::path& dir) {
        spit(dir / "Probe.txt", "x");
        std::error_code ec;
        const bool folded = fs::exists(dir / "probe.txt", ec);
        fs::remove(dir / "Probe.txt", ec);
        return folded;
    }

    fs::path path_;
    std::string how_;
    std::string unmount_;
};
#endif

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
    /// Creates the collection (if `dir` has no collection.yaml yet) and saves `c` into it.
    storage::SaveResult save(const core::Collection& c) {
        if (!fs::exists(dir / "collection.yaml")) {
            const auto made = storage::createCollection(dir, "x");
            EXPECT_TRUE(made.ok) << made.error;
        }
        return storage::saveCollection(dir, c);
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
    const auto saved = save(model);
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
    ASSERT_TRUE(save(model).ok);
    const auto before = fs::last_write_time(dir / "health.request.yaml");
    const auto second = save(model);
    EXPECT_TRUE(second.ok);
    EXPECT_TRUE(second.written.empty());
    EXPECT_EQ(fs::last_write_time(dir / "health.request.yaml"), before);

    model.root.folders[0].requests[1].request.url = "https://changed";
    const auto third = save(model);
    ASSERT_EQ(third.written.size(), 1u);
    EXPECT_EQ(third.written[0], fs::path("pets/list-pets.request.yaml"));
}

TEST_F(Store, SaveKeepsHandFormattingOfUnchangedFiles) {
    const auto model = sampleCollection();
    ASSERT_TRUE(save(model).ok);
    const std::string collectionText = "# my collection\nname: Petstore   # display\n"
                                       "order: [pets, health]\nversion: 1\n";
    const std::string folderText = "order:\n- list-pets   # first\n- create-pet\nname: 'Pets'\n";
    const std::string requestText = "# notes\nurl: 'https://example.com/health'\n"
                                    "name: Health\nmethod: GET\nextra: ignored\n";
    spit(dir / "collection.yaml", collectionText);
    spit(dir / "pets" / "folder.yaml", folderText);
    spit(dir / "health.request.yaml", requestText);
    const auto again = save(model);
    ASSERT_TRUE(again.ok) << again.error;
    EXPECT_TRUE(again.written.empty());
    EXPECT_EQ(slurp(dir / "collection.yaml"), collectionText);
    EXPECT_EQ(slurp(dir / "pets" / "folder.yaml"), folderText);
    EXPECT_EQ(slurp(dir / "health.request.yaml"), requestText);

    auto changed = model;
    changed.root.requests[0].request.url = "https://changed";
    const auto third = save(changed);
    ASSERT_EQ(third.written.size(), 1u);
    EXPECT_EQ(third.written[0], fs::path("health.request.yaml"));
    EXPECT_EQ(slurp(dir / "health.request.yaml"),
              storage::writeRequestYaml(changed.root.requests[0]));
}

TEST_F(Store, EmptyScriptRemovesScriptFile) {
    auto model = sampleCollection();
    ASSERT_TRUE(save(model).ok);
    ASSERT_TRUE(fs::exists(dir / "pets" / "create-pet.pre.js"));
    model.root.folders[0].requests[0].preRequestScript.clear();
    ASSERT_TRUE(save(model).ok);
    EXPECT_FALSE(fs::exists(dir / "pets" / "create-pet.pre.js"));
    EXPECT_TRUE(fs::exists(dir / "pets" / "list-pets.test.js"));
}

TEST_F(Store, LoadSkipsMalformedRequestAndWarns) {
    ASSERT_TRUE(save(sampleCollection()).ok);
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
    ASSERT_TRUE(save(sampleCollection()).ok);
    const auto bad = dir / "pets" / "bad.request.yaml";
    spit(bad, "name: [oops\n");
    const auto before = fs::last_write_time(bad);
    auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    const auto clean = save(*loaded.collection);
    EXPECT_TRUE(clean.ok) << clean.error;
    EXPECT_TRUE(clean.skipped.empty());
    // The model gets a request with the same slug (e.g. user created one meanwhile).
    loaded.collection->root.folders[0].requests.push_back(makeRequest("bad", "Bad"));
    const auto r = save(*loaded.collection);
    EXPECT_FALSE(r.ok);
    ASSERT_EQ(r.skipped.size(), 1u);
    EXPECT_EQ(r.skipped[0], fs::path("pets/bad.request.yaml"));
    EXPECT_EQ(slurp(bad), "name: [oops\n");
    EXPECT_EQ(fs::last_write_time(bad), before);
}

TEST_F(Store, MalformedFolderYamlSkipsWholeFolderOnLoadAndSave) {
    auto model = sampleCollection();
    ASSERT_TRUE(save(model).ok);
    spit(dir / "pets" / "folder.yaml", "name: [oops\n");
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    EXPECT_EQ(core::findFolder(*loaded.collection, {"pets"}), nullptr);
    ASSERT_EQ(loaded.unreadable.size(), 1u);
    EXPECT_EQ(loaded.unreadable[0], fs::path("pets/folder.yaml"));
    model.root.folders[0].requests[0].request.url = "https://changed";
    const auto r = save(model);
    EXPECT_FALSE(r.ok);
    ASSERT_EQ(r.skipped.size(), 1u);
    EXPECT_EQ(r.skipped[0], fs::path("pets/folder.yaml"));
    EXPECT_EQ(slurp(dir / "pets" / "folder.yaml"), "name: [oops\n");
    EXPECT_EQ(core::findRequest(*storage::loadCollection(dir).collection, {"health"})->slug,
              "health");
    EXPECT_EQ(slurp(dir / "pets" / "create-pet.request.yaml").find("https://changed"),
              std::string::npos);
}

TEST_F(Store, SaveNeverDeletesUnknownFiles) {
    auto model = sampleCollection();
    ASSERT_TRUE(save(model).ok);
    spit(dir / "notes.txt", "keep me");
    spit(dir / "stray" / "a.txt", "keep me too");
    model.root.requests.clear();
    model.root.order = {"pets"};
    ASSERT_TRUE(save(model).ok);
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
    ASSERT_TRUE(save(sampleCollection()).ok);
    spit(dir / "pets" / "create-pet.test.js", "x");
    const auto r = storage::removeItemFiles(dir, {"pets", "create-pet"}, false);
    EXPECT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(fs::exists(dir / "pets" / "create-pet.request.yaml"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "create-pet.pre.js"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "create-pet.test.js"));
    EXPECT_TRUE(fs::exists(dir / "pets" / "list-pets.request.yaml"));
}

TEST_F(Store, RemoveFolderDeletesDirectoryWithFolderYaml) {
    ASSERT_TRUE(save(sampleCollection()).ok);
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
        ASSERT_TRUE(save(model).ok);
    }
    for (const auto& e : fs::recursive_directory_iterator(dir)) {
        EXPECT_EQ(e.path().filename().string().find(".tmp-"), std::string::npos) << e.path();
    }
    std::string error;
    EXPECT_FALSE(storage::writeFileAtomically(dir / "no-such-dir" / "f", "x", error));
    EXPECT_FALSE(error.empty());
}

TEST_F(Store, NewItemCollidingWithUnreadableFileIsReported) {
    ASSERT_TRUE(storage::createCollection(dir, "C").ok);
    spit(dir / "bad.request.yaml", "name: [oops\n");
    core::Collection c;
    c.name = "C";
    c.root.requests.push_back(makeRequest("bad", "Bad"));
    c.root.requests.push_back(makeRequest("good", "Good"));
    const auto r = storage::saveCollection(dir, c);
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.error, "Not saved: bad.request.yaml could not be read on disk");
    ASSERT_EQ(r.skipped.size(), 1u);
    EXPECT_EQ(r.skipped[0], fs::path("bad.request.yaml"));
    EXPECT_EQ(slurp(dir / "bad.request.yaml"), "name: [oops\n");
    EXPECT_TRUE(fs::exists(dir / "good.request.yaml"));
}

TEST_F(Store, UnreadableScriptIsNeverDeleted) {
#ifdef _WIN32
    GTEST_SKIP() << "permissions";
#else
    if (geteuid() == 0) {
        GTEST_SKIP() << "root ignores file permissions";
    }
    auto model = sampleCollection();
    ASSERT_TRUE(save(model).ok);
    const auto script = dir / "pets" / "create-pet.pre.js";
    fs::permissions(script, fs::perms::none);
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    EXPECT_EQ(core::findRequest(*loaded.collection, {"pets", "create-pet"}), nullptr);
    ASSERT_EQ(loaded.warnings.size(), 1u);
    EXPECT_EQ(loaded.warnings[0], "Skipped pets/create-pet.request.yaml: could not read "
                                  "pets/create-pet.pre.js; the request is not loaded and its "
                                  "files are kept");
    ASSERT_EQ(loaded.unreadable.size(), 1u);
    EXPECT_EQ(loaded.unreadable[0], fs::path("pets/create-pet.request.yaml"));

    model.root.folders[0].requests[0].preRequestScript.clear();
    const auto r = save(model);
    EXPECT_FALSE(r.ok);
    EXPECT_TRUE(fs::exists(script));
    ASSERT_FALSE(r.skipped.empty());
    EXPECT_EQ(r.error, "Not saved: pets/create-pet.pre.js could not be read on disk");
    fs::permissions(script, fs::perms::owner_read | fs::perms::owner_write);
    EXPECT_EQ(slurp(script), "console.log('pre');\r\nline2");
#endif
}

TEST_F(Store, NewItemCollidingWithRequestWithUnreadableScriptIsNotWritten) {
#ifdef _WIN32
    GTEST_SKIP() << "permissions";
#else
    if (geteuid() == 0) {
        GTEST_SKIP() << "root ignores file permissions";
    }
    auto model = sampleCollection();
    ASSERT_TRUE(save(model).ok);
    const auto script = dir / "pets" / "create-pet.pre.js";
    const auto file = dir / "pets" / "create-pet.request.yaml";
    const auto original = slurp(file);
    fs::permissions(script, fs::perms::none);
    auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    auto added = makeRequest("create-pet", "Create pet");
    added.request.url = "http://NEW";
    loaded.collection->root.folders[0].requests.push_back(added);
    const auto r = storage::saveCollection(dir, *loaded.collection);
    fs::permissions(script, fs::perms::owner_read | fs::perms::owner_write);
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(slurp(file), original);
    EXPECT_NE(std::ranges::find(r.skipped, fs::path("pets/create-pet.pre.js")), r.skipped.end());
    EXPECT_EQ(r.error, "Not saved: pets/create-pet.pre.js could not be read on disk");
#endif
}

TEST_F(Store, RemoveRefusesPathThroughSymlink) {
#ifdef _WIN32
    GTEST_SKIP() << "symlinks need privileges";
#else
    ASSERT_TRUE(save(sampleCollection()).ok);
    spit(dir / "outside" / "inner" / "folder.yaml", "name: In\n");
    std::error_code ec;
    fs::create_directory_symlink(dir / "outside", dir / "g", ec);
    ASSERT_FALSE(ec);
    const auto r = storage::removeItemFiles(dir, {"g", "inner"}, true);
    EXPECT_FALSE(r.ok);
    EXPECT_TRUE(fs::exists(dir / "outside" / "inner" / "folder.yaml"));
    EXPECT_FALSE(storage::removeItemFiles(dir, {"g", "x"}, false).ok);
#endif
}

TEST_F(Store, ScriptPathThatIsADirectorySkipsRequest) {
    ASSERT_TRUE(save(sampleCollection()).ok);
    fs::create_directory(dir / "pets" / "list-pets.pre.js");
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    EXPECT_EQ(core::findRequest(*loaded.collection, {"pets", "list-pets"}), nullptr);
    ASSERT_EQ(loaded.warnings.size(), 1u);
    EXPECT_EQ(loaded.warnings[0], "Skipped pets/list-pets.request.yaml: could not read "
                                  "pets/list-pets.pre.js; the request is not loaded and its "
                                  "files are kept");
}

TEST_F(Store, UnreadableRequestScriptMessage) {
    ASSERT_TRUE(save(sampleCollection()).ok);
    fs::create_directory(dir / "pets" / "create-pet.test.js");
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    ASSERT_EQ(loaded.warnings.size(), 1u);
    EXPECT_EQ(loaded.warnings[0], "Skipped pets/create-pet.request.yaml: could not read "
                                  "pets/create-pet.test.js; the request is not loaded and its "
                                  "files are kept");
}

TEST_F(Store, UnreadableFolderScriptMessage) {
    ASSERT_TRUE(save(sampleCollection()).ok);
    fs::create_directory(dir / "pets" / "_folder.pre.js");
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    ASSERT_EQ(loaded.warnings.size(), 1u);
    EXPECT_EQ(loaded.warnings[0], "Skipped pets/_folder.pre.js: could not read it; the folder "
                                  "loads without it and the file is kept");
}

TEST_F(Store, NonAsciiNamesAreHandled) {
    const auto root = dir / fs::path(u8"colección-日本");
    const auto made = storage::createCollection(root, "Çollection");
    ASSERT_TRUE(made.ok) << made.error;
    spit(root / fs::path(u8"notes-日本.txt"), "keep");
    spit(root / fs::path(u8"日本") / "folder.yaml", "name: Café\n");
    auto loaded = storage::loadCollection(root);
    ASSERT_TRUE(loaded.collection) << loaded.error;
    ASSERT_EQ(loaded.collection->root.folders.size(), 1u);
    EXPECT_EQ(loaded.collection->root.folders[0].name, "Café");
    loaded.collection->root.folders[0].requests.push_back(makeRequest("r", "R"));
    const auto saved = storage::saveCollection(root, *loaded.collection);
    EXPECT_TRUE(saved.ok) << saved.error;
    EXPECT_EQ(slurp(root / fs::path(u8"notes-日本.txt")), "keep");
    const auto again = storage::loadCollection(root);
    ASSERT_TRUE(again.collection);
    EXPECT_EQ(*again.collection, *loaded.collection);
    EXPECT_TRUE(storage::removeItemFiles(root, {"r"}, false).ok);
    EXPECT_TRUE(storage::removeItemFiles(root, {"\xE6\x97\xA5\xE6\x9C\xAC"}, true).ok);
    EXPECT_FALSE(fs::exists(root / fs::path(u8"日本")));
}

TEST_F(Store, CaseClashIsRefused) {
    auto model = sampleCollection();
    model.root.folders[0].requests = {makeRequest("a", "A"), makeRequest("A", "A again")};
    const auto r = save(model);
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.error.rfind("Name clash in pets: ", 0), 0u) << r.error;
    EXPECT_FALSE(fs::exists(dir / "pets" / "a.request.yaml"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "A.request.yaml"));
}

TEST_F(Store, RemoveFolderKeepsUserFiles) {
    ASSERT_TRUE(save(sampleCollection()).ok);
    spit(dir / "pets" / "notes.txt", "n");
    spit(dir / "pets" / "x.local.yaml", "l");
    spit(dir / "pets" / "plain" / "a.txt", "p");
    spit(dir / "pets" / "sub" / "folder.yaml", "name: Sub\n");
    spit(dir / "pets" / "sub" / "r.request.yaml", "name: R\n");
    const auto r = storage::removeItemFiles(dir, {"pets"}, true);
    EXPECT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(fs::exists(dir / "pets" / "notes.txt"));
    EXPECT_TRUE(fs::exists(dir / "pets" / "x.local.yaml"));
    EXPECT_TRUE(fs::exists(dir / "pets" / "plain" / "a.txt"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "folder.yaml"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "create-pet.request.yaml"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "sub"));
    std::vector<fs::path> skipped = r.skipped;
    std::ranges::sort(skipped);
    EXPECT_EQ(skipped,
              (std::vector<fs::path>{"pets/notes.txt", "pets/plain", "pets/x.local.yaml"}));
}

TEST_F(Store, SaveRefusesMissingCollectionDir) {
    const auto gone = dir / "gone";
    const auto r = storage::saveCollection(gone, sampleCollection());
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.error, "Collection folder " + gone.generic_string() + " is no longer available");
    EXPECT_FALSE(fs::exists(gone));
    fs::create_directories(gone);
    EXPECT_FALSE(storage::saveCollection(gone, sampleCollection()).ok);
    EXPECT_TRUE(fs::is_empty(gone));
}

TEST_F(Store, SymlinkedFolderIsIgnored) {
#ifdef _WIN32
    GTEST_SKIP() << "symlinks need privileges";
#else
    ASSERT_TRUE(save(sampleCollection()).ok);
    spit(dir / "outside" / "folder.yaml", "name: Out\n");
    std::error_code ec;
    fs::create_directory_symlink(dir / "outside", dir / "link", ec);
    ASSERT_FALSE(ec);
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    EXPECT_EQ(core::findFolder(*loaded.collection, {"link"}), nullptr);
    EXPECT_NE(core::findFolder(*loaded.collection, {"outside"}), nullptr);
#endif
}

TEST_F(Store, SymlinkedScriptFileIsRefused) {
#ifdef _WIN32
    GTEST_SKIP() << "symlinks need privileges";
#else
    ASSERT_TRUE(save(sampleCollection()).ok);
    const auto script = dir / "pets" / "create-pet.pre.js";
    const auto outside = dir / "outside.js";
    spit(outside, "secret();");
    fs::remove(script);
    std::error_code ec;
    fs::create_symlink(outside, script, ec);
    ASSERT_FALSE(ec);
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    EXPECT_EQ(loaded.unreadable.size(), 1u);
    ASSERT_FALSE(loaded.warnings.empty());
    EXPECT_EQ(loaded.warnings[0], "Skipped pets/create-pet.request.yaml: pets/create-pet.pre.js "
                                  "is a symbolic link (not followed); the request is not loaded "
                                  "and its files are kept");
    // The link and its target are never written through.
    auto model = sampleCollection();
    model.root.folders[0].requests[0].preRequestScript = "changed();";
    (void)save(model);
    EXPECT_EQ(slurp(outside), "secret();");
    EXPECT_TRUE(fs::is_symlink(script));
#endif
}

TEST_F(Store, SaveRefusesToWriteThroughASymlinkedFile) {
#ifdef _WIN32
    GTEST_SKIP() << "symlinks need privileges";
#else
    auto model = sampleCollection();
    ASSERT_TRUE(save(model).ok);
    const auto outside = dir / "outside.yaml";
    const std::string original = slurp(dir / "collection.yaml");
    spit(outside, original);
    fs::remove(dir / "collection.yaml");
    std::error_code ec;
    fs::create_symlink(outside, dir / "collection.yaml", ec);
    ASSERT_FALSE(ec);

    // An unrelated edit leaves the unchanged collection.yaml alone: no error.
    model.root.folders[0].requests[0].request.url = "https://example.com/changed";
    const auto unrelated = save(model);
    EXPECT_TRUE(unrelated.ok) << unrelated.error;
    EXPECT_EQ(slurp(outside), original);
    EXPECT_TRUE(fs::is_symlink(dir / "collection.yaml"));

    // A change that needs collection.yaml rewritten is refused; link and target are kept.
    model.name = "Renamed";
    const auto result = save(model);
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("symbolic link"), std::string::npos) << result.error;
    EXPECT_EQ(slurp(outside), original);
    EXPECT_TRUE(fs::is_symlink(dir / "collection.yaml"));
#endif
}

TEST_F(Store, AtomicWriteKeepsPermissions) {
#ifdef _WIN32
    GTEST_SKIP() << "POSIX permissions";
#else
    const auto file = dir / "f.txt";
    spit(file, "old");
    fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write);
    std::string error;
    ASSERT_TRUE(storage::writeFileAtomically(file, "new", error)) << error;
    EXPECT_EQ(slurp(file), "new");
    EXPECT_EQ(fs::status(file).permissions(), fs::perms::owner_read | fs::perms::owner_write);
#endif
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
        ASSERT_TRUE(save(c).ok);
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
    // Shared CI runners are noisier than a mid-range machine.
    const long long kLimit = envIsSet("CI") ? 900 : 300;
#else
    constexpr long long kLimit = 1500;
#endif
    RecordProperty("load_ms", static_cast<int>(ms));
    std::cout << "load_ms: " << ms << " (limit " << kLimit << ")\n";
    EXPECT_LT(ms, kLimit);
    std::size_t total = 0;
    for (const auto& f : loaded.collection->root.folders) {
        total += f.requests.size();
    }
    EXPECT_EQ(total, 1000u);
}

TEST_F(Store, RemoveFolderKeepsUnreadableFiles) {
    ASSERT_TRUE(save(sampleCollection()).ok);
    spit(dir / "pets" / "bad.request.yaml", "name: [oops\n");
    spit(dir / "pets" / "bad.test.js", "bad();\n");
    spit(dir / "pets" / "stray.test.js", "jest();\n");
    spit(dir / "pets" / "sub" / "folder.yaml", "name: [broken\n");
    spit(dir / "pets" / "sub" / "x.request.yaml", "name: X\n");
    spit(dir / "pets" / "clash" / "folder.yaml", "name: Clash\n");
    spit(dir / "pets" / "Clash.request.yaml", "name: Clash request\n");
    const auto r = storage::removeItemFiles(dir, {"pets"}, true);
    EXPECT_TRUE(r.ok) << r.error;
    EXPECT_EQ(slurp(dir / "pets" / "bad.request.yaml"), "name: [oops\n");
    EXPECT_EQ(slurp(dir / "pets" / "bad.test.js"), "bad();\n");
    EXPECT_EQ(slurp(dir / "pets" / "stray.test.js"), "jest();\n");
    EXPECT_EQ(slurp(dir / "pets" / "sub" / "folder.yaml"), "name: [broken\n");
    EXPECT_EQ(slurp(dir / "pets" / "sub" / "x.request.yaml"), "name: X\n");
    EXPECT_EQ(slurp(dir / "pets" / "Clash.request.yaml"), "name: Clash request\n");
    EXPECT_FALSE(fs::exists(dir / "pets" / "clash"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "folder.yaml"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "create-pet.request.yaml"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "create-pet.pre.js"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "list-pets.test.js"));
    std::vector<fs::path> skipped = r.skipped;
    std::ranges::sort(skipped);
    EXPECT_EQ(skipped,
              (std::vector<fs::path>{"pets/Clash.request.yaml", "pets/bad.request.yaml",
                                     "pets/bad.test.js", "pets/stray.test.js", "pets/sub"}));
}

TEST_F(Store, RemoveRequestKeepsUnreadableOrStrayFiles) {
    ASSERT_TRUE(save(sampleCollection()).ok);
    spit(dir / "bad.request.yaml", "name: [oops\n");
    spit(dir / "bad.pre.js", "pre();\n");
    spit(dir / "stray.test.js", "jest();\n");
    auto r = storage::removeItemFiles(dir, {"bad"}, false);
    EXPECT_EQ(slurp(dir / "bad.request.yaml"), "name: [oops\n");
    EXPECT_EQ(slurp(dir / "bad.pre.js"), "pre();\n");
    EXPECT_FALSE(r.skipped.empty());
    r = storage::removeItemFiles(dir, {"stray"}, false);
    EXPECT_EQ(slurp(dir / "stray.test.js"), "jest();\n");
}

TEST_F(Store, RequestClashingWithFolderIsSkipped) {
    ASSERT_TRUE(save(sampleCollection()).ok);
    spit(dir / "Auth" / "folder.yaml", "name: Auth\n");
    spit(dir / "Auth" / "login.request.yaml", "name: Login\n");
    spit(dir / "auth.request.yaml", "name: Auth request\n");
    spit(dir / "auth.test.js", "t();\n");
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_NE(core::findFolder(*loaded.collection, {"Auth"}), nullptr);
    EXPECT_NE(core::findRequest(*loaded.collection, {"Auth", "login"}), nullptr);
    EXPECT_EQ(core::findRequest(*loaded.collection, {"auth"}), nullptr);
    EXPECT_NE(std::ranges::find(loaded.unreadable, fs::path("auth.request.yaml")),
              loaded.unreadable.end());
    EXPECT_NE(
        std::ranges::find(loaded.warnings,
                          std::string("Skipped auth.request.yaml: name clash with folder Auth")),
        loaded.warnings.end());
    // Deleting the request by its path never touches the folder or the clashing files.
    const auto r = storage::removeItemFiles(dir, {"auth"}, false);
    EXPECT_TRUE(fs::exists(dir / "auth.request.yaml"));
    EXPECT_TRUE(fs::exists(dir / "auth.test.js"));
    EXPECT_TRUE(fs::exists(dir / "Auth" / "login.request.yaml"));
}

TEST_F(Store, NamesInUseListsEverythingInTheFolder) {
    ASSERT_TRUE(save(sampleCollection()).ok);
    spit(dir / "Login.test.js", "x");
    spit(dir / "helper.pre.js", "x");
    spit(dir / "tests" / "api.test.js", "x");
    spit(dir / "notes.txt", "x");
    auto names = storage::namesInUse(dir);
    std::ranges::sort(names);
    for (const char* expected :
         {"login", "helper", "tests", "pets", "health", "notes.txt", "collection.yaml"}) {
        EXPECT_TRUE(std::ranges::binary_search(names, std::string(expected))) << expected;
    }
    auto except = storage::namesInUse(dir, "health");
    EXPECT_EQ(std::ranges::find(except, std::string("health")), except.end());
    EXPECT_NE(std::ranges::find(except, std::string("pets")), except.end());
    EXPECT_TRUE(
        std::ranges::binary_search(storage::namesInUse(dir / "missing"), std::string("_folder")));
}

TEST_F(Store, SaveDoesNotAdoptPlainDirectory) {
    ASSERT_TRUE(save(sampleCollection()).ok);
    spit(dir / "tests" / "api.test.js", "mine");
    auto model = sampleCollection();
    core::Folder tests;
    tests.slug = "tests";
    tests.name = "Tests";
    model.root.folders.push_back(tests);
    const auto r = storage::saveCollection(dir, model);
    EXPECT_FALSE(r.ok);
    EXPECT_FALSE(fs::exists(dir / "tests" / "folder.yaml"));
    EXPECT_EQ(slurp(dir / "tests" / "api.test.js"), "mine");
    EXPECT_NE(std::ranges::find(r.skipped, fs::path("tests")), r.skipped.end());
}

TEST_F(Store, SaveKeepsStrayScriptOfNewRequest) {
    ASSERT_TRUE(save(sampleCollection()).ok);
    spit(dir / "login.test.js", "jest();\n");
    auto model = sampleCollection();
    model.root.requests.push_back(makeRequest("login", "Login"));
    const auto r = storage::saveCollection(dir, model);
    EXPECT_TRUE(r.ok) << r.error;
    EXPECT_EQ(slurp(dir / "login.test.js"), "jest();\n");
}

TEST_F(Store, RenameFolderOnDiskKeepsEveryFile) {
    ASSERT_TRUE(save(sampleCollection()).ok);
    spit(dir / "pets" / "bad.request.yaml", "name: [oops\n");
    spit(dir / "pets" / "x.local.yaml", "l");
    spit(dir / "pets" / "sub" / "folder.yaml", "name: [broken\n");
    auto r = storage::renameItemOnDisk(dir, {"pets"}, "animals", true);
    EXPECT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(fs::exists(dir / "pets"));
    EXPECT_EQ(slurp(dir / "animals" / "bad.request.yaml"), "name: [oops\n");
    EXPECT_TRUE(fs::exists(dir / "animals" / "x.local.yaml"));
    EXPECT_TRUE(fs::exists(dir / "animals" / "sub" / "folder.yaml"));
    EXPECT_TRUE(fs::exists(dir / "animals" / "list-pets.test.js"));
    // A target that exists (any ASCII case) is refused.
    spit(dir / "Other" / "a.txt", "x");
    r = storage::renameItemOnDisk(dir, {"animals"}, "other", true);
    EXPECT_FALSE(r.ok);
    EXPECT_TRUE(fs::exists(dir / "animals" / "folder.yaml"));
    // A case-only rename works.
    r = storage::renameItemOnDisk(dir, {"animals"}, "Animals", true);
    EXPECT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(fs::exists(dir / "Animals" / "bad.request.yaml"));
    bool upper = false;
    for (const auto& e : fs::directory_iterator(dir)) {
        upper = upper || e.path().filename() == "Animals";
    }
    EXPECT_TRUE(upper);
    // Requests move with their scripts.
    r = storage::renameItemOnDisk(dir, {"Animals", "list-pets"}, "List-Pets", false);
    EXPECT_TRUE(r.ok) << r.error;
    std::vector<std::string> names;
    for (const auto& e : fs::directory_iterator(dir / "Animals")) {
        names.push_back(e.path().filename().string());
    }
    EXPECT_NE(std::ranges::find(names, "List-Pets.request.yaml"), names.end());
    EXPECT_NE(std::ranges::find(names, "List-Pets.test.js"), names.end());
    EXPECT_EQ(std::ranges::find(names, "list-pets.test.js"), names.end());
    EXPECT_EQ(std::ranges::find(names, "list-pets.request.yaml"), names.end());
}

TEST_F(Store, MoveRequestRenamesItsFiles) {
    auto model = sampleCollection();
    model.root.requests[0].preRequestScript = "pre();\n";
    model.root.requests[0].testScript = "test();\n";
    ASSERT_TRUE(save(model).ok);
    const auto yaml = slurp(dir / "health.request.yaml");
    spit(dir / "health.notes.txt", "stray");
    const auto r = storage::moveItemOnDisk(dir, {"health"}, {"pets"}, "health", false);
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(slurp(dir / "pets" / "health.request.yaml"), yaml);
    EXPECT_EQ(slurp(dir / "pets" / "health.pre.js"), "pre();\n");
    EXPECT_EQ(slurp(dir / "pets" / "health.test.js"), "test();\n");
    EXPECT_FALSE(fs::exists(dir / "health.request.yaml"));
    EXPECT_FALSE(fs::exists(dir / "health.pre.js"));
    EXPECT_FALSE(fs::exists(dir / "health.test.js"));
    EXPECT_EQ(slurp(dir / "health.notes.txt"), "stray");
    EXPECT_EQ(r.written.size(), 3U);
}

TEST_F(Store, MoveFolderTakesUnknownFiles) {
    ASSERT_TRUE(save(sampleCollection()).ok);
    spit(dir / "other" / "folder.yaml", "name: Other\n");
    spit(dir / "pets" / "README.md", "readme");
    spit(dir / "pets" / "x.local.yaml", "l");
    const auto r = storage::moveItemOnDisk(dir, {"pets"}, {"other"}, "pets", true);
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(fs::exists(dir / "pets"));
    EXPECT_EQ(slurp(dir / "other" / "pets" / "README.md"), "readme");
    EXPECT_TRUE(fs::exists(dir / "other" / "pets" / "x.local.yaml"));
    EXPECT_TRUE(fs::exists(dir / "other" / "pets" / "list-pets.request.yaml"));
    // A folder never moves into itself.
    EXPECT_FALSE(storage::moveItemOnDisk(dir, {"other"}, {"other", "pets"}, "other", true).ok);
}

TEST_F(Store, MoveReservedSlugRequestLeavesFolderScripts) {
    auto model = sampleCollection();
    model.root.folders[0].requests.push_back(makeRequest("_folder", "Odd"));
    ASSERT_TRUE(save(model).ok);
    spit(dir / "pets" / "_folder.pre.js", "keep();\n");
    const auto r = storage::moveItemOnDisk(dir, {"pets", "_folder"}, {}, "odd", false);
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(fs::exists(dir / "odd.request.yaml"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "_folder.request.yaml"));
    EXPECT_EQ(slurp(dir / "pets" / "_folder.pre.js"), "keep();\n");
    EXPECT_FALSE(fs::exists(dir / "odd.pre.js"));
}

TEST_F(Store, MoveRefusesNameInUse) {
    ASSERT_TRUE(save(sampleCollection()).ok);
    spit(dir / "pets" / "X" / "a.txt", "a");
    auto r = storage::moveItemOnDisk(dir, {"health"}, {"pets"}, "x", false);
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.error, "Cannot move health: x already exists in pets");
    EXPECT_TRUE(fs::exists(dir / "health.request.yaml"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "x.request.yaml"));
    r = storage::moveItemOnDisk(dir, {"pets", "list-pets"}, {}, "pets", false);
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.error, "Cannot move list-pets: pets already exists in the collection");
    EXPECT_TRUE(fs::exists(dir / "pets" / "list-pets.request.yaml"));
}

TEST_F(Store, MoveRollsBackOnFailure) {
#ifdef _WIN32
    GTEST_SKIP() << "relies on POSIX rename semantics";
#else
    auto model = sampleCollection();
    model.root.requests[0].preRequestScript = "pre();\n";
    model.root.requests[0].testScript = "test();\n";
    ASSERT_TRUE(save(model).ok);
    // A directory named like the target request file makes the last rename fail.
    fs::create_directories(dir / "pets" / "x.request.yaml");
    const auto r = storage::moveItemOnDisk(dir, {"health"}, {"pets"}, "x", false);
    EXPECT_FALSE(r.ok);
    EXPECT_FALSE(r.error.empty());
    EXPECT_EQ(slurp(dir / "health.pre.js"), "pre();\n");
    EXPECT_EQ(slurp(dir / "health.test.js"), "test();\n");
    EXPECT_TRUE(fs::exists(dir / "health.request.yaml"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "x.pre.js"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "x.test.js"));
#endif
}

TEST_F(Store, FolderAndCollectionScriptsRoundTrip) {
    auto model = sampleCollection();
    model.root.preRequestScript = "console.log('collection pre');\r\n";
    model.root.testScript = "test('c', () => {});";
    model.root.folders[0].preRequestScript = "console.log('folder pre');";
    model.root.folders[0].testScript = "// folder test\n";
    ASSERT_TRUE(save(model).ok);
    EXPECT_EQ(slurp(dir / "_collection.pre.js"), model.root.preRequestScript);
    EXPECT_EQ(slurp(dir / "_collection.test.js"), model.root.testScript);
    EXPECT_EQ(slurp(dir / "pets" / "_folder.pre.js"), model.root.folders[0].preRequestScript);
    EXPECT_EQ(slurp(dir / "pets" / "_folder.test.js"), model.root.folders[0].testScript);
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_EQ(*loaded.collection, model);
    EXPECT_TRUE(loaded.warnings.empty());
    const auto again = storage::saveCollection(dir, *loaded.collection);
    EXPECT_TRUE(again.ok);
    EXPECT_TRUE(again.written.empty());
}

TEST_F(Store, EmptyFolderScriptDeletesOnlyOwnFile) {
    auto model = sampleCollection();
    model.root.folders[0].preRequestScript = "a";
    model.root.folders[0].testScript = "b";
    model.root.preRequestScript = "c";
    ASSERT_TRUE(save(model).ok);
    auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    loaded.collection->root.folders[0].preRequestScript.clear();
    loaded.collection->root.preRequestScript.clear();
    ASSERT_TRUE(storage::saveCollection(dir, *loaded.collection).ok);
    EXPECT_FALSE(fs::exists(dir / "pets" / "_folder.pre.js"));
    EXPECT_FALSE(fs::exists(dir / "_collection.pre.js"));
    EXPECT_TRUE(fs::exists(dir / "pets" / "_folder.test.js"));

    // A new folder with empty scripts creates no script files.
    core::Collection fresh = *loaded.collection;
    core::Folder added;
    added.slug = "added";
    added.name = "Added";
    fresh.root.folders.push_back(added);
    ASSERT_TRUE(storage::saveCollection(dir, fresh).ok);
    EXPECT_TRUE(fs::exists(dir / "added" / "folder.yaml"));
    EXPECT_FALSE(fs::exists(dir / "added" / "_folder.pre.js"));
    EXPECT_FALSE(fs::exists(dir / "added" / "_folder.test.js"));
}

TEST_F(Store, UnreadableFolderScriptIsKept) {
#ifdef _WIN32
    GTEST_SKIP() << "permissions";
#else
    if (geteuid() == 0) {
        GTEST_SKIP() << "root ignores file permissions";
    }
    auto model = sampleCollection();
    model.root.folders[0].preRequestScript = "secret work";
    ASSERT_TRUE(save(model).ok);
    const auto script = dir / "pets" / "_folder.pre.js";
    fs::permissions(script, fs::perms::none);
    auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    ASSERT_EQ(loaded.warnings.size(), 1u);
    EXPECT_NE(loaded.warnings[0].find("pets/_folder.pre.js"), std::string::npos);
    ASSERT_EQ(loaded.unreadable.size(), 1u);
    EXPECT_NE(core::findFolder(*loaded.collection, {"pets"}), nullptr);
    EXPECT_TRUE(core::findFolder(*loaded.collection, {"pets"})->preRequestScript.empty());

    EXPECT_TRUE(storage::saveCollection(dir, *loaded.collection).ok); // empty: left alone
    core::findFolder(*loaded.collection, {"pets"})->preRequestScript = "typed";
    EXPECT_FALSE(storage::saveCollection(dir, *loaded.collection).ok);
    fs::permissions(script, fs::perms::owner_read | fs::perms::owner_write);
    EXPECT_EQ(slurp(script), "secret work");
#endif
}

TEST_F(Store, DeletingFolderRemovesItsScripts) {
    auto model = sampleCollection();
    model.root.folders[0].preRequestScript = "a";
    model.root.folders[0].testScript = "b";
    ASSERT_TRUE(save(model).ok);
    spit(dir / "pets" / "notes.txt", "keep");
    const auto r = storage::removeItemFiles(dir, {"pets"}, true);
    EXPECT_TRUE(r.ok);
    EXPECT_FALSE(fs::exists(dir / "pets" / "_folder.pre.js"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "_folder.test.js"));
    EXPECT_FALSE(fs::exists(dir / "pets" / "folder.yaml"));
    EXPECT_TRUE(fs::exists(dir / "pets" / "notes.txt"));
}

TEST_F(Store, DeletingFolderTreatsMixedCaseScriptLikeTheFileSystemDoes) {
    auto model = sampleCollection();
    ASSERT_TRUE(save(model).ok);
    const auto script = dir / "pets" / "_Folder.pre.js";
    spit(script, "mixed case");
    // On a case-insensitive file system loading reads this file as the folder's script, so
    // deleting the folder deletes it; on a case-sensitive one it is a stray file and is kept.
    const bool caseInsensitive = fs::exists(dir / "pets" / "_folder.pre.js");
    const auto r = storage::removeItemFiles(dir, {"pets"}, true);
    EXPECT_TRUE(r.ok) << r.error;
    if (caseInsensitive) {
        EXPECT_FALSE(fs::exists(script));
        EXPECT_FALSE(fs::exists(dir / "pets"));
    } else {
        EXPECT_EQ(slurp(script), "mixed case");
        EXPECT_NE(std::ranges::find(r.skipped, fs::path("pets/_Folder.pre.js")), r.skipped.end());
    }

    // Both spellings side by side (case-sensitive only): the exact one is the folder's.
    if (!caseInsensitive) {
        fs::remove_all(dir / "pets");
        model.root.folders[0].testScript = "t";
        ASSERT_TRUE(save(model).ok);
        spit(dir / "pets" / "_FOLDER.test.js", "stray");
        ASSERT_TRUE(storage::removeItemFiles(dir, {"pets"}, true).ok);
        EXPECT_FALSE(fs::exists(dir / "pets" / "_folder.test.js"));
        EXPECT_EQ(slurp(dir / "pets" / "_FOLDER.test.js"), "stray");
    }
}

// The case-insensitive branch of the test above, on Linux too: Windows and macOS CI take it on
// their own file systems.
TEST_F(Store, DeletingFolderOnCaseInsensitiveFileSystemDeletesMixedCaseScript) {
#ifndef __linux__
    GTEST_SKIP() << "the native file system covers it (DeletingFolderTreatsMixedCaseScript...)";
#else
    const CaseInsensitiveDir folded(dir / "ci");
    if (folded.path().empty()) {
        GTEST_SKIP() << "no case-insensitive file system: no casefold support, no ciopfs, and "
                        "a vfat loop mount needs root";
    }
    std::cout << "case-insensitive directory: " << folded.how() << "\n";
    const fs::path collection = folded.path() / "c";
    ASSERT_TRUE(storage::createCollection(collection, "x").ok);
    ASSERT_TRUE(storage::saveCollection(collection, sampleCollection()).ok);
    const auto script = collection / "pets" / "_Folder.pre.js";
    spit(script, "mixed case");
    ASSERT_TRUE(fs::exists(collection / "pets" / "_folder.pre.js"));
    const auto loaded = storage::loadCollection(collection);
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_EQ(loaded.collection->root.folders[0].preRequestScript, "mixed case");
    const auto r = storage::removeItemFiles(collection, {"pets"}, true);
    EXPECT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(fs::exists(script));
    EXPECT_FALSE(fs::exists(collection / "pets"));
#endif
}

TEST_F(Store, DeletingFolderKeepsMixedCaseScriptLinkedUnderTheExactName) {
#ifdef _WIN32
    GTEST_SKIP() << "links";
#else
    for (const bool symlink : {true, false}) {
        auto model = sampleCollection();
        ASSERT_TRUE(save(model).ok);
        const auto mine = dir / "pets" / "_Folder.pre.js";
        spit(mine, "user's own");
        const auto exact = dir / "pets" / "_folder.pre.js";
        if (fs::exists(exact)) {
            GTEST_SKIP() << "case-insensitive file system";
        }
        if (symlink) {
            fs::create_symlink("_Folder.pre.js", exact);
        } else {
            fs::create_hard_link(mine, exact);
        }
        std::ignore = storage::removeItemFiles(dir, {"pets"}, true);
        EXPECT_EQ(slurp(mine), "user's own") << symlink;
        fs::remove_all(dir / "pets");
    }
#endif
}

TEST_F(Store, FolderScriptNamesAreInUseAndRequestsKeepTheirFile) {
    const auto names = storage::namesInUse(dir);
    EXPECT_TRUE(std::ranges::binary_search(names, std::string("_folder")));
    EXPECT_TRUE(std::ranges::binary_search(names, std::string("_collection")));

    // A hand-made request called _folder keeps its request file; the scripts are the folder's.
    auto model = sampleCollection();
    model.root.folders[0].preRequestScript = "folder script";
    ASSERT_TRUE(save(model).ok);
    spit(dir / "pets" / "_folder.request.yaml", "name: Odd\nmethod: GET\nurl: http://x\n");
    auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    const auto* odd = core::findRequest(*loaded.collection, {"pets", "_folder"});
    ASSERT_NE(odd, nullptr);
    EXPECT_TRUE(odd->preRequestScript.empty());
    EXPECT_EQ(core::findFolder(*loaded.collection, {"pets"})->preRequestScript, "folder script");
    ASSERT_TRUE(storage::saveCollection(dir, *loaded.collection).ok);
    EXPECT_EQ(slurp(dir / "pets" / "_folder.pre.js"), "folder script");
    ASSERT_TRUE(storage::removeItemFiles(dir, {"pets", "_folder"}, false).ok);
    EXPECT_FALSE(fs::exists(dir / "pets" / "_folder.request.yaml"));
    EXPECT_EQ(slurp(dir / "pets" / "_folder.pre.js"), "folder script");
}

TEST_F(Store, Plan4CollectionLoadsUnchanged) {
    const auto model = sampleCollection();
    ASSERT_TRUE(save(model).ok);
    std::map<std::string, std::string> before;
    for (const auto& e : fs::recursive_directory_iterator(dir)) {
        if (e.is_regular_file()) {
            before[e.path().string()] = slurp(e.path());
        }
    }
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    EXPECT_TRUE(loaded.collection->root.preRequestScript.empty());
    const auto r = storage::saveCollection(dir, *loaded.collection);
    EXPECT_TRUE(r.ok);
    EXPECT_TRUE(r.written.empty());
    std::map<std::string, std::string> after;
    for (const auto& e : fs::recursive_directory_iterator(dir)) {
        if (e.is_regular_file()) {
            after[e.path().string()] = slurp(e.path());
        }
    }
    EXPECT_EQ(before, after);
    EXPECT_FALSE(fs::exists(dir / "_collection.pre.js"));
}

TEST_F(Store, DeletingFolderKeepsStrayCollectionScriptsAndUnreadableFolderScripts) {
    auto model = sampleCollection();
    model.root.folders[0].testScript = "t";
    ASSERT_TRUE(save(model).ok);
    spit(dir / "pets" / "_collection.pre.js", "stray");
    spit(dir / "pets" / "_collection.request.yaml", "name: Odd\nmethod: GET\nurl: http://x\n");
    spit(dir / "pets" / "_collection.test.js", "stray2");
    const auto r = storage::removeItemFiles(dir, {"pets"}, true);
    EXPECT_EQ(slurp(dir / "pets" / "_collection.pre.js"), "stray");
    EXPECT_EQ(slurp(dir / "pets" / "_collection.test.js"), "stray2");
    EXPECT_FALSE(fs::exists(dir / "pets" / "_folder.test.js"));
    EXPECT_TRUE(fs::is_directory(dir / "pets"));
    EXPECT_FALSE(r.skipped.empty());
}

TEST_F(Store, DeletingFolderKeepsUnreadableFolderScript) {
#ifdef _WIN32
    GTEST_SKIP() << "permissions";
#else
    if (geteuid() == 0) {
        GTEST_SKIP() << "root ignores file permissions";
    }
    auto model = sampleCollection();
    model.root.folders[0].preRequestScript = "keep me";
    ASSERT_TRUE(save(model).ok);
    const auto script = dir / "pets" / "_folder.pre.js";
    fs::permissions(script, fs::perms::none);
    const auto r = storage::removeItemFiles(dir, {"pets"}, true);
    EXPECT_TRUE(fs::exists(script));
    EXPECT_NE(std::ranges::find(r.skipped, fs::path("pets/_folder.pre.js")), r.skipped.end());
    fs::permissions(script, fs::perms::owner_read | fs::perms::owner_write);
    EXPECT_EQ(slurp(script), "keep me");
#endif
}

TEST_F(Store, ReservedStemsIgnoreAsciiCase) {
    auto model = sampleCollection();
    model.root.folders[0].preRequestScript = "folder script";
    ASSERT_TRUE(save(model).ok);
    spit(dir / "pets" / "_FOLDER.request.yaml", "name: Odd\nmethod: GET\nurl: http://x\n");
    spit(dir / "pets" / "_FOLDER.pre.js", "not the request's");
    auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection);
    const auto* odd = core::findRequest(*loaded.collection, {"pets", "_FOLDER"});
    ASSERT_NE(odd, nullptr);
    EXPECT_TRUE(odd->preRequestScript.empty());
    ASSERT_TRUE(storage::removeItemFiles(dir, {"pets", "_FOLDER"}, false).ok);
    EXPECT_FALSE(fs::exists(dir / "pets" / "_FOLDER.request.yaml"));
    EXPECT_EQ(slurp(dir / "pets" / "_FOLDER.pre.js"), "not the request's");
}

TEST_F(Store, WriteNewCollectionRefusesNonEmptyDir) {
    spit(dir / "notes.txt", "mine");
    const auto r = storage::writeNewCollection(dir, sampleCollection());
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.error, "Choose an empty folder for the new collection");
    EXPECT_FALSE(fs::exists(dir / "collection.yaml"));
    EXPECT_EQ(slurp(dir / "notes.txt"), "mine");
}

TEST_F(Store, WriteNewCollectionLoadsBack) {
    core::Collection c = sampleCollection();
    c.variables = {{.name = "base_url", .value = "https://api.example.com"},
                   {.name = "token", .value = "leaked", .secret = true}};
    core::Environment staging{.slug = "staging",
                              .name = "Staging",
                              .variables = {{.name = "base_url", .value = "https://s.example.com"},
                                            {.name = "key", .value = "x", .secret = true}}};
    c.environments.push_back(staging);
    const fs::path target = dir / "fresh"; // does not exist yet
    const auto r = storage::writeNewCollection(target, c);
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(slurp(target / ".gitignore"), "*.local.yaml\n");
    EXPECT_FALSE(fs::exists(target / "collection.local.yaml"));
    EXPECT_FALSE(fs::exists(target / "environments" / "staging.local.yaml"));
    EXPECT_EQ(slurp(target / "collection.yaml").find("leaked"), std::string::npos);
    const auto loaded = storage::loadCollection(target);
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_TRUE(loaded.warnings.empty());
    EXPECT_EQ(loaded.collection->name, "Petstore");
    ASSERT_EQ(loaded.collection->variables.size(), 2U);
    EXPECT_EQ(loaded.collection->variables[0].value, "https://api.example.com");
    EXPECT_TRUE(loaded.collection->variables[1].secret);
    EXPECT_TRUE(loaded.collection->variables[1].value.empty());
    ASSERT_EQ(loaded.collection->environments.size(), 1U);
    EXPECT_EQ(loaded.collection->environments[0].variables.size(), 2U);
    EXPECT_NE(core::findRequest(*loaded.collection, {"pets", "create-pet"}), nullptr);
    // An empty existing directory is fine too.
    fs::create_directories(dir / "empty");
    EXPECT_TRUE(storage::writeNewCollection(dir / "empty", c).ok);
}

namespace {

/// Every regular file below `root` with its bytes, keyed by relative path.
std::map<std::string, std::string> snapshotFiles(const fs::path& root) {
    std::map<std::string, std::string> files;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (entry.is_regular_file()) {
            files[fs::relative(entry.path(), root).generic_string()] = slurp(entry.path());
        }
    }
    return files;
}

constexpr const char* kSnakeCasePrefix =
    "Variable names must be snake_case (lowercase letters, digits and _, starting with a "
    "letter; one namespace before a colon is allowed): ";

} // namespace

TEST_F(Store, NamespacedVariableRoundTrips) {
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    core::Collection c;
    c.name = "x";
    c.variables = {{"categories:last_id", "1", false}};
    core::Environment env;
    env.slug = "dev";
    env.name = "Dev";
    env.variables = {{"tags:last_id", "2", false}};
    c.environments = {env};
    const auto saved = storage::saveCollection(dir, c);
    ASSERT_TRUE(saved.ok) << saved.error;
    core::LocalState local;
    local.collection = {{"categories:last_id", "9"}};
    local.environments["dev"] = {{"tags:last_id", "8"}};
    ASSERT_TRUE(storage::saveLocal(dir, local).ok);
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_EQ(loaded.collection->variables, c.variables);
    ASSERT_EQ(loaded.collection->environments.size(), 1U);
    EXPECT_EQ(loaded.collection->environments[0].variables, env.variables);
    EXPECT_EQ(loaded.local, local);
}

TEST_F(Store, BadVariableNameRefusesLoad) {
    spit(dir / "collection.yaml", "version: 1\nname: x\nvariables:\n  - name: baseUrl\n    value: "
                                  "h\n  - name: ok_name\n  - name: baseUrl\n");
    spit(dir / "health.request.yaml", "version: 1\nname: Health\nmethod: GET\nurl: "
                                      "{{baseUrl}}/health\n");
    const auto before = snapshotFiles(dir);
    const auto loaded = storage::loadCollection(dir);
    EXPECT_FALSE(loaded.collection);
    EXPECT_EQ(loaded.error, std::string(kSnakeCasePrefix) + "baseUrl (collection.yaml)");
    EXPECT_EQ(snapshotFiles(dir), before);
    // A save never overwrites the refused file.
    core::Collection c;
    c.name = "x";
    const auto saved = storage::saveCollection(dir, c);
    EXPECT_FALSE(saved.ok);
    EXPECT_EQ(saved.error,
              std::string("Not saved: ") + kSnakeCasePrefix + "baseUrl (collection.yaml)");
    EXPECT_EQ(snapshotFiles(dir), before);
}

TEST_F(Store, BadEnvironmentVariableNameRefusesLoad) {
    spit(dir / "collection.yaml", "version: 1\nname: x\nvariables:\n  - name: baseUrl\n");
    spit(dir / "environments" / "dev.yaml",
         "version: 1\nname: Dev\nvariables:\n  - name: apiKey\n  - name: good\n");
    spit(dir / "environments" / "dev.local.yaml", "version: 1\nvalues:\n  Token: t\n");
    spit(dir / "environments" / "alpha.yaml", "version: 1\nname: Zed\nvariables:\n  - name: A1\n");
    const auto before = snapshotFiles(dir);
    const auto loaded = storage::loadCollection(dir);
    EXPECT_FALSE(loaded.collection);
    EXPECT_EQ(loaded.error, std::string(kSnakeCasePrefix) +
                                "baseUrl (collection.yaml), A1 (environments/alpha.yaml), apiKey "
                                "(environments/dev.yaml), Token (environments/dev.local.yaml)");
    EXPECT_EQ(snapshotFiles(dir), before);
}

TEST_F(Store, LocalOnlyBadNameRefusesLoad) {
    spit(dir / "collection.yaml", "version: 1\nname: x\nvariables:\n  - name: base_url\n");
    spit(dir / "collection.local.yaml", "version: 1\nvalues:\n  base_url: h\n  myVar: v\n");
    const auto before = snapshotFiles(dir);
    const auto loaded = storage::loadCollection(dir);
    EXPECT_FALSE(loaded.collection);
    EXPECT_EQ(loaded.error, std::string(kSnakeCasePrefix) + "myVar (collection.local.yaml)");
    EXPECT_EQ(snapshotFiles(dir), before);
    // An orphan local file (no environment file) counts too.
    spit(dir / "collection.local.yaml", "version: 1\nvalues:\n  base_url: h\n");
    spit(dir / "environments" / "gone.local.yaml", "version: 1\nvalues:\n  Bad: v\n");
    EXPECT_EQ(storage::loadCollection(dir).error,
              std::string(kSnakeCasePrefix) + "Bad (environments/gone.local.yaml)");
}

TEST_F(Store, SaveNeverOverwritesEnvironmentOrLocalFileWithBadName) {
    spit(dir / "collection.yaml", "version: 1\nname: x\n");
    spit(dir / "environments" / "dev.yaml",
         "version: 1\nname: Dev\nvariables:\n  - name: apiKey\n");
    spit(dir / "environments" / "dev.local.yaml", "version: 1\nvalues:\n  apiKey: k\n");
    const auto before = snapshotFiles(dir);
    core::Collection c;
    c.name = "x";
    c.environments.push_back({.slug = "dev",
                              .name = "Dev",
                              .variables = {{.name = "api_key", .value = "", .secret = false}}});
    EXPECT_FALSE(storage::saveCollection(dir, c).ok);
    core::LocalState local;
    local.environments["dev"] = {{"api_key", "k"}};
    EXPECT_FALSE(storage::saveLocal(dir, local).ok);
    const auto removed = storage::removeEnvironmentFiles(dir, "dev");
    EXPECT_FALSE(removed.skipped.empty());
    EXPECT_EQ(snapshotFiles(dir), before);
}

TEST_F(Store, RequestRenameRollsBackWhenAScriptRenameFails) {
#ifdef _WIN32
    GTEST_SKIP() << "POSIX rename semantics";
#else
    if (geteuid() == 0) {
        GTEST_SKIP() << "root";
    }
    ASSERT_TRUE(save(sampleCollection()).ok);
    const auto pets = dir / "pets";
    const auto request = slurp(pets / "create-pet.request.yaml");
    const auto script = slurp(pets / "create-pet.pre.js");
    // The request file is renamed first, its .pre.js second: that one fails (the target is a
    // directory that is not empty).
    spit(pets / "adopt-pet.pre.js" / "keep.txt", "mine");
    const auto r = storage::renameItemOnDisk(dir, {"pets", "create-pet"}, "adopt-pet", false);
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.error.find("create-pet.pre.js"), std::string::npos) << r.error;
    EXPECT_EQ(r.error.find("could not move back"), std::string::npos) << r.error;
    EXPECT_TRUE(r.written.empty());
    EXPECT_EQ(slurp(pets / "create-pet.request.yaml"), request);
    EXPECT_EQ(slurp(pets / "create-pet.pre.js"), script);
    EXPECT_FALSE(fs::exists(pets / "adopt-pet.request.yaml"));
    EXPECT_EQ(slurp(pets / "adopt-pet.pre.js" / "keep.txt"), "mine");
#endif
}

TEST_F(Store, RequestRenameReportsAFailedUndo) {
#ifdef _WIN32
    GTEST_SKIP() << "POSIX rename semantics";
#else
    if (geteuid() == 0) {
        GTEST_SKIP() << "root";
    }
    ASSERT_TRUE(save(sampleCollection()).ok);
    const auto pets = dir / "pets";
    const auto request = slurp(pets / "create-pet.request.yaml");
    const auto script = slurp(pets / "create-pet.pre.js");
    spit(pets / "adopt-pet.pre.js" / "keep.txt", "mine");
    // The undo (adopt-pet.request.yaml back to create-pet.request.yaml) fails too: something
    // took the old name meanwhile.
    storage::detail::setBeforeRenameHookForTesting([&](const fs::path& from, const fs::path& to) {
        if (from.filename() == "adopt-pet.request.yaml" &&
            to.filename() == "create-pet.request.yaml") {
            spit(to / "other.txt", "theirs");
        }
    });
    const auto r = storage::renameItemOnDisk(dir, {"pets", "create-pet"}, "adopt-pet", false);
    storage::detail::setBeforeRenameHookForTesting({});
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.error.find("create-pet.pre.js"), std::string::npos) << r.error;
    EXPECT_NE(r.error.find("could not move back pets/adopt-pet.request.yaml"), std::string::npos)
        << r.error;
    ASSERT_EQ(r.written.size(), 1U);
    EXPECT_EQ(r.written[0], fs::path("pets/adopt-pet.request.yaml"));
    // Nothing is deleted: the stranded file, the script and both directories are all there.
    EXPECT_EQ(slurp(pets / "adopt-pet.request.yaml"), request);
    EXPECT_EQ(slurp(pets / "create-pet.pre.js"), script);
    EXPECT_EQ(slurp(pets / "adopt-pet.pre.js" / "keep.txt"), "mine");
    EXPECT_EQ(slurp(pets / "create-pet.request.yaml" / "other.txt"), "theirs");
#endif
}

TEST_F(Store, TransientRenameErrors) {
    EXPECT_FALSE(storage::detail::isTransientRenameError(
        std::make_error_code(std::errc::filename_too_long)));
    EXPECT_FALSE(storage::detail::isTransientRenameError(std::error_code{}));
#ifdef _WIN32
    EXPECT_TRUE(
        storage::detail::isTransientRenameError(std::error_code(32, std::system_category())));
    EXPECT_FALSE(
        storage::detail::isTransientRenameError(std::error_code(206, std::system_category())));
#endif
}

namespace {
/// A collection of `folders` folders with `perFolder` requests each (JSON bodies, a test script
/// on every tenth request).
core::Collection bigCollection(int folders, int perFolder) {
    core::Collection c;
    c.name = "Big";
    for (int f = 0; f < folders; ++f) {
        core::Folder folder;
        folder.slug = "folder-" + std::to_string(f);
        folder.name = "Folder " + std::to_string(f);
        for (int i = 0; i < perFolder; ++i) {
            auto item = makeRequest("request-" + std::to_string(i), "Request " + std::to_string(i));
            item.request.method = "POST";
            item.request.headers = {{"Accept", "application/json", true}};
            item.request.body = {core::BodyKind::Json,
                                 "{\n  \"n\": " + std::to_string(i) + "\n}",
                                 "application/json",
                                 {},
                                 {}};
            if (i % 10 == 0) {
                item.testScript = "test('ok', () => expect(res.status).toBe(200));\n";
            }
            folder.requests.push_back(std::move(item));
            folder.order.push_back("request-" + std::to_string(i));
        }
        c.root.order.push_back(folder.slug);
        c.root.folders.push_back(std::move(folder));
    }
    return c;
}

/// Every regular file below `root` except `.gitignore`.
std::size_t filesBelow(const fs::path& root) {
    std::size_t n = 0;
    for (const auto& e : fs::recursive_directory_iterator(root)) {
        if (e.is_regular_file() && e.path().filename() != ".gitignore") {
            ++n;
        }
    }
    return n;
}
} // namespace

TEST_F(Store, SecondSaveOfUnchangedCollectionReadsNothing) {
    const auto model = bigCollection(10, 100);
    ASSERT_TRUE(storage::createCollection(dir, "Big").ok);
    storage::SaveCache cache;
    const auto first = storage::saveCollection(dir, model, &cache);
    ASSERT_TRUE(first.ok) << first.error;
    const auto start = std::chrono::steady_clock::now();
    const auto second = storage::saveCollection(dir, model, &cache);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    ASSERT_TRUE(second.ok) << second.error;
    EXPECT_EQ(cache.filesReadLastSave(), 0U);
    EXPECT_TRUE(second.written.empty());
    // Measured, not asserted (the target is under 20 ms).
    std::cout << "cached save of 1,000 unchanged requests: "
              << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count() / 1000.0
              << " ms\n";
}

TEST_F(Store, SaveCacheSeesAnOutsideEdit) {
    auto model = sampleCollection();
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    storage::SaveCache cache;
    ASSERT_TRUE(storage::saveCollection(dir, model, &cache).ok);
    const auto file = dir / "pets" / "list-pets.request.yaml";
    const std::string broken = "name: [an outside edit that no longer parses";
    ASSERT_NE(broken.size(), fs::file_size(file));
    spit(file, broken);
    model.root.folders[0].requests[1].request.url = "http://changed";
    const auto r = storage::saveCollection(dir, model, &cache);
    EXPECT_FALSE(r.ok);
    EXPECT_GE(cache.filesReadLastSave(), 1U);
    EXPECT_EQ(slurp(file), broken);
    EXPECT_NE(std::ranges::find(r.skipped, fs::path("pets/list-pets.request.yaml")),
              r.skipped.end());
}

TEST_F(Store, SaveCacheClearReadsAgain) {
    const auto model = sampleCollection();
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    storage::SaveCache cache;
    ASSERT_TRUE(storage::saveCollection(dir, model, &cache).ok);
    ASSERT_TRUE(storage::saveCollection(dir, model, &cache).ok);
    EXPECT_EQ(cache.filesReadLastSave(), 0U);
    cache.clear();
    const auto r = storage::saveCollection(dir, model, &cache);
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(r.written.empty());
    // Every file the save compares (all of them but .gitignore), each read once.
    EXPECT_EQ(cache.filesReadLastSave(), filesBelow(dir));
}

namespace {
/// A collection whose write fails half way, after files and directories were written: in folder
/// `a`, request `z` writes `z.request.yaml`, then the folder `z.request.yaml` cannot be created
/// (a file has that name).
core::Collection failsHalfWay() {
    core::Collection c;
    c.name = "Half";
    core::Folder a;
    a.slug = "a";
    a.name = "A";
    a.requests.push_back(makeRequest("z", "Z"));
    core::Folder clash;
    clash.slug = "z.request.yaml";
    clash.name = "Clash";
    a.folders.push_back(clash);
    c.root.folders.push_back(a);
    c.root.requests.push_back(makeRequest("first", "First"));
    return c;
}

/// The names in `d` (hidden ones included).
std::vector<std::string> entriesOf(const fs::path& d) {
    std::vector<std::string> names;
    for (const auto& e : fs::directory_iterator(d)) {
        names.push_back(e.path().filename().string());
    }
    std::ranges::sort(names);
    return names;
}
} // namespace

TEST_F(Store, NewCollectionFailureLeavesNoFolder) {
    const auto target = dir / "new";
    const auto r = storage::writeNewCollection(target, failsHalfWay());
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.error.find("z.request.yaml"), std::string::npos) << r.error;
    // The error names the folder chosen, not the temporary one.
    EXPECT_EQ(r.error.find(".mr-new-"), std::string::npos) << r.error;
    EXPECT_TRUE(r.written.empty());
    EXPECT_FALSE(fs::exists(target));
    EXPECT_TRUE(entriesOf(dir).empty());
}

TEST_F(Store, NewCollectionFailureInEmptyFolderRemovesOnlyItsFiles) {
    const auto target = dir / "empty";
    fs::create_directories(target);
    const auto r = storage::writeNewCollection(target, failsHalfWay());
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.error.find("z.request.yaml"), std::string::npos) << r.error;
    EXPECT_TRUE(r.written.empty());
    ASSERT_TRUE(fs::is_directory(target));
    EXPECT_TRUE(entriesOf(target).empty());
    EXPECT_EQ(entriesOf(dir), std::vector<std::string>{"empty"});
}

TEST_F(Store, NewCollectionIntoMissingFolderStillWorks) {
    const auto target = dir / "deeper" / "new";
    const auto model = sampleCollection();
    const auto r = storage::writeNewCollection(target, model);
    ASSERT_TRUE(r.ok) << r.error;
    const auto loaded = storage::loadCollection(target);
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_EQ(loaded.collection->root.folders.size(), model.root.folders.size());
    EXPECT_EQ(entriesOf(dir / "deeper"), std::vector<std::string>{"new"});
    EXPECT_NE(std::ranges::find(r.written, fs::path("collection.yaml")), r.written.end());
}

TEST_F(Store, SaveCacheForgetReadsOnlyWhatWasForgotten) {
    const auto model = sampleCollection();
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    storage::SaveCache cache;
    ASSERT_TRUE(storage::saveCollection(dir, model, &cache).ok);
    // The cache takes keys as given: a path from elsewhere (a watcher) goes through `pathKey`.
    cache.forget(fs::path(storage::pathKey(dir / "pets" / "." / "list-pets.request.yaml")));
    ASSERT_TRUE(storage::saveCollection(dir, model, &cache).ok);
    EXPECT_EQ(cache.filesReadLastSave(), 1U);
    std::size_t inPets = 0;
    for (const auto& e : fs::directory_iterator(dir / "pets")) {
        inPets += e.is_regular_file() ? 1 : 0;
    }
    cache.forgetIn(fs::path(storage::pathKey(dir / "pets" / "")));
    ASSERT_TRUE(storage::saveCollection(dir, model, &cache).ok);
    EXPECT_EQ(cache.filesReadLastSave(), inPets);
    ASSERT_TRUE(storage::saveCollection(dir, model, &cache).ok);
    EXPECT_EQ(cache.filesReadLastSave(), 0U);
}

TEST_F(Store, StampIsTakenBeforeTheRename) {
    auto model = sampleCollection();
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    storage::SaveCache cache;
    ASSERT_TRUE(storage::saveCollection(dir, model, &cache).ok);
    const auto file = dir / "health.request.yaml";
    model.root.requests[0].request.url = "http://changed";
    // Another writer changes the file right after our rename. The renamed file is the very file
    // the temporary one was (same inode), so writing into the temporary file just before the
    // rename leaves the target exactly as such a writer would: their bytes, their stamp.
    const std::string theirs = "name: Theirs\nmethod: PUT\nurl: http://theirs.example/longer\n";
    storage::detail::setBeforeRenameHookForTesting([&](const fs::path& from, const fs::path& to) {
        if (to.filename() == file.filename()) {
            std::ofstream out(from, std::ios::binary | std::ios::trunc);
            out << theirs;
        }
    });
    const auto r = storage::saveCollection(dir, model, &cache);
    storage::detail::setBeforeRenameHookForTesting({});
    ASSERT_TRUE(r.ok) << r.error;
    ASSERT_EQ(slurp(file), theirs);
    // The cache recorded our stamp, not theirs: the next save reads the file and sees it is not
    // what the model says, so it writes the request again.
    EXPECT_FALSE(cache.holds(file, theirs));
    const auto again = storage::saveCollection(dir, model, &cache);
    ASSERT_TRUE(again.ok) << again.error;
    EXPECT_GE(cache.filesReadLastSave(), 1U);
    EXPECT_NE(std::ranges::find(again.written, fs::path("health.request.yaml")),
              again.written.end());
    EXPECT_NE(slurp(file), theirs);
}

TEST_F(Store, SaveCacheCostsLessThanTwiceTheBytes) {
    auto model = sampleCollection();
    model.root.requests[0].request.body = {
        core::BodyKind::Raw, std::string(std::size_t{2} * 1024 * 1024, 'x'), "text/plain", {}, {}};
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    storage::SaveCache cache;
    ASSERT_TRUE(storage::saveCollection(dir, model, &cache).ok);
    std::uintmax_t onDisk = 0;
    for (const auto& e : fs::recursive_directory_iterator(dir)) {
        onDisk += e.is_regular_file() ? e.file_size() : 0;
    }
    EXPECT_LT(cache.bytesHeldForTesting(), 2 * onDisk) << onDisk;
    // A second save (reads nothing) and one after forgetting the big file (reads it again) keep
    // the bound and still see that nothing changed.
    auto again = storage::saveCollection(dir, model, &cache);
    ASSERT_TRUE(again.ok) << again.error;
    EXPECT_TRUE(again.written.empty());
    EXPECT_EQ(cache.filesReadLastSave(), 0U);
    cache.forget(dir / "health.request.yaml");
    again = storage::saveCollection(dir, model, &cache);
    ASSERT_TRUE(again.ok) << again.error;
    EXPECT_TRUE(again.written.empty());
    EXPECT_EQ(cache.filesReadLastSave(), 1U);
    EXPECT_LT(cache.bytesHeldForTesting(), 2 * onDisk) << onDisk;
    EXPECT_TRUE(cache.holds(dir / "health.request.yaml", slurp(dir / "health.request.yaml")));
    // A change is still written.
    model.root.requests[0].request.body.text += "y";
    again = storage::saveCollection(dir, model, &cache);
    ASSERT_TRUE(again.ok) << again.error;
    EXPECT_NE(std::ranges::find(again.written, fs::path("health.request.yaml")),
              again.written.end());
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_EQ(loaded.collection->root.requests[0].request.body.text,
              model.root.requests[0].request.body.text);
}

TEST_F(Store, NewCollectionRenameReChecksTheTarget) {
#ifdef _WIN32
    GTEST_SKIP() << "POSIX rename semantics";
#else
    const auto target = dir / "new";
    storage::detail::setBeforeRenameHookForTesting([&](const fs::path& from, const fs::path& to) {
        if (to == target && from.filename().string().starts_with(".mr-new-")) {
            fs::create_directory(target);
        }
    });
    const auto r = storage::writeNewCollection(target, sampleCollection());
    storage::detail::setBeforeRenameHookForTesting({});
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.error, storage::kChooseEmptyFolder);
    EXPECT_TRUE(r.written.empty());
    ASSERT_TRUE(fs::is_directory(target));
    EXPECT_TRUE(fs::is_empty(target));
    EXPECT_EQ(entriesOf(dir), std::vector<std::string>{"new"});
#endif
}

TEST_F(Store, LargeScriptIsNotReadAgainWhileUnchanged) {
    auto model = sampleCollection();
    model.root.requests[0].preRequestScript = "// " + std::string(std::size_t{100} * 1024, 'x');
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    storage::SaveCache cache;
    ASSERT_TRUE(storage::saveCollection(dir, model, &cache).ok);
    const auto again = storage::saveCollection(dir, model, &cache);
    ASSERT_TRUE(again.ok) << again.error;
    EXPECT_TRUE(again.written.empty());
    EXPECT_EQ(cache.filesReadLastSave(), 0U);
}

TEST_F(Store, LargeHandFormattedFileIsKeptAfterForget) {
    auto model = sampleCollection();
    model.root.requests[0].request.body = {
        core::BodyKind::Raw, std::string(std::size_t{100} * 1024, 'x'), "text/plain", {}, {}};
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    ASSERT_TRUE(storage::saveCollection(dir, model).ok);
    const auto file = dir / "health.request.yaml";
    const std::string handFormatted = "# my notes\n" + slurp(file);
    spit(file, handFormatted);
    storage::SaveCache cache;
    for (int round = 0; round < 3; ++round) {
        if (round == 2) {
            cache.forget(file); // read again; the canonical form is reused for the same bytes
        }
        const auto r = storage::saveCollection(dir, model, &cache);
        ASSERT_TRUE(r.ok) << r.error;
        EXPECT_TRUE(r.written.empty()) << round;
        EXPECT_EQ(slurp(file), handFormatted) << round;
        if (round == 1) {
            EXPECT_EQ(cache.filesReadLastSave(), 0U); // the stamps match: nothing is read
        }
    }
    EXPECT_EQ(cache.filesReadLastSave(), 1U);
}

namespace {

/// A collection `x` with folder `pets` (display name Pets) holding folder `cats`.
core::Collection petsCollection() {
    core::Collection c;
    c.name = "x";
    core::Folder cats;
    cats.slug = "cats";
    cats.name = "Cats";
    core::Folder pets;
    pets.slug = "pets";
    pets.name = "Pets";
    pets.folders = {cats};
    pets.order = {"cats"};
    c.root.folders = {pets};
    c.root.order = {"pets"};
    return c;
}

std::string slurpText(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

} // namespace

TEST_F(Store, FolderVariablesRoundTrip) {
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    auto c = petsCollection();
    c.root.folders[0].variables = {{"pets:last_id", "1", false}, {"token", "", true}};
    c.root.folders[0].folders[0].variables = {{"cats:last_id", "", false}};
    const auto saved = storage::saveCollection(dir, c);
    ASSERT_TRUE(saved.ok) << saved.error;
    core::LocalState local;
    local.folders["pets"] = {{"token", "s"}};
    local.folders["pets/cats"] = {{"cats:last_id", "9"}, {"made", "m"}};
    ASSERT_TRUE(storage::saveLocal(dir, local).ok);
    EXPECT_TRUE(fs::exists(dir / "pets" / "folder.local.yaml"));
    EXPECT_TRUE(fs::exists(dir / "pets" / "cats" / "folder.local.yaml"));
    EXPECT_EQ(slurpText(dir / "pets" / "folder.yaml").find("\"s\""), std::string::npos);
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_EQ(loaded.collection->root.folders[0].variables, c.root.folders[0].variables);
    EXPECT_EQ(loaded.collection->root.folders[0].folders[0].variables,
              c.root.folders[0].folders[0].variables);
    EXPECT_EQ(loaded.local.folders, local.folders);
}

TEST_F(Store, FolderYamlWithoutVariablesUnchanged) {
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    const auto c = petsCollection();
    ASSERT_TRUE(storage::saveCollection(dir, c).ok);
    EXPECT_EQ(slurpText(dir / "pets" / "folder.yaml").find("variables"), std::string::npos);
}

TEST_F(Store, BadFolderVariableNameRefusesLoad) {
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    ASSERT_TRUE(storage::saveCollection(dir, petsCollection()).ok);
    spit(dir / "pets" / "folder.yaml",
         "version: 1\nname: Pets\nvariables:\n  - name: petId\norder:\n  - cats\n");
    spit(dir / "pets" / "cats" / "folder.local.yaml", "version: 1\nvalues:\n  Bad: v\n");
    const auto loaded = storage::loadCollection(dir);
    EXPECT_FALSE(loaded.collection);
    EXPECT_EQ(loaded.error, std::string(kSnakeCasePrefix) +
                                "petId (pets/folder.yaml), Bad (pets/cats/folder.local.yaml)");
}

TEST_F(Store, BrokenFolderLocalIsKept) {
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    ASSERT_TRUE(storage::saveCollection(dir, petsCollection()).ok);
    spit(dir / "pets" / "folder.local.yaml", "values: [oops\n");
    const auto loaded = storage::loadCollection(dir);
    ASSERT_TRUE(loaded.collection) << loaded.error;
    ASSERT_EQ(loaded.warnings.size(), 1U);
    EXPECT_EQ(loaded.warnings[0].rfind("Skipped pets/folder.local.yaml", 0), 0U)
        << loaded.warnings[0];
    core::LocalState local;
    local.folders["pets"] = {{"x", "1"}};
    EXPECT_FALSE(storage::saveLocal(dir, local).ok);
    EXPECT_EQ(slurpText(dir / "pets" / "folder.local.yaml"), "values: [oops\n");
}

TEST_F(Store, FolderLocalNotWrittenIntoMissingFolder) {
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    core::LocalState local;
    local.folders["gone"] = {{"x", "1"}};
    storage::saveLocal(dir, local);
    EXPECT_FALSE(fs::exists(dir / "gone"));
}

TEST_F(Store, DeleteFolderRemovesItsLocalFile) {
    ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    ASSERT_TRUE(storage::saveCollection(dir, petsCollection()).ok);
    core::LocalState local;
    local.folders["pets"] = {{"x", "1"}};
    ASSERT_TRUE(storage::saveLocal(dir, local).ok);
    const auto removed = storage::removeItemFiles(dir, {"pets"}, true);
    EXPECT_TRUE(removed.ok) << removed.error;
    EXPECT_FALSE(fs::exists(dir / "pets"));
}
