#include "mcp_test_support.h"
#include "mr/storage/store.h"

#include <QElapsedTimer>
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>

namespace {

using mr::mcp::test::Harness;
using mr::mcp::test::pathOf;
using nlohmann::json;

class CheckTools : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        dir = tmp.path() + "/pets";
        ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), "Pets").ok);
        h = std::make_unique<Harness>(dir, tmp.path() + "/settings.ini");
        h->ok("set_variable", {{"scope", "collection"}, {"name", "token"}, {"value", "stored"}});
    }

    QTemporaryDir tmp;
    QString dir;
    std::unique_ptr<Harness> h;
};

} // namespace

TEST_F(CheckTools, SyntaxErrorHasLine) {
    json r = h->ok("check_script", {{"kind", "pre"}, {"text", "const a = 1;\nconst = ;\n"}});
    EXPECT_EQ(r["ok"], false);
    EXPECT_EQ(r["error"]["line"], 2);
    EXPECT_FALSE(r["error"]["message"].get<std::string>().empty());
}

TEST_F(CheckTools, TestsRunAgainstSample) {
    json r = h->ok(
        "check_script",
        {{"kind", "tests"},
         {"text", "test('created', () => expect(res.status).toBe(201));\n"
                  "test('id', () => expect(res.json().id).toBe(7));\n"
                  "console.log('seen', res.headers.get('x-a'));\n"},
         {"response", {{"status", 201}, {"headers", {{"X-A", "1"}}}, {"body", {{"id", 7}}}}}});
    EXPECT_EQ(r["ok"], true);
    ASSERT_EQ(r["tests"].size(), 2U);
    EXPECT_EQ(r["tests"][0]["name"], "created");
    EXPECT_EQ(r["tests"][0]["passed"], true);
    EXPECT_EQ(r["tests"][1]["passed"], true);
    EXPECT_EQ(r["console"][0]["text"], "seen 1");
    json d = h->ok("check_script",
                   {{"kind", "tests"}, {"text", "test('s', () => expect(res.status).toBe(200));"}});
    EXPECT_EQ(d["tests"][0]["passed"], true);
}

TEST_F(CheckTools, NoCollectionValuesVisible) {
    json r = h->ok("check_script",
                   {{"kind", "pre"},
                    {"text", "console.log(String(collection.get('token')), env.get('given'));"},
                    {"variables", {{"given", "x"}}}});
    ASSERT_EQ(r["console"].size(), 1U) << r.dump();
    EXPECT_EQ(r["console"][0]["text"], "undefined x");
}

TEST_F(CheckTools, RunawayStopsAtLimit) {
    h->settings.setValue("scripts/timeLimitMs", 1000);
    QElapsedTimer t;
    t.start();
    json r = h->ok("check_script", {{"kind", "pre"}, {"text", "while (true) {}"}});
    EXPECT_EQ(r["ok"], false);
    EXPECT_LT(t.elapsed(), 4000);
    EXPECT_EQ(h->error("check_script", {{"kind", "x"}, {"text", ""}}),
              R"("kind" must be "pre" or "tests")");
}
