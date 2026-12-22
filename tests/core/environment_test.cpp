#include <algorithm>
#include <gtest/gtest.h>
#include <mr/core/collection.h>
#include <mr/core/environment.h>
#include <string>
#include <vector>

using namespace mr::core;

namespace {

Collection sample() {
    Collection c;
    c.name = "c";
    c.variables = {{"x", "c", false}};
    c.environments = {{"dev", "Dev", {{"x", "e", false}}}};
    return c;
}

Globals globalsWith(std::string value) {
    Globals g;
    g.variables = {{"x", std::move(value), false}};
    return g;
}

std::optional<std::string> lookupX(const Collection& c, const std::string* env,
                                   const LocalState& local, const Globals& g) {
    return buildScopes(c, env, local, g).lookup("x");
}

} // namespace

TEST(Environment, PrecedenceAndCurrentValues) {
    auto c = sample();
    const std::string dev = "dev";
    LocalState local;
    const auto g = globalsWith("g");
    EXPECT_EQ(lookupX(c, &dev, local, g), "e");
    c.environments[0].variables.clear();
    EXPECT_EQ(lookupX(c, &dev, local, g), "c");
    local.collection["x"] = "cc";
    EXPECT_EQ(lookupX(c, &dev, local, g), "cc");
    EXPECT_EQ(lookupX(c, nullptr, local, g), "cc");
    local.collection.clear();
    c.variables.clear();
    EXPECT_EQ(lookupX(c, nullptr, local, g), "g");
}

TEST(Environment, UnknownActiveEnvironmentIsIgnored) {
    const auto c = sample();
    const std::string gone = "gone";
    EXPECT_EQ(lookupX(c, &gone, {}, {}), "c");
}

TEST(Environment, EmptyCurrentValueWins) {
    Collection c;
    c.variables = {{"x", "abc", false}};
    LocalState local;
    local.collection["x"] = "";
    EXPECT_EQ(lookupX(c, nullptr, local, {}), "");
    const auto source = describeVariable("x", c, nullptr, local, {});
    ASSERT_TRUE(source);
    EXPECT_EQ(source->value, "");
}

TEST(Environment, OrphanLocalValuesAreUnused) {
    const auto c = sample();
    LocalState local;
    local.collection["ghost"] = "boo";
    EXPECT_FALSE(buildScopes(c, nullptr, local, {}).lookup("ghost"));
}

TEST(Environment, SecretWithoutCurrentIsAbsent) {
    Collection c;
    c.environments = {{"dev", "Dev", {{"token", "", true}, {"plain", "p", false}}}};
    const std::string dev = "dev";
    LocalState local;
    EXPECT_FALSE(buildScopes(c, &dev, local, {}).lookup("token"));
    const std::vector<std::string> unresolved{"token", "plain", "other"};
    EXPECT_EQ(missingSecrets(c, &dev, local, {}, unresolved), std::vector<std::string>{"token"});
    local.environments["dev"]["token"] = "s3";
    EXPECT_EQ(buildScopes(c, &dev, local, {}).lookup("token"), "s3");
    EXPECT_TRUE(missingSecrets(c, &dev, local, {}, {"token"}).empty());
}

TEST(Environment, ScriptLocalScopeIsHighest) {
    const auto c = sample();
    const std::string dev = "dev";
    const auto scopes = buildScopes(c, &dev, {}, globalsWith("g"), {{"x", "script"}});
    EXPECT_EQ(scopes.lookup("x"), "script");
}

TEST(Environment, FindPlaceholdersMatchesResolver) {
    const std::string text = "a{{x}}b{{ y }}{{}}{{{z}}}";
    const auto found = findPlaceholders(text);
    ASSERT_EQ(found.size(), 4U);
    EXPECT_EQ(found[0].name, "x");
    EXPECT_EQ(text.substr(found[0].begin, found[0].end - found[0].begin), "{{x}}");
    EXPECT_EQ(found[1].name, "y");
    EXPECT_EQ(text.substr(found[1].begin, found[1].end - found[1].begin), "{{ y }}");
    EXPECT_EQ(found[2].name, "");
    EXPECT_EQ(text.substr(found[2].begin, found[2].end - found[2].begin), "{{}}");
    EXPECT_EQ(found[3].name, "z");
    EXPECT_EQ(text.substr(found[3].begin, found[3].end - found[3].begin), "{{z}}");

    const std::vector<std::string> inputs = {"",        "plain",     "{{a}}{{b}}{{a}}", "{{ a b }}",
                                             "{{",      "{{a",       "{{{a}}}",         "{{{{a}}}}",
                                             "}}{{a}}", "{{\ta\t}}", "{{a}}}",          "x{{}}y"};
    for (const auto& input : inputs) {
        std::vector<std::string> names;
        for (const auto& p : findPlaceholders(input)) {
            if (std::ranges::find(names, p.name) == names.end()) {
                names.push_back(p.name);
            }
        }
        EXPECT_EQ(names, resolveVariables(input, VariableScopes{}).unresolved) << input;
    }
}

TEST(Environment, DescribeVariableNamesScope) {
    auto c = sample();
    const std::string dev = "dev";
    const auto g = globalsWith("g");
    auto source = describeVariable("x", c, &dev, {}, g);
    ASSERT_TRUE(source);
    EXPECT_EQ(source->scope, "Environment: Dev");
    EXPECT_EQ(source->value, "e");
    EXPECT_FALSE(source->secret);
    source = describeVariable("x", c, nullptr, {}, g);
    ASSERT_TRUE(source);
    EXPECT_EQ(source->scope, "Collection");
    c.variables.clear();
    source = describeVariable("x", c, nullptr, {}, g);
    ASSERT_TRUE(source);
    EXPECT_EQ(source->scope, "Globals");
    EXPECT_FALSE(describeVariable("nope", c, nullptr, {}, g));
}

TEST(Environment, SecretStoredValueIsNeverUsed) {
    Collection c;
    c.environments = {{"dev", "Dev", {{"token", "leak", true}}}};
    const std::string dev = "dev";
    EXPECT_FALSE(buildScopes(c, &dev, {}, {}).lookup("token"));
    EXPECT_EQ(missingSecrets(c, &dev, {}, {}, {"token"}), std::vector<std::string>{"token"});
    EXPECT_FALSE(describeVariable("token", c, &dev, {}, {}));
}

TEST(Environment, MixedSecretFlagsAcrossScopes) {
    Collection c;
    c.variables = {{"t", "c", false}};
    c.environments = {{"dev", "Dev", {{"t", "", true}}}};
    const std::string dev = "dev";
    EXPECT_EQ(buildScopes(c, &dev, {}, {}).lookup("t"), "c");
    const auto source = describeVariable("t", c, &dev, {}, {});
    ASSERT_TRUE(source);
    EXPECT_EQ(source->scope, "Collection");
    EXPECT_EQ(source->value, "c");
}

TEST(Environment, SecretWithoutValueFallsBackToLowerScopeAndIsNotMissing) {
    Collection c;
    c.variables = {{"t", "c", false}};
    c.environments = {{"dev", "Dev", {{"t", "", true}}}};
    const std::string dev = "dev";
    const auto resolved = resolveVariables("{{t}}", buildScopes(c, &dev, {}, {}));
    EXPECT_EQ(resolved.text, "c");
    EXPECT_TRUE(resolved.unresolved.empty());
    EXPECT_TRUE(missingSecrets(c, &dev, {}, {}, resolved.unresolved).empty());
    // A current value on this machine still wins over the lower scope.
    LocalState local;
    local.environments["dev"]["t"] = "mine";
    EXPECT_EQ(buildScopes(c, &dev, local, {}).lookup("t"), "mine");
}

TEST(Environment, DuplicateNamesFirstWins) {
    Collection c;
    c.variables = {{"x", "first", false}, {"x", "second", false}};
    EXPECT_EQ(buildScopes(c, nullptr, {}, {}).lookup("x"), "first");
    const auto source = describeVariable("x", c, nullptr, {}, {});
    ASSERT_TRUE(source);
    EXPECT_EQ(source->value, "first");
}

TEST(Environment, DescribeVariableMarksSecret) {
    Collection c;
    c.variables = {{"s", "", true}};
    LocalState local;
    local.collection["s"] = "shh";
    const auto source = describeVariable("s", c, nullptr, local, {});
    ASSERT_TRUE(source);
    EXPECT_TRUE(source->secret);
    EXPECT_EQ(source->value, "shh");
}
