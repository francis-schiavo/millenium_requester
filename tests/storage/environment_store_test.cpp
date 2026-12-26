#include "store_internal.h"

#include <algorithm>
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

core::Variable var(std::string name, std::string value, bool secret = false) {
    return core::Variable{.name = std::move(name), .value = std::move(value), .secret = secret};
}

core::Environment env(std::string slug, std::string name, std::vector<core::Variable> vars) {
    return core::Environment{
        .slug = std::move(slug), .name = std::move(name), .variables = std::move(vars)};
}

bool contains(const std::vector<std::string>& v, const std::string& s) {
    return std::ranges::find(v, s) != v.end();
}

class EnvironmentStore : public ::testing::Test {
  protected:
    void SetUp() override {
        std::random_device rd;
        dir = fs::temp_directory_path() / ("mr-envstore-test-" + std::to_string(rd()));
        ASSERT_TRUE(storage::createCollection(dir, "x").ok);
    }
    void TearDown() override {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    storage::LoadResult load() const { return storage::loadCollection(dir); }
    fs::path dir;
};

} // namespace

TEST_F(EnvironmentStore, CollectionVariablesRoundTrip) {
    core::Collection c;
    c.name = "x";
    c.variables = {var("host", "example.com"), var("empty", ""), var("token", "", true),
                   var("multi", "a\nb\n")};
    ASSERT_TRUE(storage::saveCollection(dir, c).ok);
    const auto text = slurp(dir / "collection.yaml");
    EXPECT_NE(text.find("variables:"), std::string::npos);
    EXPECT_NE(text.find("secret: true"), std::string::npos);
    const auto loaded = load();
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_EQ(loaded.collection->variables, c.variables);
    EXPECT_TRUE(loaded.warnings.empty());
}

TEST_F(EnvironmentStore, EnvironmentFilesRoundTrip) {
    core::Collection c;
    c.name = "x";
    c.environments = {env("alpha", "alpha", {var("a", "1"), var("s", "", true)}),
                      env("prod", "Beta Prod", {var("host", "p.example")}), env("dev", "Zed", {})};
    ASSERT_TRUE(storage::saveCollection(dir, c).ok);
    EXPECT_TRUE(fs::exists(dir / "environments" / "prod.yaml"));
    const auto loaded = load();
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_EQ(loaded.collection->environments, c.environments); // sorted by name already
    // Display order is by name, case-insensitively, whatever the file names.
    spit(dir / "environments" / "b.yaml", "version: 1\nname: bravo\n");
    spit(dir / "environments" / "c.yaml", "version: 1\nname: Charlie\n");
    spit(dir / "environments" / "a.yaml", "version: 1\nname: ALPHA2\n");
    const auto again = load();
    ASSERT_TRUE(again.collection);
    std::vector<std::string> names;
    for (const auto& e : again.collection->environments) {
        names.push_back(e.name);
    }
    EXPECT_EQ(names, (std::vector<std::string>{"alpha", "ALPHA2", "Beta Prod", "bravo", "Charlie",
                                               "Zed"}));
}

TEST_F(EnvironmentStore, LocalFilesRoundTrip) {
    core::LocalState local;
    local.collection = {{"zeta", "1"}, {"alpha", ""}, {"with_space", "x: y"}};
    local.environments["prod"] = {{"token", "s3cret"}, {"b", ""}, {"a", "multi\nline"}};
    const auto saved = storage::saveLocal(dir, local);
    ASSERT_TRUE(saved.ok) << saved.error;
    const auto text = slurp(dir / "environments" / "prod.local.yaml");
    EXPECT_LT(text.find("a:"), text.find("b:"));
    EXPECT_LT(text.find("b:"), text.find("token:"));
    EXPECT_LT(slurp(dir / "collection.local.yaml").find("alpha"),
              slurp(dir / "collection.local.yaml").find("zeta"));
    const auto loaded = load();
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_EQ(loaded.local, local);
    EXPECT_EQ(loaded.local.collection.at("alpha"), "");
    // Unchanged state writes nothing.
    EXPECT_TRUE(storage::saveLocal(dir, local).written.empty());
}

TEST_F(EnvironmentStore, UnparsableLocalFileBetweenReadsIsKept) {
    core::LocalState local;
    local.collection = {{"token", "one"}};
    ASSERT_TRUE(storage::saveLocal(dir, local).ok);
    const auto file = dir / "collection.local.yaml";
    const std::string broken = "{not yaml";
    storage::detail::setBeforeCompareHookForTesting([&](const fs::path& f) {
        if (f.filename() == "collection.local.yaml") {
            spit(f, broken);
        }
    });
    local.collection["token"] = "two";
    const auto saved = storage::saveLocal(dir, local);
    storage::detail::setBeforeCompareHookForTesting({});
    EXPECT_EQ(slurp(file), broken);
    EXPECT_FALSE(saved.ok);
    EXPECT_TRUE(saved.written.empty());
    ASSERT_EQ(saved.skipped.size(), 1U);
    EXPECT_EQ(saved.skipped[0], fs::path("collection.local.yaml"));
}

TEST_F(EnvironmentStore, SaveLocalNeverCreatesEmptyFilesOrDeletes) {
    core::LocalState local;
    local.environments["ghost"] = {};
    ASSERT_TRUE(storage::saveLocal(dir, local).ok);
    EXPECT_FALSE(fs::exists(dir / "collection.local.yaml"));
    EXPECT_FALSE(fs::exists(dir / "environments"));
    local.environments["ghost"] = {{"k", "v"}};
    ASSERT_TRUE(storage::saveLocal(dir, local).ok);
    local.environments["ghost"] = {};
    ASSERT_TRUE(storage::saveLocal(dir, local).ok);
    ASSERT_TRUE(fs::exists(dir / "environments" / "ghost.local.yaml"));
    EXPECT_EQ(load().local.environments.at("ghost").size(), 0U);
}

TEST_F(EnvironmentStore, OrphanLocalValuesAreKept) {
    spit(dir / "environments" / "dev.yaml", "version: 1\nname: Dev\nvariables:\n  - name: a\n");
    spit(dir / "environments" / "dev.local.yaml", "version: 1\nvalues:\n  old: 1\n  a: x\n");
    spit(dir / "environments" / "gone.local.yaml", "version: 1\nvalues:\n  k: v\n");
    auto loaded = load();
    ASSERT_TRUE(loaded.collection) << loaded.error;
    ASSERT_EQ(loaded.collection->environments.size(), 1U);
    EXPECT_EQ(loaded.local.environments.at("dev").at("old"), "1");
    EXPECT_EQ(loaded.local.environments.at("gone").at("k"), "v");
    // The orphan resolves as a local-only variable (Plan 5).
    const std::string devSlug = "dev";
    const core::Globals noGlobals;
    EXPECT_EQ(
        core::buildScopes(*loaded.collection, &devSlug, loaded.local, noGlobals).lookup("old"),
        "1");
    loaded.local.environments["dev"]["a"] = "changed";
    ASSERT_TRUE(storage::saveLocal(dir, loaded.local).ok);
    const auto again = load();
    EXPECT_EQ(again.local.environments.at("dev").at("old"), "1");
    EXPECT_EQ(again.local.environments.at("dev").at("a"), "changed");
    EXPECT_EQ(slurp(dir / "environments" / "gone.local.yaml"), "version: 1\nvalues:\n  k: v\n");
}

TEST_F(EnvironmentStore, BrokenEnvironmentFileIsKeptAndReported) {
    const std::string broken = "name: [unclosed\n  - : :\n";
    spit(dir / "environments" / "bad.yaml", broken);
    spit(dir / "environments" / "good.yaml", "version: 1\nname: Good\n");
    spit(dir / "environments" / "bad2.local.yaml", "values: [1, 2]\n");
    auto loaded = load();
    ASSERT_TRUE(loaded.collection) << loaded.error;
    ASSERT_EQ(loaded.collection->environments.size(), 1U);
    EXPECT_EQ(loaded.collection->environments[0].slug, "good");
    EXPECT_TRUE(std::ranges::find(loaded.unreadable, fs::path("environments/bad.yaml")) !=
                loaded.unreadable.end());
    EXPECT_TRUE(std::ranges::find(loaded.unreadable, fs::path("environments/bad2.local.yaml")) !=
                loaded.unreadable.end());
    ASSERT_FALSE(loaded.warnings.empty());
    EXPECT_EQ(loaded.warnings[0].rfind("Skipped environments/bad", 0), 0U);
    // Saving the collection and the local state leaves the bytes alone.
    loaded.collection->environments.push_back(env("bad", "Bad", {var("x", "1")}));
    const auto saved = storage::saveCollection(dir, *loaded.collection);
    EXPECT_FALSE(saved.ok);
    EXPECT_EQ(slurp(dir / "environments" / "bad.yaml"), broken);
    core::LocalState local;
    local.environments["bad2"] = {{"k", "v"}};
    EXPECT_FALSE(storage::saveLocal(dir, local).ok);
    EXPECT_EQ(slurp(dir / "environments" / "bad2.local.yaml"), "values: [1, 2]\n");
}

TEST_F(EnvironmentStore, SecretStoredValueIsIgnored) {
    spit(dir / "environments" / "prod.yaml",
         "version: 1\nname: Prod\nvariables:\n  - name: token\n    value: leaked\n    secret: "
         "true\n  - name: host\n    value: h\n");
    spit(dir / "collection.yaml",
         "version: 1\nname: x\nvariables:\n  - name: key\n    value: oops\n    secret: true\n");
    auto loaded = load();
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_EQ(loaded.collection->environments[0].variables,
              (std::vector<core::Variable>{var("token", "", true), var("host", "h")}));
    EXPECT_EQ(loaded.collection->variables, (std::vector<core::Variable>{var("key", "", true)}));
    EXPECT_TRUE(contains(loaded.warnings,
                         "environments/prod.yaml: secret variable \"token\" has a value in a "
                         "tracked file; it was ignored"));
    EXPECT_TRUE(contains(loaded.warnings,
                         "collection.yaml: secret variable \"key\" has a value in a tracked "
                         "file; it was ignored"));
    EXPECT_TRUE(loaded.unreadable.empty());
    // Dropped on the next rewrite.
    loaded.collection->environments[0].variables.push_back(var("more", "1"));
    ASSERT_TRUE(storage::saveCollection(dir, *loaded.collection).ok);
    EXPECT_EQ(slurp(dir / "environments" / "prod.yaml").find("leaked"), std::string::npos);
}

TEST_F(EnvironmentStore, EnvironmentsNameIsReserved) {
    EXPECT_TRUE(contains(storage::namesInUse(dir), "environments"));
    core::Collection c;
    c.name = "x";
    ASSERT_TRUE(storage::saveCollection(dir, c).ok);
    EXPECT_FALSE(fs::exists(dir / "environments")); // nothing created for no environments
    EXPECT_TRUE(contains(storage::namesInUse(dir), "environments"));
    EXPECT_FALSE(contains(storage::namesInUse(dir / "sub"), "environments"));
    spit(dir / "environments" / "Dev.yaml", "version: 1\n");
    spit(dir / "environments" / "stage.local.yaml", "version: 1\n");
    spit(dir / "environments" / "notes.txt", "x");
    const auto used = storage::environmentNamesInUse(dir);
    EXPECT_TRUE(contains(used, "dev"));
    EXPECT_TRUE(contains(used, "stage"));
    EXPECT_TRUE(contains(used, "notes.txt"));
    EXPECT_TRUE(contains(used, "folder"));
}

TEST_F(EnvironmentStore, LegacyEnvironmentsFolderStillLoads) {
    spit(dir / "environments" / "folder.yaml", "name: Environments\norder:\n  - ping\n");
    spit(dir / "environments" / "ping.request.yaml", "name: Ping\nurl: http://x\n");
    spit(dir / "environments" / "other.yaml", "version: 1\nname: Other\n");
    const auto loaded = load();
    ASSERT_TRUE(loaded.collection) << loaded.error;
    ASSERT_EQ(loaded.collection->root.folders.size(), 1U);
    EXPECT_EQ(loaded.collection->root.folders[0].slug, "environments");
    EXPECT_EQ(loaded.collection->root.folders[0].requests.size(), 1U);
    EXPECT_TRUE(loaded.collection->environments.empty());
    // Environments cannot be saved into a user folder.
    auto c = *loaded.collection;
    c.environments.push_back(env("dev", "Dev", {}));
    EXPECT_FALSE(storage::saveCollection(dir, c).ok);
    EXPECT_FALSE(fs::exists(dir / "environments" / "dev.yaml"));
}

TEST_F(EnvironmentStore, OldCollectionsLoadUnchanged) {
    const std::string text = "version: 1\nname: Old\n# hand comment\norder:\n  - a\n";
    spit(dir / "collection.yaml", text);
    spit(dir / "a.request.yaml", "name: A\nurl: http://x\n");
    const auto loaded = load();
    ASSERT_TRUE(loaded.collection) << loaded.error;
    EXPECT_TRUE(loaded.collection->variables.empty());
    EXPECT_TRUE(loaded.collection->environments.empty());
    EXPECT_EQ(loaded.local, core::LocalState{});
    EXPECT_TRUE(loaded.warnings.empty());
    const auto saved = storage::saveCollection(dir, *loaded.collection);
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_TRUE(saved.written.empty());
    EXPECT_EQ(slurp(dir / "collection.yaml"), text);
}

TEST_F(EnvironmentStore, SaveCollectionNeverTouchesLocalFiles) {
    spit(dir / "environments" / "dev.local.yaml", "version: 1\nvalues:\n  k: v\n");
    spit(dir / "collection.local.yaml", "# mine\nvalues:\n  z: 1\n");
    auto loaded = load();
    ASSERT_TRUE(loaded.collection);
    loaded.collection->environments.push_back(env("dev", "Dev", {var("k", "stored")}));
    const auto saved = storage::saveCollection(dir, *loaded.collection);
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_EQ(saved.written, (std::vector<fs::path>{fs::path("environments/dev.yaml")}));
    EXPECT_EQ(slurp(dir / "collection.local.yaml"), "# mine\nvalues:\n  z: 1\n");
    EXPECT_EQ(slurp(dir / "environments" / "dev.local.yaml"), "version: 1\nvalues:\n  k: v\n");
}

TEST_F(EnvironmentStore, StrayLocalYamlDoesNotBlockSaves) {
    spit(dir / "environments" / ".local.yaml", "version: 1\nvalues:\n  k: v\n");
    spit(dir / "environments" / "dev.yaml", "name: Dev\n");
    auto loaded = load();
    ASSERT_TRUE(loaded.collection) << loaded.error;
    ASSERT_EQ(loaded.collection->environments.size(), 1U);
    EXPECT_EQ(loaded.collection->environments[0].slug, "dev");
    EXPECT_FALSE(loaded.warnings.empty());
    EXPECT_NE(loaded.warnings[0].find("environments/.local.yaml"), std::string::npos);
    EXPECT_TRUE(contains(
        [&] {
            std::vector<std::string> v;
            for (const auto& p : loaded.unreadable) {
                v.push_back(p.generic_string());
            }
            return v;
        }(),
        "environments/.local.yaml"));
    loaded.collection->environments.push_back(env("prod", "Prod", {var("a", "1")}));
    const auto saved = storage::saveCollection(dir, *loaded.collection);
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_TRUE(fs::exists(dir / "environments" / "prod.yaml"));
    EXPECT_EQ(slurp(dir / "environments" / ".local.yaml"), "version: 1\nvalues:\n  k: v\n");
}

TEST_F(EnvironmentStore, CaseClashSkipsOnlyClashingEnvironments) {
    spit(dir / "environments" / "Dev.yaml", "name: Big\n");
    spit(dir / "environments" / "dev.yaml", "name: Small\n");
    spit(dir / "environments" / "prod.yaml", "name: Prod\n");
    std::size_t files = 0;
    for ([[maybe_unused]] const auto& e : fs::directory_iterator(dir / "environments")) {
        ++files;
    }
    if (files != 3) {
        GTEST_SKIP() << "case-insensitive file system";
    }
    auto loaded = load();
    ASSERT_TRUE(loaded.collection) << loaded.error;
    ASSERT_EQ(loaded.collection->environments.size(), 1U);
    EXPECT_EQ(loaded.collection->environments[0].slug, "prod");
    EXPECT_EQ(loaded.unreadable.size(), 2U);
    EXPECT_EQ(loaded.warnings.size(), 2U);
    loaded.collection->environments[0].variables = {var("a", "1")};
    const auto saved = storage::saveCollection(dir, *loaded.collection);
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_NE(slurp(dir / "environments" / "prod.yaml").find("a"), std::string::npos);
    EXPECT_EQ(slurp(dir / "environments" / "Dev.yaml"), "name: Big\n");
    EXPECT_EQ(slurp(dir / "environments" / "dev.yaml"), "name: Small\n");
}

TEST_F(EnvironmentStore, SaveSkipsClashingEnvironmentsOfTheModel) {
    core::Collection c;
    c.name = "x";
    c.environments = {env("A", "A", {}), env("a", "a", {}), env("ok", "Ok", {})};
    const auto saved = storage::saveCollection(dir, c);
    EXPECT_FALSE(saved.ok);
    EXPECT_NE(saved.error.find("clash"), std::string::npos);
    EXPECT_TRUE(fs::exists(dir / "environments" / "ok.yaml"));
    EXPECT_FALSE(fs::exists(dir / "environments" / "A.yaml"));
    EXPECT_FALSE(fs::exists(dir / "environments" / "a.yaml"));
}

TEST_F(EnvironmentStore, SaveLocalRefusesCaseClashingStems) {
    core::LocalState local;
    local.environments["Dev"] = {{"k", "1"}};
    local.environments["dev"] = {{"k", "2"}};
    local.environments["prod"] = {{"k", "3"}};
    const auto saved = storage::saveLocal(dir, local);
    EXPECT_FALSE(saved.ok);
    EXPECT_NE(saved.error.find("clash"), std::string::npos);
    EXPECT_TRUE(fs::exists(dir / "environments" / "prod.local.yaml"));
    EXPECT_FALSE(fs::exists(dir / "environments" / "Dev.local.yaml"));
    EXPECT_FALSE(fs::exists(dir / "environments" / "dev.local.yaml"));
}

TEST_F(EnvironmentStore, RemoveEnvironmentFilesKeepsEverythingElse) {
    spit(dir / "environments" / "dev.yaml", "name: Dev\n");
    spit(dir / "environments" / "dev.local.yaml", "version: 1\nvalues:\n  k: v\n");
    spit(dir / "environments" / "dev.txt", "notes");
    spit(dir / "environments" / "prod.yaml", "name: Prod\n");
    const auto r = storage::removeEnvironmentFiles(dir, "dev");
    EXPECT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(fs::exists(dir / "environments" / "dev.yaml"));
    EXPECT_FALSE(fs::exists(dir / "environments" / "dev.local.yaml"));
    EXPECT_TRUE(fs::exists(dir / "environments" / "dev.txt"));
    EXPECT_TRUE(fs::exists(dir / "environments" / "prod.yaml"));
}

TEST_F(EnvironmentStore, RemoveEnvironmentFilesKeepsUnparseableFiles) {
    spit(dir / "environments" / "dev.yaml", "name: [broken\n");
    spit(dir / "environments" / "dev.local.yaml", "version: 1\nvalues:\n  k: v\n");
    const auto r = storage::removeEnvironmentFiles(dir, "dev");
    EXPECT_TRUE(fs::exists(dir / "environments" / "dev.yaml"));
    // The tracked file stays, so its current values must too.
    EXPECT_TRUE(fs::exists(dir / "environments" / "dev.local.yaml"));
    ASSERT_EQ(r.skipped.size(), 1U);
    EXPECT_EQ(r.skipped[0].generic_string(), "environments/dev.yaml");
    EXPECT_FALSE(storage::removeEnvironmentFiles(dir, "../x").ok);
}

TEST_F(EnvironmentStore, RenameEnvironmentOnDiskMovesBothFiles) {
    spit(dir / "environments" / "dev.yaml", "name: Dev\n");
    spit(dir / "environments" / "dev.local.yaml", "version: 1\nvalues:\n  k: v\n");
    const auto r = storage::renameEnvironmentOnDisk(dir, "dev", "staging");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(fs::exists(dir / "environments" / "dev.yaml"));
    EXPECT_FALSE(fs::exists(dir / "environments" / "dev.local.yaml"));
    EXPECT_EQ(slurp(dir / "environments" / "staging.yaml"), "name: Dev\n");
    EXPECT_EQ(slurp(dir / "environments" / "staging.local.yaml"), "version: 1\nvalues:\n  k: v\n");
}

TEST_F(EnvironmentStore, RenameEnvironmentOnDiskRefusesNamesInUse) {
    spit(dir / "environments" / "dev.yaml", "name: Dev\n");
    spit(dir / "environments" / "Notes.txt", "mine");
    spit(dir / "environments" / "prod.local.yaml", "version: 1\n");
    EXPECT_FALSE(storage::renameEnvironmentOnDisk(dir, "dev", "notes.txt").ok);
    EXPECT_FALSE(storage::renameEnvironmentOnDisk(dir, "dev", "PROD").ok);
    EXPECT_FALSE(storage::renameEnvironmentOnDisk(dir, "dev", "folder").ok);
    EXPECT_FALSE(storage::renameEnvironmentOnDisk(dir, "dev", "a/b").ok);
    EXPECT_TRUE(fs::exists(dir / "environments" / "dev.yaml"));
}

TEST_F(EnvironmentStore, RenameEnvironmentOnDiskAllowsCaseChange) {
    spit(dir / "environments" / "dev.yaml", "name: Dev\n");
    const auto r = storage::renameEnvironmentOnDisk(dir, "dev", "Dev");
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_TRUE(fs::exists(dir / "environments" / "Dev.yaml"));
}

TEST_F(EnvironmentStore, FailedTrackedDeleteKeepsLocalValues) {
    // A non-empty directory named dev.yaml cannot be deleted as a file.
    spit(dir / "environments" / "dev.yaml" / "inner.txt", "x");
    spit(dir / "environments" / "dev.local.yaml", "version: 1\nvalues:\n  k: v\n");
    const auto r = storage::removeEnvironmentFiles(dir, "dev");
    EXPECT_EQ(slurp(dir / "environments" / "dev.local.yaml"), "version: 1\nvalues:\n  k: v\n");
    EXPECT_FALSE(r.skipped.empty());
    EXPECT_TRUE(fs::exists(dir / "environments" / "dev.yaml" / "inner.txt"));
}

TEST_F(EnvironmentStore, SaveLocalIgnoresUnchangedUnreadableFiles) {
    spit(dir / "environments" / "dev.local.yaml", "values: [broken\n");
    core::LocalState local;
    local.environments["dev"] = {};
    local.environments["prod"] = {{"k", "1"}};
    local.collection = {{"c", "2"}};
    const auto saved = storage::saveLocal(dir, local);
    EXPECT_TRUE(saved.ok) << saved.error;
    EXPECT_TRUE(saved.skipped.empty());
    EXPECT_EQ(slurp(dir / "environments" / "dev.local.yaml"), "values: [broken\n");
    EXPECT_TRUE(fs::exists(dir / "environments" / "prod.local.yaml"));
    local.environments["dev"] = {{"k", "1"}};
    EXPECT_FALSE(storage::saveLocal(dir, local).ok);
    EXPECT_EQ(slurp(dir / "environments" / "dev.local.yaml"), "values: [broken\n");
}

TEST_F(EnvironmentStore, RenameErrorNamesTheInvalidSlug) {
    spit(dir / "environments" / "dev.yaml", "name: Dev\n");
    const auto r = storage::renameEnvironmentOnDisk(dir, "a/b", "ok");
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.error.find("a/b"), std::string::npos);
}

TEST_F(EnvironmentStore, CreatesGitignoreWhenMissing) {
    std::error_code ec;
    fs::remove(dir / ".gitignore", ec);
    core::LocalState local;
    local.collection = {{"k", "v"}};
    const auto saved = storage::saveLocal(dir, local);
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_EQ(slurp(dir / ".gitignore"), "*.local.yaml\n");
    EXPECT_TRUE(saved.warning.empty());
    EXPECT_TRUE(fs::exists(dir / "collection.local.yaml"));
}

TEST_F(EnvironmentStore, ExistingGitignoreIsNotEditedAndIsReported) {
    spit(dir / ".gitignore", "build/\n");
    core::LocalState local;
    local.environments["prod"] = {{"token", "s3cret"}};
    const auto saved = storage::saveLocal(dir, local);
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_EQ(slurp(dir / ".gitignore"), "build/\n");
    EXPECT_NE(saved.warning.find(".gitignore does not exclude *.local.yaml; current and secret "
                                 "values may be committed"),
              std::string::npos)
        << saved.warning;
    EXPECT_TRUE(fs::exists(dir / "environments" / "prod.local.yaml"));
}

TEST_F(EnvironmentStore, NegationAfterCoveringLineWarns) {
    for (const std::string text :
         {"*.local.yaml\n!*.local.yaml\n", "**/*.local.yaml\n!environments/prod.local.yaml\n"}) {
        spit(dir / ".gitignore", text);
        core::LocalState local;
        local.environments["prod"] = {{"token", "s3cret"}};
        const auto saved = storage::saveLocal(dir, local);
        ASSERT_TRUE(saved.ok) << saved.error;
        EXPECT_NE(saved.warning.find(".gitignore does not exclude *.local.yaml"), std::string::npos)
            << text;
        EXPECT_EQ(saved.warning.rfind(".gitignore: ", 0), 0U) << saved.warning;
        std::error_code ec;
        fs::remove(dir / "environments" / "prod.local.yaml", ec);
    }
    // A negation that comes first, or for another file, changes nothing.
    spit(dir / ".gitignore", "!*.local.yaml\n*.local.yaml\n!environments/dev.local.yaml\n");
    core::LocalState local;
    local.environments["prod"] = {{"token", "s3cret"}};
    const auto saved = storage::saveLocal(dir, local);
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_TRUE(saved.warning.empty()) << saved.warning;
}

TEST_F(EnvironmentStore, GitignoreWithPatternIsQuiet) {
    for (const std::string text : {"*.local.yaml\n", "build/\n**/*.local.yaml\n",
                                   "/collection.local.yaml\nenvironments/prod.local.yaml\n"}) {
        spit(dir / ".gitignore", text);
        std::error_code ec;
        fs::remove(dir / "collection.local.yaml", ec);
        fs::remove(dir / "environments" / "prod.local.yaml", ec);
        core::LocalState local;
        local.collection = {{"k", "v"}};
        local.environments["prod"] = {{"token", "s3cret"}};
        const auto saved = storage::saveLocal(dir, local);
        ASSERT_TRUE(saved.ok) << saved.error;
        EXPECT_TRUE(saved.warning.empty()) << text << saved.warning;
        EXPECT_EQ(slurp(dir / ".gitignore"), text);
    }
}
