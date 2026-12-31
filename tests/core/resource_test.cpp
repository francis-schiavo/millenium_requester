#include <cstddef>
#include <gtest/gtest.h>
#include <mr/core/collection.h>
#include <mr/core/environment.h>
#include <mr/core/model.h>
#include <mr/core/resource.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace mr::core;

namespace {

ResourceOptions opts(std::string path, std::string folder, std::string variable) {
    ResourceOptions o;
    o.path = std::move(path);
    o.folderName = std::move(folder);
    o.variable = std::move(variable);
    return o;
}

const RequestItem& request(const GeneratedResource& g, const std::string& slug) {
    for (const RequestItem& r : g.resource.requests) {
        if (r.slug == slug) {
            return r;
        }
    }
    throw std::runtime_error("no request " + slug);
}

constexpr const char* k2xx = "test('status is 2xx', () => {\n"
                             "  expect(res.status).toBeGreaterThanOrEqual(200);\n"
                             "  expect(res.status).toBeLessThan(300);\n"
                             "});\n";

} // namespace

TEST(Resource, GuessFromPlainPath) {
    const ResourceGuess g = guessResource("/api/v1/categories");
    EXPECT_EQ(g.folderName, "categories");
    EXPECT_EQ(g.variable, "categories:last_id");
    EXPECT_EQ(g.version, "v1");
}

TEST(Resource, GuessNormalisesBaseName) {
    const ResourceGuess g = guessResource("/blog-posts");
    EXPECT_EQ(g.folderName, "blog-posts");
    EXPECT_EQ(g.variable, "blog_posts:last_id");
    EXPECT_EQ(g.version, std::nullopt);
    const ResourceGuess h = guessResource("/api/v1.2/x.y");
    EXPECT_EQ(h.version, std::nullopt);
    EXPECT_EQ(h.variable, "x_y:last_id");
    EXPECT_EQ(guessResource("/2fa").variable, "");
}

TEST(Resource, LastSegmentIsNeverTheVersion) {
    const ResourceGuess g = guessResource("/api/v1");
    EXPECT_EQ(g.version, std::nullopt);
    EXPECT_EQ(g.variable, "v1:last_id");
}

TEST(Resource, FullUrlAndPlaceholderPrefix) {
    const auto full =
        makeResource(opts("https://api.example.com/v2/users", "users", "users:last_id"));
    EXPECT_EQ(full.parents, (std::vector<std::string>{"v2"}));
    EXPECT_EQ(full.versionIndex, std::optional<std::size_t>(0));
    EXPECT_EQ(request(full, "list").request.url, "https://api.example.com/{{ParentDir(1)}}/users");
    const auto base =
        makeResource(opts("{{base_url}}/api/v1/categories", "categories", "categories:last_id"));
    EXPECT_EQ(request(base, "show").request.url,
              "{{base_url}}/api/{{ParentDir(1)}}/categories/{{categories:last_id}}");
}

TEST(Resource, TrailingSlashIsIgnored) {
    EXPECT_EQ(guessResource("/api/v1/categories/").folderName, "categories");
    const auto g = makeResource(opts("/api/v1/categories/", "categories", "categories:last_id"));
    EXPECT_EQ(request(g, "show").request.url,
              "/api/{{ParentDir(1)}}/categories/{{categories:last_id}}");
}

TEST(Resource, NestedPlaceholderPath) {
    EXPECT_EQ(guessResource("/users/{{users:last_id}}/posts").folderName, "posts");
    const auto g = makeResource(opts("/users/{{users:last_id}}/posts", "posts", "posts:last_id"));
    EXPECT_EQ(request(g, "list").request.url, "/users/{{users:last_id}}/posts");
    EXPECT_EQ(g.versionIndex, std::nullopt);
}

TEST(Resource, FiveRequestsInOrder) {
    const auto g = makeResource(opts("/categories", "categories", "categories:last_id"));
    EXPECT_EQ(g.resource.name, "categories");
    EXPECT_EQ(g.resource.slug, "categories");
    EXPECT_EQ(g.resource.order,
              (std::vector<std::string>{"list", "create", "show", "update", "delete"}));
    const std::vector<std::pair<std::string, std::string>> expected{{"list", "GET"},
                                                                    {"create", "POST"},
                                                                    {"show", "GET"},
                                                                    {"update", "PATCH"},
                                                                    {"delete", "DELETE"}};
    ASSERT_EQ(g.resource.requests.size(), expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const RequestItem& r = g.resource.requests[i];
        EXPECT_EQ(r.slug, expected[i].first);
        EXPECT_EQ(r.name, expected[i].first);
        EXPECT_EQ(r.request.method, expected[i].second);
        const bool json = r.slug == "create" || r.slug == "update";
        EXPECT_EQ(r.request.body.kind, json ? BodyKind::Json : BodyKind::None) << r.slug;
        EXPECT_EQ(r.request.body.text, json ? "{}" : "") << r.slug;
        EXPECT_EQ(r.request.auth.kind, AuthKind::Inherit);
        EXPECT_TRUE(r.preRequestScript.empty());
    }
    EXPECT_EQ(request(g, "list").request.url, "/categories");
    EXPECT_EQ(request(g, "delete").request.url, "/categories/{{categories:last_id}}");
}

TEST(Resource, VersionFolderOffKeepsPath) {
    auto o = opts("/api/v1/categories", "categories", "categories:last_id");
    o.useVersionFolder = false;
    const auto g = makeResource(o);
    EXPECT_EQ(g.versionIndex, std::nullopt);
    EXPECT_EQ(g.parents, (std::vector<std::string>{"api", "v1"}));
    EXPECT_EQ(request(g, "list").request.url, "/api/v1/categories");
}

TEST(Resource, ScriptsMatchSpec) {
    const auto g = makeResource(opts("/categories", "categories", "categories:last_id"));
    for (const RequestItem& r : g.resource.requests) {
        EXPECT_EQ(r.testScript.rfind(k2xx, 0), 0U) << r.slug << ":\n" << r.testScript;
        const bool sets = r.testScript.find("collection.set('categories:last_id', String(id));") !=
                          std::string::npos;
        EXPECT_EQ(sets, r.slug == "create") << r.slug;
    }
    EXPECT_NE(request(g, "create").testScript.find("const id = res.json()[\"id\"];"),
              std::string::npos);
}

TEST(Resource, VersionFolderUsesFolderStore) {
    const auto g = makeResource(opts("/api/v1/categories", "categories", "categories:last_id"));
    ASSERT_EQ(g.versionIndex, std::optional<std::size_t>(1));
    EXPECT_NE(request(g, "create").testScript.find("folder.set('categories:last_id', String(id));"),
              std::string::npos)
        << request(g, "create").testScript;
    EXPECT_EQ(request(g, "create").testScript.find("collection.set"), std::string::npos);
    auto o = opts("/api/v1/categories", "categories", "categories:last_id");
    o.useVersionFolder = false;
    EXPECT_NE(makeResource(o).resource.requests[1].testScript.find(
                  "collection.set('categories:last_id', String(id));"),
              std::string::npos);
}

TEST(Resource, ParentsFollowPath) {
    const auto g = makeResource(opts("/api/v1/users", "users", "users:last_id"));
    EXPECT_EQ(g.parents, (std::vector<std::string>{"api", "v1"}));
    EXPECT_EQ(g.versionIndex, std::optional<std::size_t>(1));
    EXPECT_EQ(request(g, "list").request.url, "/api/{{ParentDir(1)}}/users");
    EXPECT_EQ(request(g, "show").request.url, "/api/{{ParentDir(1)}}/users/{{users:last_id}}");
}

TEST(Resource, ParentDirCountsFoldersBetween) {
    const auto g = makeResource(opts("https://h/api/v1/admin/users", "users", "users:last_id"));
    EXPECT_EQ(g.parents, (std::vector<std::string>{"api", "v1", "admin"}));
    EXPECT_EQ(g.versionIndex, std::optional<std::size_t>(1));
    EXPECT_EQ(request(g, "list").request.url, "https://h/api/{{ParentDir(2)}}/admin/users");
}

TEST(Resource, PlaceholdersAreNotFolders) {
    const auto g =
        makeResource(opts("{{base_url}}/users/{{user_id}}/posts", "posts", "posts:last_id"));
    EXPECT_EQ(g.parents, (std::vector<std::string>{"users"}));
    EXPECT_EQ(g.versionIndex, std::nullopt);
    EXPECT_EQ(request(g, "list").request.url, "{{base_url}}/users/{{user_id}}/posts");
}

TEST(Resource, RouteParamsAndDotsAreNotFolders) {
    for (const char* path : {"/users/:id/posts", "/users/{id}/posts", "/x/../users/./posts"}) {
        const auto g = makeResource(opts(path, "posts", "posts:last_id"));
        const auto want = std::string(path).starts_with("/x")
                              ? std::vector<std::string>{"x", "users"}
                              : std::vector<std::string>{"users"};
        EXPECT_EQ(g.parents, want) << path;
        EXPECT_EQ(request(g, "list").request.url, path) << path;
    }
}

TEST(Resource, HostWithoutSchemeIsNotAFolder) {
    for (const char* path : {"api.example.com/v1/users", "localhost:8080/v1/users"}) {
        const auto g = makeResource(opts(path, "users", "users:last_id"));
        EXPECT_EQ(g.parents, (std::vector<std::string>{"v1"})) << path;
    }
    // Without a dot or a port the first segment is a folder, as in "api/v1/users".
    const auto g = makeResource(opts("api/v1/users", "users", "users:last_id"));
    EXPECT_EQ(g.parents, (std::vector<std::string>{"api", "v1"}));
}

TEST(Resource, NoParentsForTopResource) {
    const auto g = makeResource(opts("/users", "users", "users:last_id"));
    EXPECT_TRUE(g.parents.empty());
    EXPECT_EQ(g.versionIndex, std::nullopt);
}

TEST(Resource, VersionOffKeepsFolderPlain) {
    auto o = opts("/api/v1/tags", "tags", "tags:last_id");
    o.useVersionFolder = false;
    const auto g = makeResource(o);
    EXPECT_EQ(g.parents, (std::vector<std::string>{"api", "v1"}));
    EXPECT_EQ(g.versionIndex, std::nullopt);
    EXPECT_EQ(request(g, "list").request.url, "/api/v1/tags");
    EXPECT_NE(request(g, "create").testScript.find("collection.set('tags:last_id'"),
              std::string::npos);
}

TEST(Resource, IdFieldIsQuotedIntoScript) {
    auto o = opts("/categories", "categories", "categories:last_id");
    o.idField = "my \"id\"";
    const auto g = makeResource(o);
    EXPECT_NE(request(g, "create").testScript.find(R"(res.json()["my \"id\""])"), std::string::npos)
        << request(g, "create").testScript;
}

TEST(Resource, VariableIsDeclaredEmpty) {
    const auto g = makeResource(opts("/categories", "categories", "categories:last_id"));
    EXPECT_EQ(g.variable, (Variable{"categories:last_id", "", false}));
}

TEST(Resource, HostOnlyUrlHasNoResourceName) {
    for (const char* path : {"https://api.example.com", "https://api.example.com/", "https://"}) {
        EXPECT_EQ(guessResource(path).folderName, "") << path;
        auto o = opts(path, "x", "x:last_id");
        EXPECT_EQ(resourceRefusal(o), "The path needs a resource name, for example /categories")
            << path;
    }
    EXPECT_EQ(guessResource("{{base_url}}").folderName, "");
    EXPECT_EQ(guessResource("https://api.example.com/users").folderName, "users");
}

TEST(Resource, CreateTestNamesTheField) {
    const auto g = makeResource(opts("/categories", "categories", "categories:last_id"));
    EXPECT_NE(request(g, "create").testScript.find(R"(test("create returned \"id\"", )"),
              std::string::npos)
        << request(g, "create").testScript;
}

TEST(Resource, Refusals) {
    auto ok = opts("/categories", "categories", "categories:last_id");
    EXPECT_EQ(resourceRefusal(ok), "");
    auto o = ok;
    o.path = "  ";
    EXPECT_EQ(resourceRefusal(o), "Type the resource path, for example /api/v1/categories");
    o = ok;
    o.path = "/categories?x=1";
    EXPECT_EQ(resourceRefusal(o), "The path must not have a query or fragment");
    o.path = "/categories#top";
    EXPECT_EQ(resourceRefusal(o), "The path must not have a query or fragment");
    o = ok;
    o.path = "/{{base_url}}/";
    EXPECT_EQ(resourceRefusal(o), "The path needs a resource name, for example /categories");
    o = ok;
    o.folderName = " ";
    EXPECT_EQ(resourceRefusal(o), "Type a folder name");
    o = ok;
    o.variable = "Cat";
    EXPECT_EQ(resourceRefusal(o), "Variable name \"Cat\" is not snake_case");
    o = ok;
    o.idField = "";
    EXPECT_EQ(resourceRefusal(o), "Type the ID field, for example id");
}
