#include <gtest/gtest.h>
#include <mr/openapi/examples.h>
#include <string>
#include <vector>

namespace {

using mr::openapi::ExampleLimits;
using mr::openapi::Json;
using mr::openapi::Problem;
using mr::openapi::Spec;

Spec specWith(const Json& root) {
    Spec spec;
    spec.mainFile = "main.json";
    spec.files["main.json"] = root;
    return spec;
}

Json gen(const Json& schema, const Json& root = Json::object(), const ExampleLimits& l = {},
         std::vector<Problem>* warnings = nullptr) {
    const Spec spec = specWith(root);
    std::vector<Problem> local;
    return mr::openapi::exampleForSchema(spec, schema, "main.json", warnings ? *warnings : local,
                                         l);
}

int depthOf(const Json& j) {
    int d = 0;
    if (j.is_structured()) {
        for (const auto& v : j) {
            d = std::max(d, depthOf(v));
        }
        return d + 1;
    }
    return 0;
}

TEST(Examples, PrefersExampleThenExamplesThenSchema) {
    const Spec spec = specWith(Json::object());
    std::vector<Problem> w;
    EXPECT_EQ(mr::openapi::exampleForMedia(
                  spec, Json::parse(R"({"example":{"a":1},"examples":{"x":{"value":2}}})"),
                  "main.json", w),
              Json::parse(R"({"a":1})"));
    EXPECT_EQ(
        mr::openapi::exampleForMedia(
            spec,
            Json::parse(
                R"({"examples":{"x":{"value":2},"y":{"value":3}},"schema":{"type":"string"}})"),
            "main.json", w),
        2);
    EXPECT_EQ(mr::openapi::exampleForMedia(spec, Json::parse(R"({"schema":{"type":"string"}})"),
                                           "main.json", w),
              "string");
    const Spec refs = specWith(Json::parse(R"({"ex":{"value":"v"}})"));
    EXPECT_EQ(mr::openapi::exampleForMedia(
                  refs, Json::parse(R"({"examples":{"x":{"$ref":"#/ex"}}})"), "main.json", w),
              "v");
    EXPECT_EQ(gen(Json::parse(R"({"type":"string","example":"e","default":"d"})")), "e");
    EXPECT_EQ(gen(Json::parse(R"({"type":"string","examples":["f"],"default":"d"})")), "f");
    EXPECT_EQ(gen(Json::parse(R"({"type":"string","default":"d","enum":["z"]})")), "d");
    EXPECT_EQ(gen(Json::parse(R"({"type":"string","const":"c","enum":["z"]})")), "c");
    EXPECT_EQ(gen(Json::parse(R"({"type":"string","enum":["z","y"]})")), "z");
}

TEST(Examples, TypesAndFormats) {
    EXPECT_EQ(gen(Json::parse(R"({"type":"string","format":"date-time"})")),
              "2024-01-01T00:00:00Z");
    EXPECT_EQ(gen(Json::parse(R"({"type":"string","format":"date"})")), "2024-01-01");
    EXPECT_EQ(gen(Json::parse(R"({"type":"string","format":"uuid"})")),
              "00000000-0000-0000-0000-000000000000");
    EXPECT_EQ(gen(Json::parse(R"({"type":"string","format":"email"})")), "user@example.com");
    EXPECT_EQ(gen(Json::parse(R"({"type":"string","format":"uri"})")), "https://example.com");
    EXPECT_EQ(gen(Json::parse(R"({"type":"string","format":"url"})")), "https://example.com");
    EXPECT_EQ(gen(Json::parse(R"({"type":"string","format":"binary"})")), "");
    EXPECT_EQ(gen(Json::parse(R"({"type":"string","format":"byte"})")), "");
    EXPECT_EQ(gen(Json::parse(R"({"type":"string"})")), "string");
    EXPECT_EQ(gen(Json::parse(R"({"type":"integer"})")), 0);
    EXPECT_TRUE(gen(Json::parse(R"({"type":"integer"})")).is_number_integer());
    EXPECT_EQ(gen(Json::parse(R"({"type":"number"})")), 0);
    EXPECT_EQ(gen(Json::parse(R"({"type":"boolean"})")), true);
    EXPECT_TRUE(gen(Json::parse(R"({"type":"null"})")).is_null());
    EXPECT_EQ(
        gen(Json::parse(
                R"({"type":"object","properties":{"b":{"type":"integer"},"a":{"type":"string"}}})"))
            .dump(),
        R"({"b":0,"a":"string"})");
    EXPECT_EQ(gen(Json::parse(R"({"type":"array","items":{"type":"boolean"}})")),
              Json::parse("[true]"));
    EXPECT_EQ(gen(Json::parse(R"({"properties":{"a":{"type":"integer"}}})")),
              Json::parse(R"({"a":0})"));
}

TEST(Examples, AllOfMergesOneOfTakesFirst) {
    const Json root = Json::parse(
        R"({"Base":{"type":"object","properties":{"id":{"type":"integer"},"name":{"type":"string"}}}})");
    EXPECT_EQ(
        gen(Json::parse(
                R"({"allOf":[{"$ref":"#/Base"},{"type":"object","properties":{"name":{"type":"integer"},"x":{"type":"boolean"}}}]})"),
            root)
            .dump(),
        R"({"id":0,"name":0,"x":true})");
    EXPECT_EQ(
        gen(Json::parse(R"({"allOf":[{"type":"string","format":"date"},{"type":"string"}]})")),
        "2024-01-01");
    EXPECT_EQ(gen(Json::parse(R"({"oneOf":[{"type":"integer"},{"type":"string"}]})")), 0);
    EXPECT_EQ(gen(Json::parse(R"({"anyOf":[{"type":"string"},{"type":"integer"}]})")), "string");
}

TEST(Examples, TypeArray31) {
    EXPECT_EQ(gen(Json::parse(R"({"type":["null","string"]})")), "string");
    EXPECT_EQ(gen(Json::parse(R"({"type":["integer","null"]})")), 0);
    EXPECT_TRUE(gen(Json::parse(R"({"type":["null"]})")).is_null());
}

TEST(Examples, RecursiveSchemaStopsAtDepth) {
    const Json root = Json::parse(
        R"({"Node":{"type":"object","properties":{"children":{"type":"array","items":{"$ref":"#/Node"}}}}})");
    std::vector<Problem> w;
    const Json out = gen(Json::parse(R"({"$ref":"#/Node"})"), root, {}, &w);
    EXPECT_LE(depthOf(out), 8);
    EXPECT_TRUE(w.empty());
    // Inline nesting beyond maxDepth is cut too.
    Json deep = Json::parse(R"({"type":"string"})");
    for (int i = 0; i < 200; ++i) {
        deep = Json{{"type", "array"}, {"items", deep}};
    }
    EXPECT_LE(depthOf(gen(deep)), 9);
    // A long allOf chain does not overflow the stack.
    Json chain = Json::parse(R"({"type":"string"})");
    for (int i = 0; i < 500; ++i) {
        chain = Json{{"allOf", Json::array({chain})}};
    }
    EXPECT_NO_THROW(gen(chain));
}

TEST(Examples, HugeSchemaIsCut) {
    Json props = Json::object();
    for (int i = 0; i < 20000; ++i) {
        props["p" + std::to_string(i)] = Json{{"type", "integer"}};
    }
    std::vector<Problem> w;
    const Json out = gen(Json{{"type", "object"}, {"properties", props}}, Json::object(), {}, &w);
    EXPECT_LE(out.size(), 10'000U);
    ASSERT_EQ(w.size(), 1U);
    EXPECT_EQ(w[0].message, "Example cut short at 10,000 values");
}

} // namespace
