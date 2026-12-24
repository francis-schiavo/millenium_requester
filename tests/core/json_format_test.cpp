#include <cstddef>
#include <gtest/gtest.h>
#include <mr/core/json_format.h>
#include <string>

using namespace mr::core;

TEST(JsonFormat, IndentsAndKeepsKeyOrder) {
    EXPECT_EQ(prettyPrintJson(R"({"z":1,"a":[true,null]})"),
              "{\n  \"z\": 1,\n  \"a\": [\n    true,\n    null\n  ]\n}");
}

TEST(JsonFormat, InvalidJsonGivesNullopt) { EXPECT_FALSE(prettyPrintJson("{oops").has_value()); }

TEST(JsonFormat, OverLimitGivesNullopt) {
    std::string big = "\"" + std::string(kMaxPrettyPrintBytes, 'a') + "\"";
    EXPECT_FALSE(prettyPrintJson(big).has_value());
}

namespace {
std::string nestedArrays(std::size_t depth) {
    return std::string(depth, '[') + std::string(depth, ']');
}
std::string nestedObjects(std::size_t depth) {
    std::string text;
    for (std::size_t i = 0; i < depth; ++i) {
        text += R"({"a":)";
    }
    text += "1";
    text += std::string(depth, '}');
    return text;
}
} // namespace

TEST(JsonFormat, NestingWithinCountsOutsideStrings) {
    EXPECT_TRUE(jsonNestingWithin("", 0));
    EXPECT_TRUE(jsonNestingWithin("1", 0));
    EXPECT_FALSE(jsonNestingWithin("[]", 0));
    EXPECT_TRUE(jsonNestingWithin("[]", 1));
    EXPECT_TRUE(jsonNestingWithin(nestedArrays(64), 64));
    EXPECT_FALSE(jsonNestingWithin(nestedArrays(65), 64));
    EXPECT_TRUE(jsonNestingWithin(nestedObjects(64), 64));
    EXPECT_FALSE(jsonNestingWithin(nestedObjects(65), 64));
    // Brackets inside strings, escaped quotes included, do not count.
    EXPECT_TRUE(jsonNestingWithin(R"(["[[[[", "\"[[[[", "\\"])", 1));
    EXPECT_FALSE(jsonNestingWithin(R"(["\\", [[]]])", 2));
    // Siblings do not add up.
    EXPECT_TRUE(jsonNestingWithin("[[],[],{},[[]]]", 3));
    // Unbalanced closers do not go below zero.
    EXPECT_FALSE(jsonNestingWithin("]]]][[", 1));
}

TEST(JsonFormat, DeeplyNestedGivesNullopt) {
    static_assert(kMaxJsonDepth == 256);
    EXPECT_FALSE(prettyPrintJson(nestedArrays(100000)).has_value());
    EXPECT_FALSE(prettyPrintJson(nestedObjects(100000)).has_value());
    EXPECT_FALSE(prettyPrintJson(nestedArrays(kMaxJsonDepth + 1)).has_value());
    EXPECT_TRUE(prettyPrintJson(nestedArrays(kMaxJsonDepth)).has_value());
}
