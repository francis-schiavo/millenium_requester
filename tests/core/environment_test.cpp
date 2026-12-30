#include <algorithm>
#include <chrono>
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

TEST(Environment, OrphanLocalValuesResolve) {
    const auto c = sample();
    LocalState local;
    local.collection["ghost"] = "boo";
    EXPECT_EQ(buildScopes(c, nullptr, local, {}).lookup("ghost"), "boo");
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

TEST(Environment, FirstDeclarationWinsEvenWithoutValue) {
    Collection c;
    c.variables = {{"a", "", true}, {"a", "x", false}};
    const auto values = scopeValues(c, nullptr, {}, {});
    EXPECT_FALSE(values.collection.contains("a"));
    bool found = false;
    for (const auto& variable : listVariables(c, nullptr, {}, {})) {
        if (variable.name == "a") {
            found = true;
            EXPECT_TRUE(variable.source.secret);
        }
    }
    EXPECT_TRUE(found);
}

TEST(Environment, EntriesOfFirstDeclarationWins) {
    // `entriesOf` decides what a scope provides; each public caller shows its rule directly.
    Collection c;
    c.variables = {{"a", "", true}, {"a", "second", false}, {"b", "b1", false}, {"b", "b2", false}};
    LocalState local;
    local.collection["a"] = "mine";  // current value of the first (secret) declaration
    local.collection["z"] = "extra"; // a name no declaration has: local only
    const auto values = scopeValues(c, nullptr, local, {});
    EXPECT_EQ(values.collection.size(), 3U);
    EXPECT_EQ(values.collection.at("a"), "mine");
    EXPECT_EQ(values.collection.at("b"), "b1");
    EXPECT_EQ(values.collection.at("z"), "extra");
    const auto a = describeVariable("a", c, nullptr, local, {});
    ASSERT_TRUE(a);
    EXPECT_TRUE(a->secret);
    EXPECT_EQ(a->value, "mine");
    EXPECT_EQ(a->scope, "Collection");
    const auto z = describeVariable("z", c, nullptr, local, {});
    ASSERT_TRUE(z);
    EXPECT_FALSE(z->secret);
    EXPECT_EQ(z->scope, "Collection (local only)");
    const auto list = listVariables(c, nullptr, local, {});
    ASSERT_EQ(list.size(), 3U);
    EXPECT_EQ(std::ranges::count(list, std::string("a"), &NamedVariable::name), 1);
    // Without the current value the secret first declaration provides nothing, and the second
    // declaration does not stand in for it.
    EXPECT_FALSE(scopeValues(c, nullptr, {}, {}).collection.contains("a"));
    EXPECT_FALSE(describeVariable("a", c, nullptr, {}, {}));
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

namespace {

Collection fullSample() {
    Collection c;
    c.name = "c";
    c.variables = {{"a", "ca", false}, {"s", "", true}, {"e", "ce", false}};
    c.environments = {{"dev", "Dev", {{"a", "ea", false}, {"tok", "", true}, {"b", "eb", false}}}};
    return c;
}

} // namespace

TEST(Environment, ScopeValuesMatchBuildScopes) {
    const auto c = fullSample();
    const std::string dev = "dev";
    LocalState local;
    local.collection = {{"e", ""}, {"s", "sec"}};
    local.environments["dev"] = {{"b", ""}, {"extra", "x"}};
    Globals g;
    g.variables = {{"a", "ga", false}, {"gs", "", true}, {"g", "gv", false}};
    g.current = {{"g", "gcur"}};
    for (const std::string* env : {&dev, static_cast<const std::string*>(nullptr)}) {
        const auto scopes = buildScopes(c, env, local, g, {{"a", "loc"}});
        auto values = scopeValues(c, env, local, g);
        EXPECT_EQ(values.environment.has_value(), env != nullptr);
        values.local = {{"a", "loc"}};
        const auto viaValues = toScopes(values);
        for (const char* name : {"a", "s", "e", "tok", "b", "extra", "gs", "g", "nope"}) {
            EXPECT_EQ(scopes.lookup(name), viaValues.lookup(name)) << name;
        }
    }
    const auto values = scopeValues(c, &dev, local, g);
    EXPECT_EQ(values.collection.at("e"), "");
    EXPECT_EQ(values.collection.at("s"), "sec");
    EXPECT_FALSE(values.environment->contains("tok"));
    EXPECT_EQ(values.environment->at("b"), "");
    EXPECT_EQ(values.globals.at("g"), "gcur");
    EXPECT_FALSE(values.globals.contains("gs"));
}

TEST(Environment, LocalOnlyValuesResolve) {
    auto c = sample();
    const std::string dev = "dev";
    LocalState local;
    local.collection = {{"onlyc", "1"}};
    local.environments["dev"] = {{"onlye", "2"}};
    Globals g;
    g.current = {{"onlyg", "3"}};
    const auto scopes = buildScopes(c, &dev, local, g);
    EXPECT_EQ(scopes.lookup("onlyc"), "1");
    EXPECT_EQ(scopes.lookup("onlye"), "2");
    EXPECT_EQ(scopes.lookup("onlyg"), "3");
    EXPECT_EQ(describeVariable("onlyc", c, &dev, local, g)->scope, "Collection (local only)");
    EXPECT_EQ(describeVariable("onlye", c, &dev, local, g)->scope, "Environment: Dev (local only)");
    EXPECT_EQ(describeVariable("onlyg", c, &dev, local, g)->scope, "Globals (local only)");
    EXPECT_EQ(describeVariable("onlyg", c, &dev, local, g)->value, "3");
    EXPECT_TRUE(missingSecrets(c, &dev, local, g, {"onlyc"}).empty());
    // A declared name is not local-only.
    local.collection["x"] = "cur";
    EXPECT_EQ(describeVariable("x", c, nullptr, local, g)->scope, "Collection");
}

TEST(Environment, ApplyEditSetAndUnset) {
    auto c = fullSample();
    const std::string dev = "dev";
    LocalState local;
    Globals g;
    g.variables = {{"a", "ga", false}};
    auto values = scopeValues(c, &dev, local, g);
    applyEdit(values, {EditScope::Environment, "b", "new", {}}, c, &dev, local, g);
    EXPECT_EQ(toScopes(values).lookup("b"), "new");
    applyEdit(values, {EditScope::Environment, "b", std::nullopt, {}}, c, &dev, local, g);
    EXPECT_EQ(toScopes(values).lookup("b"), "eb");
    applyEdit(values, {EditScope::Environment, "tok", "t", {}}, c, &dev, local, g);
    EXPECT_EQ(toScopes(values).lookup("tok"), "t");
    applyEdit(values, {EditScope::Environment, "tok", std::nullopt, {}}, c, &dev, local, g);
    EXPECT_FALSE(toScopes(values).lookup("tok"));
    applyEdit(values, {EditScope::Collection, "undeclared", "u", {}}, c, &dev, local, g);
    EXPECT_EQ(toScopes(values).lookup("undeclared"), "u");
    applyEdit(values, {EditScope::Collection, "undeclared", std::nullopt, {}}, c, &dev, local, g);
    EXPECT_FALSE(toScopes(values).lookup("undeclared"));
    applyEdit(values, {EditScope::Globals, "a", "", {}}, c, &dev, local, g);
    EXPECT_EQ(values.globals.at("a"), "");
    applyEdit(values, {EditScope::Globals, "a", std::nullopt, {}}, c, &dev, local, g);
    EXPECT_EQ(values.globals.at("a"), "ga");
    // No active environment: environment edits are ignored.
    auto none = scopeValues(c, nullptr, local, g);
    applyEdit(none, {EditScope::Environment, "b", "z", {}}, c, nullptr, local, g);
    EXPECT_FALSE(none.environment);
}

TEST(Environment, ListVariablesPrecedenceAndOnce) {
    Collection c;
    c.name = "c";
    c.variables = {{"shared", "c", false}, {"cur", "stored", false}, {"tok", "", true}};
    c.environments = {{"dev", "Dev", {{"shared", "e", false}}}};
    Globals g;
    g.variables = {{"shared", "g", false}, {"only_g", "1", false}};
    LocalState local;
    local.collection["cur"] = "typed";
    local.collection["ghost"] = "x";
    const std::string dev = "dev";

    const auto list = listVariables(c, &dev, local, g);
    std::vector<std::string> names;
    for (const auto& v : list) {
        names.push_back(v.name);
    }
    EXPECT_EQ(names, (std::vector<std::string>{"cur", "ghost", "only_g", "shared", "tok"}));
    EXPECT_EQ(list[0].source, (VariableSource{"typed", "Collection", false}));
    EXPECT_EQ(list[1].source, (VariableSource{"x", "Collection (local only)", false}));
    EXPECT_EQ(list[2].source, (VariableSource{"1", "Globals", false}));
    EXPECT_EQ(list[3].source, (VariableSource{"e", "Environment: Dev", false}));
    EXPECT_EQ(list[4].source, (VariableSource{"", "", true}));

    const auto none = listVariables(c, nullptr, local, g);
    ASSERT_EQ(none.size(), 5U);
    EXPECT_EQ(none[0].source, (VariableSource{"typed", "Collection", false}));
    EXPECT_EQ(none[1].source, (VariableSource{"x", "Collection (local only)", false}));
    EXPECT_EQ(none[2].source, (VariableSource{"1", "Globals", false}));
    EXPECT_EQ(none[3].source, (VariableSource{"c", "Collection", false}));
    EXPECT_EQ(none[4].source, (VariableSource{"", "", true}));
}

TEST(Environment, ListVariablesNeverReturnsSecretValue) {
    Collection c;
    c.variables = {{"tok", "", true}};
    LocalState local;
    local.collection["tok"] = "hunter2";
    const auto list = listVariables(c, nullptr, local, {});
    ASSERT_EQ(list.size(), 1U);
    EXPECT_EQ(list[0].source, (VariableSource{"", "Collection", true}));
}

TEST(Environment, ListVariablesIsFastWithManyNames) {
    Collection c;
    Globals g;
    for (int i = 0; i < 2000; ++i) {
        c.variables.push_back({"c_" + std::to_string(i), "v", false});
        g.variables.push_back({"g_" + std::to_string(i), "v", false});
    }
    const auto start = std::chrono::steady_clock::now();
    const auto list = listVariables(c, nullptr, {}, g);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_EQ(list.size(), 4000U);
    EXPECT_LT(elapsed, std::chrono::milliseconds(500));
}

namespace {

/// `sample()` plus folders v1 › categories, each declaring `x`.
Collection withFolders() {
    Collection c = sample();
    Folder inner;
    inner.slug = "categories";
    inner.name = "Categories";
    inner.variables = {{"x", "inner", false}};
    Folder outer;
    outer.slug = "v1";
    outer.name = "v1";
    outer.variables = {{"x", "outer", false}, {"y", "outer_y", false}, {"key", "", true}};
    outer.folders = {inner};
    c.root.folders = {outer};
    return c;
}

const ItemPath kInner{"v1", "categories"};
const ItemPath kOuter{"v1"};

} // namespace

TEST(Environment, FolderBeatsEnvironment) {
    const auto c = withFolders();
    const std::string dev = "dev";
    EXPECT_EQ(buildScopes(c, &dev, {}, {}, {}, kOuter).lookup("x"), "outer");
    EXPECT_EQ(buildScopes(c, &dev, {}, {}, {}, kOuter).lookup("y"), "outer_y");
    // Script-local still wins.
    EXPECT_EQ(buildScopes(c, &dev, {}, {}, {{"x", "local"}}, kOuter).lookup("x"), "local");
}

TEST(Environment, InnerFolderBeatsOuter) {
    const auto c = withFolders();
    EXPECT_EQ(buildScopes(c, nullptr, {}, {}, {}, kInner).lookup("x"), "inner");
    EXPECT_EQ(buildScopes(c, nullptr, {}, {}, {}, kInner).lookup("y"), "outer_y");
    LocalState local;
    local.folders["v1"] = {{"x", "outer_current"}};
    EXPECT_EQ(buildScopes(c, nullptr, local, {}, {}, kOuter).lookup("x"), "outer_current");
    EXPECT_EQ(buildScopes(c, nullptr, local, {}, {}, kInner).lookup("x"), "inner");
    const ScopeValues values = scopeValues(c, nullptr, local, {}, kInner);
    ASSERT_EQ(values.folders.size(), 2U);
    EXPECT_EQ(values.folders[0].path, kOuter);
    EXPECT_EQ(values.folders[0].name, "v1");
    EXPECT_EQ(values.folders[1].path, kInner);
    EXPECT_EQ(values.folders[1].values.at("x"), "inner");
    EXPECT_EQ(values.folders[0].declared, (std::vector<std::string>{"x", "y", "key"}));
}

TEST(Environment, FolderLocalOnlyValue) {
    const auto c = withFolders();
    LocalState local;
    local.folders["v1/categories"] = {{"z", "made"}};
    EXPECT_EQ(buildScopes(c, nullptr, local, {}, {}, kInner).lookup("z"), "made");
    const auto source = describeVariable("z", c, nullptr, local, {}, kInner);
    ASSERT_TRUE(source);
    EXPECT_EQ(source->scope, "Folder: Categories (local only)");
    const ScopeValues values = scopeValues(c, nullptr, local, {}, kInner);
    EXPECT_EQ(values.folders[1].localOnly, std::vector<std::string>{"z"});
}

TEST(Environment, DescribeFolderLabel) {
    const auto c = withFolders();
    const auto source = describeVariable("y", c, nullptr, {}, {}, kInner);
    ASSERT_TRUE(source);
    EXPECT_EQ(source->scope, "Folder: v1");
    EXPECT_EQ(source->value, "outer_y");
}

TEST(Environment, ListIncludesFolder) {
    const auto c = withFolders();
    const auto list = listVariables(c, nullptr, {}, {}, kInner);
    const auto x = std::ranges::find(list, "x", &NamedVariable::name);
    ASSERT_NE(x, list.end());
    EXPECT_EQ(x->source.scope, "Folder: Categories");
    EXPECT_NE(std::ranges::find(list, "key", &NamedVariable::name), list.end());
}

TEST(Environment, MissingFolderSecret) {
    const auto c = withFolders();
    EXPECT_EQ(missingSecrets(c, nullptr, {}, {}, {"key"}, kInner), std::vector<std::string>{"key"});
    EXPECT_TRUE(missingSecrets(c, nullptr, {}, {}, {"key"}).empty());
    LocalState local;
    local.folders["v1"] = {{"key", "s"}};
    EXPECT_TRUE(missingSecrets(c, nullptr, local, {}, {"key"}, kInner).empty());
}

TEST(Environment, ApplyEditFolder) {
    const auto c = withFolders();
    ScopeValues values = scopeValues(c, nullptr, {}, {}, kInner);
    applyEdit(values, {EditScope::Folder, "x", "new", kOuter}, c, nullptr, {}, {}, kInner);
    EXPECT_EQ(values.folders[0].values.at("x"), "new");
    applyEdit(values, {EditScope::Folder, "x", std::nullopt, kOuter}, c, nullptr, {}, {}, kInner);
    EXPECT_EQ(values.folders[0].values.at("x"), "outer");
    applyEdit(values, {EditScope::Folder, "w", "1", kInner}, c, nullptr, {}, {}, kInner);
    EXPECT_EQ(values.folders[1].values.at("w"), "1");
}

TEST(Environment, NoFolderPathIgnoresFolders) {
    const auto c = withFolders();
    EXPECT_EQ(buildScopes(c, nullptr, {}, {}).lookup("x"), "c");
    EXPECT_TRUE(scopeValues(c, nullptr, {}, {}).folders.empty());
    EXPECT_EQ(folderKey({"v1", "categories"}), "v1/categories");
    EXPECT_EQ(folderKey({}), "");
}
