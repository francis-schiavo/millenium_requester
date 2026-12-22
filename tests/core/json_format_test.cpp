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
