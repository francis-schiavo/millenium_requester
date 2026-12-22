#include <gtest/gtest.h>
#include <mr/storage/format.h>

using namespace mr;
using core::BodyKind;

namespace {
core::RequestItem sample() {
    core::RequestItem item;
    item.slug = "create-pet";
    item.name = "Create pet";
    item.request.method = "POST";
    item.request.url = "https://example.com/pets?x={{id}}";
    item.request.headers = {{"Accept", "application/json", true}, {"X-Debug", "1: yes", false}};
    item.request.body = {BodyKind::Json, "{\n  \"a\": 1\n}", "application/json", {}, {}};
    return item;
}
} // namespace

TEST(Format, RequestRoundTripsExactly) {
    const auto item = sample();
    const auto parsed = storage::parseRequestYaml(storage::writeRequestYaml(item), item.slug);
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_EQ(*parsed.value, item);
}

TEST(Format, BodyTextRoundTripsVerbatim) {
    for (std::string text :
         {"line1\nline2", "no newline at end", "ends\n", "  leading spaces\n\ttab",
          "---\n# not a comment\n...", "unicode ✓ é", "", "\r\nwindows"}) {
        auto item = sample();
        item.request.body = {BodyKind::Raw, text, "text/plain", {}, {}};
        item.name = text;
        item.request.headers[0].value = text;
        const auto yaml = storage::writeRequestYaml(item);
        const auto parsed = storage::parseRequestYaml(yaml, item.slug);
        ASSERT_TRUE(parsed.value) << parsed.error << "\n" << yaml;
        EXPECT_EQ(parsed.value->request.body.text, text) << yaml;
        EXPECT_EQ(parsed.value->name, text) << yaml;
        EXPECT_EQ(parsed.value->request.headers[0].value, text) << yaml;
    }
}

TEST(Format, WriteIsDeterministicAndKeyOrdered) {
    const auto item = sample();
    const auto a = storage::writeRequestYaml(item);
    EXPECT_EQ(a, storage::writeRequestYaml(item));
    EXPECT_EQ(a.back(), '\n');
    EXPECT_EQ(a.find('\r'), std::string::npos);
    EXPECT_LT(a.find("name:"), a.find("method:"));
    EXPECT_LT(a.find("method:"), a.find("url:"));
    EXPECT_LT(a.find("url:"), a.find("headers:"));
    EXPECT_LT(a.find("headers:"), a.find("body:"));
}

TEST(Format, OmitsEmptyHeadersAndNoneBody) {
    core::RequestItem item;
    item.slug = "s";
    item.name = "S";
    item.request.url = "http://x";
    const auto yaml = storage::writeRequestYaml(item);
    EXPECT_EQ(yaml.find("headers"), std::string::npos);
    EXPECT_EQ(yaml.find("body"), std::string::npos);
}

TEST(Format, ParseDefaultsNameAndMethod) {
    const auto parsed = storage::parseRequestYaml("url: http://x\n", "s");
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_EQ(parsed.value->name, "s");
    EXPECT_EQ(parsed.value->slug, "s");
    EXPECT_EQ(parsed.value->request.method, "GET");
    EXPECT_EQ(parsed.value->request.url, "http://x");
}

TEST(Format, ParseReportsSyntaxErrorWithLine) {
    const auto parsed = storage::parseRequestYaml("name: [unclosed\n", "s");
    EXPECT_FALSE(parsed.value);
    EXPECT_NE(parsed.error.find("line"), std::string::npos) << parsed.error;
    EXPECT_EQ(parsed.error.find('\n'), std::string::npos);
}

TEST(Format, ParseRejectsWrongTypes) {
    for (const char* y : {"headers: 5\n", "name: [a]\n", "body: x\n", "body:\n  kind: weird\n",
                          "- a\n", "headers:\n  - 3\n"}) {
        const auto parsed = storage::parseRequestYaml(y, "s");
        EXPECT_FALSE(parsed.value) << y;
        EXPECT_FALSE(parsed.error.empty()) << y;
    }
    EXPECT_EQ(storage::parseRequestYaml("headers: 5\n", "s").error,
              "headers: expected a list (line 1)");
}

TEST(Format, HeaderEnabledDefaultsToTrue) {
    const auto parsed = storage::parseRequestYaml("headers:\n  - name: A\n    value: b\n", "s");
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_TRUE(parsed.value->request.headers.at(0).enabled);
}

TEST(Format, FolderAndCollectionRoundTrip) {
    core::Folder f;
    f.slug = "pets";
    f.name = "Pets: all";
    f.order = {"b", "a"};
    const auto pf = storage::parseFolderYaml(storage::writeFolderYaml(f), "pets");
    ASSERT_TRUE(pf.value) << pf.error;
    EXPECT_EQ(*pf.value, f);

    core::Folder empty;
    empty.slug = "e";
    empty.name = "E";
    EXPECT_EQ(storage::writeFolderYaml(empty).find("order"), std::string::npos);

    core::Collection c;
    c.name = "Pet store";
    c.root.order = {"pets", "x"};
    const auto yaml = storage::writeCollectionYaml(c);
    EXPECT_EQ(yaml.rfind("version: 1\n", 0), 0u);
    const auto pc = storage::parseCollectionYaml(yaml);
    ASSERT_TRUE(pc.value) << pc.error;
    EXPECT_EQ(*pc.value, c);
}

TEST(Format, RefusesNewerCollectionVersion) {
    const auto parsed = storage::parseCollectionYaml("version: 2\nname: x\n");
    EXPECT_FALSE(parsed.value);
    EXPECT_EQ(parsed.error, "This collection was saved by a newer version of Millenium Requester");
    const auto old = storage::parseCollectionYaml("name: x\n");
    ASSERT_TRUE(old.value) << old.error;
}

TEST(Format, JsonBodyIsWrittenAsLiteralBlock) {
    auto item = sample();
    item.request.body = {BodyKind::Json, "{\n  \"id\": 1\n}", "application/json", {}, {}};
    const auto yaml = storage::writeRequestYaml(item);
    EXPECT_NE(yaml.find("  text: |-\n"), std::string::npos) << yaml;
    EXPECT_NE(yaml.find("\n      \"id\": 1\n"), std::string::npos) << yaml;
    const auto parsed = storage::parseRequestYaml(yaml, item.slug);
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_EQ(parsed.value->request.body.text, item.request.body.text);
}

TEST(Format, KeywordLikeValuesRoundTrip) {
    for (std::string v : {"true",
                          "null",
                          "123",
                          "- x",
                          "a: b",
                          "#x",
                          " lead",
                          "trail ",
                          "",
                          "~",
                          "1.5",
                          "0x1F",
                          "yes",
                          "x #y",
                          "ends:",
                          "\"q\"",
                          "{{baseUrl}}/p",
                          "a\tb",
                          "\xEF\xBB\xBF"
                          "bom",
                          "x\ny\n\n\n",
                          "\n\nlead",
                          "a\n  \n",
                          "  a\n b",
                          "\n",
                          "tab\n\tx"}) {
        auto item = sample();
        item.name = v;
        item.request.url = v;
        item.request.headers[0].name = v;
        item.request.headers[0].value = v;
        item.request.body = {BodyKind::Raw, v, v, {}, {}};
        const auto yaml = storage::writeRequestYaml(item);
        const auto parsed = storage::parseRequestYaml(yaml, item.slug);
        ASSERT_TRUE(parsed.value) << parsed.error << "\n" << yaml;
        EXPECT_EQ(*parsed.value, item) << "value: [" << v << "]\n" << yaml;
    }
    core::Folder f;
    f.name = "true";
    f.order = {"123", "a b", "x: y"};
    const auto pf = storage::parseFolderYaml(storage::writeFolderYaml(f), "");
    ASSERT_TRUE(pf.value) << pf.error;
    EXPECT_EQ(pf.value->name, f.name);
    EXPECT_EQ(pf.value->order, f.order);
}

TEST(Format, NestedErrorNamesParentKeyAndLine) {
    const auto header = storage::parseRequestYaml(
        "name: x\nheaders:\n  - name: A\n  - name: [b]\n    value: v\n", "s");
    EXPECT_FALSE(header.value);
    EXPECT_EQ(header.error, "headers[1].name: expected text (line 4)");
    const auto enabled =
        storage::parseRequestYaml("headers:\n  - name: A\n    enabled: maybe\n", "s");
    EXPECT_EQ(enabled.error, "headers[0].enabled: expected true or false (line 3)");
    const auto body = storage::parseRequestYaml("url: x\nbody:\n  kind: weird\n", "s");
    EXPECT_EQ(body.error, "body.kind: expected none, json or raw (line 3)");
    const auto order = storage::parseFolderYaml("name: f\norder:\n  - a\n  - [b]\n", "f");
    EXPECT_EQ(order.error, "order[1]: expected text (line 4)");
}

TEST(Format, VersionEdgeCases) {
    const std::string notPositive = "version: expected a positive whole number";
    for (const char* v : {"0", "-1", "-5", "1.5", "abc", "[1]", "\"\"", "0000"}) {
        const auto parsed =
            storage::parseCollectionYaml(std::string("version: ") + v + "\nname: x\n");
        EXPECT_FALSE(parsed.value) << v;
        EXPECT_EQ(parsed.error, notPositive) << v;
    }
    const std::string newer = "This collection was saved by a newer version of Millenium Requester";
    for (const char* v : {"2", "999", "99999999999999999999999999", "000002"}) {
        const auto parsed =
            storage::parseCollectionYaml(std::string("version: ") + v + "\nname: x\n");
        EXPECT_FALSE(parsed.value) << v;
        EXPECT_EQ(parsed.error, newer) << v;
    }
    EXPECT_TRUE(storage::parseCollectionYaml("version: 1\nname: x\n").value);
    EXPECT_TRUE(storage::parseCollectionYaml("version: 01\nname: x\n").value);
}
