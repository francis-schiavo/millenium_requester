#include "spec_internal.h"
#include "yaml_json.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <mr/openapi/spec.h>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#ifdef __linux__
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
using mr::openapi::Json;
using mr::openapi::LoadLimits;
using mr::openapi::Problem;

fs::path fixture(const std::string& relative) { return fs::path(MR_OPENAPI_FIXTURES) / relative; }

/// A fresh temporary directory removed on destruction.
class TempDir {
  public:
    TempDir() {
        static int counter = 0;
        path_ = fs::temp_directory_path() /
                ("mr_openapi_test_" +
                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
                 std::to_string(++counter));
        fs::create_directories(path_);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    const fs::path& path() const { return path_; }

  private:
    fs::path path_;
};

void writeFile(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out << text;
}

const char* const kTooLarge =
    "The document is too large or too deeply nested (more than 2,000,000 values)";
const char* const kHeader = "openapi: 3.0.0\ninfo: {title: T, version: \"1\"}\npaths: {}\n";

/// A node `{"$ref": ref}` as written in the main file.
Json refNode(const std::string& ref) {
    Json node = Json::object();
    node["$ref"] = ref;
    return node;
}

bool anyMessage(const std::vector<Problem>& problems, const std::string& message) {
    for (const auto& p : problems) {
        if (p.message == message) {
            return true;
        }
    }
    return false;
}

TEST(Spec, LoadsYaml30AndJson31) {
    const auto yaml = mr::openapi::loadSpec(fixture("petstore-30.yaml"));
    ASSERT_TRUE(yaml.spec.has_value()) << yaml.error;
    EXPECT_EQ(yaml.spec->version, "3.0.3");
    EXPECT_EQ(yaml.spec->mainFile, "petstore-30.yaml");
    EXPECT_TRUE(yaml.warnings.empty());

    const auto json = mr::openapi::loadSpec(fixture("petstore-31.json"));
    ASSERT_TRUE(json.spec.has_value()) << json.error;
    EXPECT_EQ(json.spec->version, "3.1.0");
    const Json& paths = json.spec->files.at("petstore-31.json")["paths"];
    std::vector<std::string> keys;
    for (const auto& [key, value] : paths.items()) {
        keys.push_back(key);
    }
    EXPECT_EQ(keys, (std::vector<std::string>{"/zebras", "/ants"})); // file order, not sorted
}

TEST(Spec, ScalarTypesSurvive) {
    const auto result = mr::openapi::loadSpec(fixture("hostile/scalars.yaml"));
    ASSERT_TRUE(result.spec.has_value()) << result.error;
    const Json& v = result.spec->files.at("scalars.yaml")["x-values"];
    EXPECT_TRUE(v["quoted"].is_string());
    EXPECT_EQ(v["quoted"], "012");
    EXPECT_EQ(v["single"], "12");
    ASSERT_TRUE(v["octalish"].is_number_integer());
    EXPECT_EQ(v["octalish"], 12);
    EXPECT_EQ(v["yes"], true);
    EXPECT_EQ(v["no"], false);
    EXPECT_TRUE(v["nothing"].is_null());
    EXPECT_TRUE(v["tilde"].is_null());
    ASSERT_TRUE(v["float"].is_number_float());
    EXPECT_DOUBLE_EQ(v["float"].get<double>(), 1.5);
    EXPECT_EQ(v["neg"], -7);
    EXPECT_EQ(v["hex"], 31);
    EXPECT_EQ(v["text"], "hello");
    EXPECT_EQ(v["tagged"], "12");
    EXPECT_TRUE(v["block"].is_string());
}

TEST(Spec, SplitFileRefsResolve) {
    const auto result = mr::openapi::loadSpec(fixture("split/main.yaml"));
    ASSERT_TRUE(result.spec.has_value()) << result.error;
    const auto& spec = *result.spec;
    EXPECT_EQ(spec.files.size(), 2U);
    EXPECT_TRUE(spec.files.count("schemas/pet.yaml") == 1);
    const Json& ref = spec.files.at("main.yaml")["paths"]["/pets"]["get"]["responses"]["200"]
                                                ["content"]["application/json"]["schema"];
    std::vector<Problem> warnings;
    const auto pet = mr::openapi::resolve(spec, ref, "main.yaml", warnings);
    ASSERT_NE(pet.node, nullptr);
    EXPECT_EQ(pet.file, "schemas/pet.yaml");
    EXPECT_EQ((*pet.node)["type"], "object");
    // Back to the main file from the split file, through "../main.yaml#/components/schemas/Id".
    const auto id = mr::openapi::resolve(spec, (*pet.node)["properties"]["id"], pet.file, warnings);
    ASSERT_NE(id.node, nullptr);
    EXPECT_EQ(id.file, "main.yaml");
    EXPECT_EQ((*id.node)["type"], "integer");
    EXPECT_TRUE(warnings.empty());
    // A node without $ref resolves to itself.
    const auto self = mr::openapi::resolve(spec, *pet.node, pet.file, warnings);
    EXPECT_EQ(self.node, pet.node);
}

TEST(Spec, RefOutsideFolderIsNotFollowed) {
    TempDir dir;
    // If any of these were parsed they would show up in `files`.
    writeFile(dir.path() / "outside.yaml", "poisoned: true\n");
    const fs::path absoluteTarget = dir.path() / "outside.yaml";
    writeFile(dir.path() / "spec" / "main.yaml",
              std::string(kHeader) + "x-a: {$ref: \"../outside.yaml\"}\n" + "x-b: {$ref: \"" +
                  absoluteTarget.generic_string() + "\"}\n" +
                  "x-c: {$ref: \"sub/../../outside.yaml#/poisoned\"}\n");
    const auto result = mr::openapi::loadSpec(dir.path() / "spec" / "main.yaml");
    ASSERT_TRUE(result.spec.has_value()) << result.error;
    EXPECT_EQ(result.spec->files.size(), 1U);
    EXPECT_TRUE(result.warnings.empty());

    std::vector<Problem> warnings;
    const Json& main = result.spec->files.at("main.yaml");
    EXPECT_EQ(mr::openapi::resolve(*result.spec, main["x-a"], "main.yaml", warnings).node, nullptr);
    EXPECT_EQ(mr::openapi::resolve(*result.spec, main["x-b"], "main.yaml", warnings).node, nullptr);
    EXPECT_EQ(mr::openapi::resolve(*result.spec, main["x-c"], "main.yaml", warnings).node, nullptr);
    ASSERT_EQ(warnings.size(), 3U);
    EXPECT_EQ(warnings[0].message,
              "$ref \"../outside.yaml\" points outside the folder of the spec; not followed");
    EXPECT_EQ(warnings[1].message, "$ref \"" + absoluteTarget.generic_string() +
                                       "\" points outside the folder of the spec; not followed");
    EXPECT_EQ(warnings[2].message, "$ref \"sub/../../outside.yaml#/poisoned\" points outside the "
                                   "folder of the spec; not followed");
}

#ifdef __linux__
TEST(Spec, SymlinkRefsAreNotFollowed) {
    if (geteuid() == 0) {
        GTEST_SKIP() << "root: symlink behaviour is the same, but keep the filesystem untouched";
    }
    TempDir dir;
    writeFile(dir.path() / "outside" / "secret.yaml", "poisoned: true\n");
    writeFile(dir.path() / "spec" / "real.yaml", "fine: true\n");
    std::error_code ec;
    fs::create_directory_symlink(dir.path() / "outside", dir.path() / "spec" / "linkdir", ec);
    if (ec) {
        GTEST_SKIP() << "cannot create symlinks here";
    }
    fs::create_symlink(dir.path() / "outside" / "secret.yaml", dir.path() / "spec" / "link.yaml",
                       ec);
    if (ec) {
        GTEST_SKIP() << "cannot create symlinks here";
    }
    fs::create_symlink(dir.path() / "spec" / "real.yaml", dir.path() / "spec" / "alias.yaml", ec);
    writeFile(dir.path() / "spec" / "main.yaml",
              std::string(kHeader) + "x-a: {$ref: \"linkdir/secret.yaml\"}\n" +
                  "x-b: {$ref: \"link.yaml\"}\n" + "x-c: {$ref: \"alias.yaml\"}\n" +
                  "x-d: {$ref: \"real.yaml\"}\n");
    const auto result = mr::openapi::loadSpec(dir.path() / "spec" / "main.yaml");
    ASSERT_TRUE(result.spec.has_value()) << result.error;
    EXPECT_EQ(result.spec->files.size(), 2U); // main.yaml and real.yaml only
    EXPECT_EQ(result.spec->files.count("real.yaml"), 1U);

    std::vector<Problem> warnings;
    const Json& main = result.spec->files.at("main.yaml");
    for (const char* key : {"x-a", "x-b", "x-c"}) {
        EXPECT_EQ(mr::openapi::resolve(*result.spec, main[key], "main.yaml", warnings).node,
                  nullptr)
            << key;
    }
    EXPECT_EQ(warnings.size(), 3U);
    EXPECT_NE(mr::openapi::resolve(*result.spec, main["x-d"], "main.yaml", warnings).node, nullptr);
}
#endif

TEST(Spec, UrlRefIsNotFollowed) {
    const auto result = mr::openapi::loadSpec(fixture("petstore-30.yaml"));
    ASSERT_TRUE(result.spec.has_value());
    std::vector<Problem> warnings;
    for (const char* url : {"https://example.com/schemas.yaml#/Pet", "http://127.0.0.1:9/x.yaml",
                            "file:///etc/passwd"}) {
        EXPECT_EQ(
            mr::openapi::resolve(*result.spec, refNode(url), "petstore-30.yaml", warnings).node,
            nullptr);
        EXPECT_TRUE(anyMessage(warnings, std::string("$ref \"") + url +
                                             "\" is a URL; only local files are followed"));
    }
    EXPECT_EQ(warnings.size(), 3U);
}

TEST(Spec, MissingTargetsAreNotFound) {
    const auto result = mr::openapi::loadSpec(fixture("petstore-30.yaml"));
    ASSERT_TRUE(result.spec.has_value());
    std::vector<Problem> warnings;
    EXPECT_EQ(mr::openapi::resolve(*result.spec, refNode("#/components/schemas/Nope"),
                                   "petstore-30.yaml", warnings)
                  .node,
              nullptr);
    EXPECT_EQ(
        mr::openapi::resolve(*result.spec, refNode("nofile.yaml"), "petstore-30.yaml", warnings)
            .node,
        nullptr);
    EXPECT_TRUE(anyMessage(warnings, "$ref \"#/components/schemas/Nope\" not found"));
    EXPECT_TRUE(anyMessage(warnings, "$ref \"nofile.yaml\" not found"));
    // Local pointers still work, including percent-encoded and ~-escaped segments.
    warnings.clear();
    const auto ok = mr::openapi::resolve(*result.spec, refNode("#/components/schemas/Pet"),
                                         "petstore-30.yaml", warnings);
    ASSERT_NE(ok.node, nullptr);
    EXPECT_EQ((*ok.node)["type"], "object");
    const auto path =
        mr::openapi::resolve(*result.spec, refNode("#/paths/~1pets"), "petstore-30.yaml", warnings);
    EXPECT_NE(path.node, nullptr);
    EXPECT_TRUE(warnings.empty());
}

TEST(Spec, RefCycleIsReported) {
    const auto result = mr::openapi::loadSpec(fixture("hostile/cycle.yaml"));
    ASSERT_TRUE(result.spec.has_value()) << result.error;
    const Json& a = result.spec->files.at("cycle.yaml")["components"]["schemas"]["A"];
    std::vector<Problem> warnings;
    const auto r = mr::openapi::resolve(*result.spec, a, "cycle.yaml", warnings);
    EXPECT_EQ(r.node, nullptr);
    ASSERT_EQ(warnings.size(), 1U);
    EXPECT_NE(warnings[0].message.find("is part of a cycle"), std::string::npos);
    EXPECT_EQ(warnings[0].message.rfind("$ref \"#/components/schemas/", 0), 0U);
}

TEST(Spec, LongRefChainStops) {
    std::string text = std::string(kHeader) + "components:\n  schemas:\n";
    for (int i = 0; i < 100; ++i) {
        text += "    S" + std::to_string(i) + ": {$ref: \"#/components/schemas/S" +
                std::to_string(i + 1) + "\"}\n";
    }
    text += "    S100: {type: string}\n";
    TempDir dir;
    writeFile(dir.path() / "main.yaml", text);
    const auto result = mr::openapi::loadSpec(dir.path() / "main.yaml");
    ASSERT_TRUE(result.spec.has_value());
    std::vector<Problem> warnings;
    EXPECT_EQ(mr::openapi::resolve(*result.spec, refNode("#/components/schemas/S0"), "main.yaml",
                                   warnings)
                  .node,
              nullptr);
    EXPECT_EQ(warnings.size(), 1U);
    EXPECT_NE(mr::openapi::resolve(*result.spec, refNode("#/components/schemas/S60"), "main.yaml",
                                   warnings)
                  .node,
              nullptr);
}

TEST(Spec, AliasBombIsRefused) {
    std::string text = std::string(kHeader) + "x-l0: &l0 [a, a, a, a, a, a, a, a, a]\n";
    for (int level = 1; level <= 8; ++level) {
        text += "x-l" + std::to_string(level) + ": &l" + std::to_string(level) + " [";
        for (int i = 0; i < 9; ++i) {
            text += std::string(i == 0 ? "" : ", ") + "*l" + std::to_string(level - 1);
        }
        text += "]\n";
    }
    TempDir dir;
    writeFile(dir.path() / "bomb.yaml", text);
    const auto start = std::chrono::steady_clock::now();
    const auto result = mr::openapi::loadSpec(dir.path() / "bomb.yaml");
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_FALSE(result.spec.has_value());
    EXPECT_EQ(result.error,
              "The document is too large or too deeply nested (more than 2,000,000 values)");
#ifdef NDEBUG
    EXPECT_LT(elapsed, std::chrono::seconds(2));
#else
    EXPECT_LT(elapsed, std::chrono::seconds(10)); // unoptimised nlohmann/json is about 10x slower
#endif
}

TEST(Spec, DeepNestingIsRefused) {
    std::string text = std::string(kHeader) + "x-deep: ";
    text += std::string(1000, '[') + std::string(1000, ']') + "\n";
    TempDir dir;
    writeFile(dir.path() / "deep.yaml", text);
    const auto result = mr::openapi::loadSpec(dir.path() / "deep.yaml");
    EXPECT_FALSE(result.spec.has_value());
    EXPECT_EQ(result.error, kTooLarge);
}

TEST(Spec, TwoHundredFiftyLevelsAreFineThreeHundredAreNot) {
    const auto nested = [](int levels) {
        std::string text = std::string(kHeader) + "x-deep: ";
        for (int i = 0; i < levels; ++i) {
            text += "{a: ";
        }
        return text + "1" + std::string(static_cast<std::size_t>(levels), '}') + "\n";
    };
    TempDir dir;
    writeFile(dir.path() / "fine.yaml", nested(250));
    EXPECT_TRUE(mr::openapi::loadSpec(dir.path() / "fine.yaml").spec.has_value());
    // 300 is below yaml-cpp's own limit (500): the 256-level limit refuses it.
    writeFile(dir.path() / "deep.yaml", nested(300));
    const auto deep = mr::openapi::loadSpec(dir.path() / "deep.yaml");
    EXPECT_FALSE(deep.spec.has_value());
    EXPECT_EQ(deep.error, kTooLarge);
}

TEST(Spec, HugeFileOfTinyScalarsIsRefusedQuicklyAndCheaply) {
    TempDir dir;
    {
        std::ofstream out(dir.path() / "huge.yaml", std::ios::binary);
        out << kHeader << "x-big: [";
        std::string line;
        for (int i = 0; i < 1 << 16; ++i) {
            line += "1,";
        }
        for (int i = 0; i < 400; ++i) { // 400 x 128 KB = 52 MB, 26M scalars
            out << line;
        }
        out << "1]\n";
    }
    ASSERT_GT(fs::file_size(dir.path() / "huge.yaml"), 50U * 1000 * 1000);
    ASSERT_LT(fs::file_size(dir.path() / "huge.yaml"), 64U * 1024 * 1024);
#ifdef __linux__
    rusage before{};
    getrusage(RUSAGE_SELF, &before);
#endif
    const auto start = std::chrono::steady_clock::now();
    const auto result = mr::openapi::loadSpec(dir.path() / "huge.yaml");
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_FALSE(result.spec.has_value());
    EXPECT_EQ(result.error, kTooLarge);
#ifdef NDEBUG
    EXPECT_LT(elapsed, std::chrono::seconds(5));
#else
    EXPECT_LT(elapsed, std::chrono::seconds(20));
#endif
#ifdef __linux__
    rusage after{};
    getrusage(RUSAGE_SELF, &after);
    EXPECT_LT(after.ru_maxrss - before.ru_maxrss, 1024L * 1024); // KB: under 1 GB more
#endif
}

TEST(Spec, LargeMappingsLoadInLinearTime) {
    TempDir dir;
    std::string yaml = std::string(kHeader) + "x-map:\n";
    std::string json = "{\"openapi\": \"3.1.0\", \"x-map\": {";
    for (int i = 0; i < 200000; ++i) {
        yaml += "  k" + std::to_string(i) + ": " + std::to_string(i) + "\n";
        json +=
            std::string(i == 0 ? "" : ",") + "\"k" + std::to_string(i) + "\":" + std::to_string(i);
    }
    json += "}}";
    writeFile(dir.path() / "map.yaml", yaml);
    writeFile(dir.path() / "map.json", json);
    for (const char* name : {"map.yaml", "map.json"}) {
        const auto start = std::chrono::steady_clock::now();
        const auto result = mr::openapi::loadSpec(dir.path() / name);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        ASSERT_TRUE(result.spec.has_value()) << result.error;
#ifdef NDEBUG
        EXPECT_LT(elapsed, std::chrono::seconds(5)) << name;
#else
        // A Debug build takes about 4.5 s per file alone on a loaded machine: twice the margin.
        EXPECT_LT(elapsed, std::chrono::seconds(10)) << name;
#endif
        const Json& map = result.spec->files.at(name)["x-map"];
        EXPECT_EQ(map.size(), 200000U);
        EXPECT_EQ(map["k199999"], 199999);
    }
}

TEST(Spec, AliasedLargeStringIsRefusedWithoutThrowing) {
    TempDir dir;
    {
        std::ofstream out(dir.path() / "str.yaml", std::ios::binary);
        out << kHeader << "x-s: &A \"" << std::string(8 * 1024 * 1024, 'a') << "\"\nx-list: [";
        for (int i = 0; i < 2000; ++i) {
            out << (i == 0 ? "" : ", ") << "*A";
        }
        out << "]\n";
    }
    const auto start = std::chrono::steady_clock::now();
    mr::openapi::LoadResult result;
    ASSERT_NO_THROW(result = mr::openapi::loadSpec(dir.path() / "str.yaml"));
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_FALSE(result.spec.has_value());
    EXPECT_EQ(result.error, "The document expands to more than 512 MB");
#ifdef NDEBUG
    EXPECT_LT(elapsed, std::chrono::seconds(5));
#else
    EXPECT_LT(elapsed, std::chrono::seconds(20));
#endif
}

TEST(Spec, MillionsOfValuesInMappingsStillLoad) {
    // 500k mappings of two keys: 1.5M values (keys are not counted), well under 2M.
    TempDir dir;
    {
        std::ofstream out(dir.path() / "many.yaml", std::ios::binary);
        out << kHeader << "x-list:\n";
        for (int i = 0; i < 500000; ++i) {
            out << "  - {a: 1, b: 2}\n";
        }
    }
    const auto result = mr::openapi::loadSpec(dir.path() / "many.yaml");
    ASSERT_TRUE(result.spec.has_value()) << result.error;
    EXPECT_EQ(result.spec->files.at("many.yaml")["x-list"].size(), 500000U);
}

TEST(Spec, CancelStopsLoading) {
    TempDir dir;
    writeFile(dir.path() / "small.yaml", kHeader);
    std::atomic<bool> cancel{true};
    LoadLimits limits;
    limits.cancel = &cancel;
    auto result = mr::openapi::loadSpec(dir.path() / "small.yaml", limits);
    EXPECT_FALSE(result.spec.has_value());
    EXPECT_EQ(result.error, "Cancelled");

    // Set while a large file is parsed: the load ends soon after, not when the parse is done.
    {
        std::ofstream out(dir.path() / "many.yaml", std::ios::binary);
        out << kHeader << "x-list:\n";
        for (int i = 0; i < 600000; ++i) {
            out << "  - {a: 1, b: 2}\n";
        }
    }
    cancel = false;
    std::chrono::steady_clock::time_point cancelledAt;
    std::thread canceller([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        cancelledAt = std::chrono::steady_clock::now();
        cancel = true;
    });
    result = mr::openapi::loadSpec(dir.path() / "many.yaml", limits);
    const auto done = std::chrono::steady_clock::now();
    canceller.join();
    EXPECT_FALSE(result.spec.has_value());
    EXPECT_EQ(result.error, "Cancelled");
    EXPECT_LT(done - cancelledAt, std::chrono::milliseconds(500));
}

TEST(Spec, DuplicateKeysLastWinsAndComplexKeysStayDistinct) {
    TempDir dir;
    writeFile(dir.path() / "d.yaml", std::string(kHeader) +
                                         "x-dup: {a: 1, b: 2, a: 3}\n"
                                         "x-complex: {? [1] : one, ? [2] : two}\n");
    const auto result = mr::openapi::loadSpec(dir.path() / "d.yaml");
    ASSERT_TRUE(result.spec.has_value()) << result.error;
    const Json& file = result.spec->files.at("d.yaml");
    EXPECT_EQ(file["x-dup"].size(), 2U);
    EXPECT_EQ(file["x-dup"]["a"], 3);
    EXPECT_EQ(file["x-complex"].size(), 2U);
}

TEST(Spec, TotalBytesLimitStopsLoadingFiles) {
    TempDir dir;
    writeFile(dir.path() / "a.yaml", "a: 1\n");
    writeFile(dir.path() / "b.yaml", "b: 1\n");
    writeFile(dir.path() / "main.yaml",
              std::string(kHeader) + "x-a: {$ref: \"a.yaml\"}\nx-b: {$ref: \"b.yaml\"}\n");
    LoadLimits limits;
    limits.maxTotalBytes = fs::file_size(dir.path() / "main.yaml") + 8;
    const auto result = mr::openapi::loadSpec(dir.path() / "main.yaml", limits);
    ASSERT_TRUE(result.spec.has_value());
    EXPECT_EQ(result.spec->files.size(), 2U);
    EXPECT_TRUE(
        anyMessage(result.warnings, "The spec and its referenced files are larger than 256 MB"));
}

TEST(Spec, OversizedFileIsRefused) {
    LoadLimits limits;
    limits.maxFileBytes = 1024;
    TempDir dir;
    writeFile(dir.path() / "big.yaml",
              std::string(kHeader) + "x-pad: \"" + std::string(2000, 'a') + "\"\n");
    const auto result = mr::openapi::loadSpec(dir.path() / "big.yaml", limits);
    EXPECT_FALSE(result.spec.has_value());
    EXPECT_EQ(result.error, "The file is larger than 64 MB");
}

TEST(Spec, Swagger2IsRefused) {
    const auto result = mr::openapi::loadSpec(fixture("hostile/swagger2.yaml"));
    EXPECT_FALSE(result.spec.has_value());
    EXPECT_EQ(result.error, "Swagger 2.0 is not supported; convert the file to OpenAPI 3 first");
}

TEST(Spec, InvalidYamlIsReported) {
    const auto result = mr::openapi::loadSpec(fixture("hostile/invalid.yaml"));
    EXPECT_FALSE(result.spec.has_value());
    EXPECT_EQ(result.error.rfind("Not valid YAML or JSON: ", 0), 0U) << result.error;
    EXPECT_GT(result.error.size(), std::string("Not valid YAML or JSON: ").size());
}

TEST(Spec, NotOpenApiAndUnsupportedVersion) {
    TempDir dir;
    writeFile(dir.path() / "a.yaml", "title: nope\n");
    EXPECT_EQ(mr::openapi::loadSpec(dir.path() / "a.yaml").error,
              "Not an OpenAPI 3.0 or 3.1 document (no \"openapi\" field)");
    writeFile(dir.path() / "list.yaml", "- a\n- b\n");
    EXPECT_EQ(mr::openapi::loadSpec(dir.path() / "list.yaml").error,
              "Not an OpenAPI 3.0 or 3.1 document (no \"openapi\" field)");
    writeFile(dir.path() / "b.yaml", "openapi: 4.0.0\n");
    EXPECT_EQ(mr::openapi::loadSpec(dir.path() / "b.yaml").error,
              "OpenAPI 4.0.0 is not supported (only 3.0 and 3.1)");
    writeFile(dir.path() / "c.yaml", "openapi: 3.0\ninfo: {}\n"); // unquoted: a YAML float
    const auto c = mr::openapi::loadSpec(dir.path() / "c.yaml");
    ASSERT_TRUE(c.spec.has_value()) << c.error;
    EXPECT_EQ(c.spec->version, "3.0");
    EXPECT_FALSE(mr::openapi::loadSpec(dir.path() / "missing.yaml").spec.has_value());
}

TEST(Spec, UnloadableReferencedFileIsAWarning) {
    TempDir dir;
    writeFile(dir.path() / "bad.yaml", "a: [unclosed\n");
    writeFile(dir.path() / "main.yaml", std::string(kHeader) + "x-a: {$ref: \"bad.yaml#/a\"}\n");
    const auto result = mr::openapi::loadSpec(dir.path() / "main.yaml");
    ASSERT_TRUE(result.spec.has_value());
    ASSERT_EQ(result.warnings.size(), 1U);
    EXPECT_EQ(result.warnings[0].where, "main.yaml#/x-a");
    EXPECT_NE(result.warnings[0].message.find("Not valid YAML or JSON: "), std::string::npos);
}

TEST(Spec, MaxFilesLimitIsAWarning) {
    TempDir dir;
    std::string main = std::string(kHeader);
    for (int i = 0; i < 5; ++i) {
        writeFile(dir.path() / ("f" + std::to_string(i) + ".yaml"), "a: 1\n");
        main += "x-" + std::to_string(i) + ": {$ref: \"f" + std::to_string(i) + ".yaml\"}\n";
    }
    writeFile(dir.path() / "main.yaml", main);
    LoadLimits limits;
    limits.maxFiles = 3;
    const auto result = mr::openapi::loadSpec(dir.path() / "main.yaml", limits);
    ASSERT_TRUE(result.spec.has_value());
    EXPECT_EQ(result.spec->files.size(), 3U);
    EXPECT_EQ(result.warnings.size(), 1U);
}

TEST(Spec, UnquotedThreePointTenIsRefused) {
    TempDir dir;
    writeFile(dir.path() / "a.yaml",
              "openapi: 3.10\ninfo: {title: T, version: \"1\"}\npaths: {}\n");
    const auto bad = mr::openapi::loadSpec(dir.path() / "a.yaml");
    EXPECT_FALSE(bad.spec.has_value());
    EXPECT_EQ(bad.error, "OpenAPI 3.10 is not supported (only 3.0 and 3.1)");
    writeFile(dir.path() / "b.yaml", "openapi: 3.1\ninfo: {title: T, version: \"1\"}\npaths: {}\n");
    const auto good = mr::openapi::loadSpec(dir.path() / "b.yaml");
    ASSERT_TRUE(good.spec.has_value()) << good.error;
    EXPECT_EQ(good.spec->version, "3.1");
}

TEST(Spec, ExpandLimitMessageUsesTheLimit) {
    const LoadLimits defaults;
    EXPECT_EQ(mr::openapi::detail::expandLimitMessage(defaults.maxExpandedBytes),
              "The document expands to more than " +
                  std::to_string(defaults.maxExpandedBytes / (1024 * 1024)) + " MB");
    TempDir dir;
    writeFile(dir.path() / "s.yaml", std::string(kHeader) + "x-s: &A \"" +
                                         std::string(1024 * 1024, 'a') + "\"\nx-l: [*A, *A, *A]\n");
    LoadLimits limits;
    limits.maxExpandedBytes = 2ULL * 1024 * 1024;
    const auto result = mr::openapi::loadSpec(dir.path() / "s.yaml", limits);
    EXPECT_FALSE(result.spec.has_value());
    EXPECT_EQ(result.error, "The document expands to more than 2 MB");
}

TEST(Spec, AliasAsMappingKey) {
    TempDir dir;
    writeFile(dir.path() / "k.yaml", std::string(kHeader) + "x-k: {&A a: 1, *A : 2}\n");
    const auto result = mr::openapi::loadSpec(dir.path() / "k.yaml");
    ASSERT_TRUE(result.spec.has_value()) << result.error;
    const Json& k = result.spec->files.at("k.yaml").at("x-k");
    EXPECT_EQ(k.size(), 2U);
    EXPECT_EQ(k.at("a"), 1);
    EXPECT_EQ(k.at("<complex key 1>"), 2);
}

TEST(Spec, EachRefCostsOneSafeKey) {
    TempDir dir;
    writeFile(dir.path() / "a.yaml", "a: 1\n");
    writeFile(dir.path() / "b.yaml", "b: 1\n");
    writeFile(dir.path() / "main.yaml", std::string(kHeader) +
                                            "x-1: {$ref: \"a.yaml\"}\nx-2: {$ref: \"./a.yaml\"}\n"
                                            "x-3: {$ref: \"b.yaml\"}\nx-4: {$ref: \"./b.yaml\"}\n"
                                            "x-5: {$ref: \"sub/../a.yaml#/a\"}\n");
    mr::openapi::detail::safeKeyCalls = 0;
    const auto result = mr::openapi::loadSpec(dir.path() / "main.yaml");
    ASSERT_TRUE(result.spec.has_value()) << result.error;
    EXPECT_EQ(result.spec->files.size(), 3U);
    EXPECT_EQ(mr::openapi::detail::safeKeyCalls.load(), 5U);
    std::vector<Problem> warnings;
    const Json& main = result.spec->files.at("main.yaml");
    for (const char* key : {"x-1", "x-2", "x-3", "x-4", "x-5"}) {
        EXPECT_NE(mr::openapi::resolve(*result.spec, main[key], "main.yaml", warnings).node,
                  nullptr);
    }
    EXPECT_EQ(mr::openapi::detail::safeKeyCalls.load(), 5U); // resolve reuses the loaded keys
}

#ifdef _WIN32
TEST(Spec, CaseOnlyDifferentRefsLoadOnce) {
    TempDir dir;
    writeFile(dir.path() / "A.yaml", "a: 1\n");
    writeFile(dir.path() / "main.yaml",
              std::string(kHeader) + "x-1: {$ref: \"./A.yaml\"}\nx-2: {$ref: \"./a.yaml\"}\n");
    const auto result = mr::openapi::loadSpec(dir.path() / "main.yaml");
    ASSERT_TRUE(result.spec.has_value()) << result.error;
    EXPECT_EQ(result.spec->files.size(), 2U);
}
#endif

} // namespace

TEST(Spec, RefsDifferingInCaseLoadOnceAndWarnAsWritten) {
    TempDir dir;
    writeFile(dir.path() / "Parts.yaml", "a: {$ref: \"#/missing\"}\nb: 1\n");
    writeFile(dir.path() / "main.yaml", std::string(kHeader) + "x-1: {$ref: \"Parts.yaml#/b\"}\n"
                                                               "x-2: {$ref: \"parts.yaml#/a\"}\n");
    mr::openapi::detail::foldCaseForTesting = true;
    const auto result = mr::openapi::loadSpec(dir.path() / "main.yaml");
    mr::openapi::detail::foldCaseForTesting = false;
    ASSERT_TRUE(result.spec.has_value()) << result.error;
    EXPECT_TRUE(result.warnings.empty());
    // One file for both spellings, read under the name the first $ref wrote.
    ASSERT_EQ(result.spec->files.size(), 2U);
    EXPECT_EQ(mr::openapi::writtenName(*result.spec, "parts.yaml"), "Parts.yaml");
    const Json& main = result.spec->files.at("main.yaml");
    std::vector<Problem> warnings;
    EXPECT_NE(mr::openapi::resolve(*result.spec, main.at("x-1"), "main.yaml", warnings).node,
              nullptr);
    EXPECT_TRUE(warnings.empty());
    // A broken ref inside the file: the warning names it as written, not by its folded key.
    EXPECT_EQ(mr::openapi::resolve(*result.spec, main.at("x-2"), "main.yaml", warnings).node,
              nullptr);
    ASSERT_EQ(warnings.size(), 1U);
    EXPECT_EQ(warnings[0].where, "Parts.yaml");
}
