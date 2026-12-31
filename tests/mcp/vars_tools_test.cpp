#include "mcp_test_support.h"
#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/storage/store.h"
#include "mr/ui/collection_session.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>

namespace {

namespace core = mr::core;
using mr::mcp::test::Harness;
using mr::mcp::test::pathOf;
using nlohmann::json;

QString readText(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

bool anyLocalFile(const QString& dir) {
    QDirIterator it(dir, {"*.local.yaml"}, QDir::Files, QDirIterator::Subdirectories);
    return it.hasNext();
}

class VarsTools : public ::testing::Test {
  protected:
    void SetUp() override {
        ASSERT_TRUE(tmp.isValid());
        dir = tmp.path() + "/pets";
        ASSERT_TRUE(mr::storage::createCollection(pathOf(dir), "Pets").ok);
        h = std::make_unique<Harness>(dir, tmp.path() + "/settings.ini");
    }

    QTemporaryDir tmp;
    QString dir;
    std::unique_ptr<Harness> h;
};

} // namespace

TEST_F(VarsTools, SetCollectionAndEnvironmentVariable) {
    h->ok("set_variable", {{"scope", "collection"}, {"name", "base_url"}, {"value", "http://x"}});
    const json env = h->ok("create_environment", {{"name", "Dev"}});
    EXPECT_EQ(env["slug"], "dev");
    h->ok("set_variable",
          {{"scope", "environment"}, {"environment", "dev"}, {"name", "base_url"}, {"value", "d"}});
    h->ok("set_variable", {{"scope", "collection"}, {"name", "base_url"}, {"value", "http://y"}});
    const auto& c = h->context.session().collection();
    ASSERT_EQ(c.variables.size(), 1U);
    EXPECT_EQ(c.variables[0].value, "http://y");
    EXPECT_EQ(c.environments[0].variables[0].value, "d");
    EXPECT_TRUE(readText(dir + "/environments/dev.yaml").contains("base_url"));
    EXPECT_FALSE(anyLocalFile(dir));
}

TEST_F(VarsTools, SecretHasNoStoredValue) {
    h->ok("set_variable",
          {{"scope", "collection"}, {"name", "token"}, {"value", "abc"}, {"secret", true}});
    const auto& v = h->context.session().collection().variables.at(0);
    EXPECT_TRUE(v.secret);
    EXPECT_EQ(v.value, "");
    EXPECT_FALSE(readText(dir + "/collection.yaml").contains("abc"));
    EXPECT_FALSE(anyLocalFile(dir));
}

TEST_F(VarsTools, FolderVariable) {
    h->ok("create_folder", {{"parent", json::array()}, {"name", "v1"}});
    h->ok("set_variable",
          {{"scope", "folder"}, {"folder", {"v1"}}, {"name", "users:last_id"}, {"value", ""}});
    EXPECT_TRUE(readText(dir + "/v1/folder.yaml").contains("users:last_id"));
    h->ok("rename_variable",
          {{"scope", "folder"}, {"folder", {"v1"}}, {"name", "users:last_id"}, {"new_name", "id"}});
    h->ok("delete_variable", {{"scope", "folder"}, {"folder", {"v1"}}, {"name", "id"}});
    EXPECT_TRUE(core::findFolder(h->context.session().collection(), {"v1"})->variables.empty());
    EXPECT_EQ(
        h->error("delete_variable", {{"scope", "folder"}, {"folder", {"v1"}}, {"name", "id"}}),
        "No variable \"id\" in folder v1");
}

TEST_F(VarsTools, BadNameRefused) {
    const std::string e =
        h->error("set_variable", {{"scope", "collection"}, {"name", "petId"}, {"value", "1"}});
    EXPECT_EQ(e.rfind("Variable \"petId\": Use snake_case", 0), 0U) << e;
    EXPECT_EQ(h->error("set_variable", {{"scope", "nope"}, {"name", "a"}}),
              "\"scope\" must be \"collection\", \"environment\" or \"folder\"");
    EXPECT_EQ(
        h->error("set_variable", {{"scope", "environment"}, {"environment", "x"}, {"name", "a"}}),
        "No environment \"x\"");
}

TEST_F(VarsTools, EnvironmentCrud) {
    h->ok("create_environment", {{"name", "Dev"}});
    h->ok("rename_environment", {{"environment", "dev"}, {"name", "Staging"}});
    const auto& envs = h->context.session().collection().environments;
    ASSERT_EQ(envs.size(), 1U);
    EXPECT_EQ(envs[0].name, "Staging");
    h->ok("delete_environment", {{"environment", envs[0].slug}});
    EXPECT_TRUE(h->context.session().collection().environments.empty());
}

TEST_F(VarsTools, ResourceFolder) {
    const json r = h->ok("create_resource_folder", {{"path", "{{base_url}}/api/v1/categories"}});
    EXPECT_EQ(r["path"], json({"api", "v1", "categories"}));
    EXPECT_EQ(r["variable"], "categories:last_id");
    const core::Folder* v1 = core::findFolder(h->context.session().collection(), {"api", "v1"});
    ASSERT_NE(v1, nullptr);
    EXPECT_EQ(v1->variables.at(0).name, "categories:last_id");
    for (const char* slug : {"list", "create", "show", "update", "delete"}) {
        EXPECT_TRUE(QFileInfo::exists(dir + "/api/v1/categories/" + slug + ".request.yaml"))
            << slug;
    }
    EXPECT_EQ(h->error("create_resource_folder", {{"path", ""}}),
              "Type the resource path, for example /api/v1/categories");
}

TEST_F(VarsTools, ImportOpenApiFromText) {
    const std::string spec = R"(openapi: 3.0.3
info: {title: Shop, version: "1"}
paths:
  /items:
    get:
      operationId: listItems
      responses: {"200": {description: ok}}
)";
    const json r = h->ok("import_openapi", {{"text", spec}});
    EXPECT_EQ(r["path"], json({"shop"}));
    EXPECT_NE(core::findFolder(h->context.session().collection(), {"shop"}), nullptr);
}

TEST_F(VarsTools, ImportRefusesOutsideFile) {
    QFile outside(tmp.path() + "/spec.yaml");
    ASSERT_TRUE(outside.open(QIODevice::WriteOnly));
    outside.write("openapi: 3.0.3\ninfo: {title: X, version: '1'}\npaths: {}\n");
    outside.close();
    EXPECT_EQ(h->error("import_openapi", {{"file", "../spec.yaml"}}),
              "The file must be inside the collection folder");
    EXPECT_EQ(h->error("import_openapi", {{"file", (tmp.path() + "/spec.yaml").toStdString()}}),
              "The file must be inside the collection folder");
}

TEST_F(VarsTools, EnvironmentLocalValuesSurvive) {
    h->ok("create_environment", {{"name", "Dev"}});
    h->ok("set_variable",
          {{"scope", "environment"}, {"environment", "dev"}, {"name", "token"}, {"secret", true}});
    auto& s = h->context.session();
    ASSERT_TRUE(s.applyVariableEdits(std::string("dev"), {{.scope = core::EditScope::Environment,
                                                           .name = "token",
                                                           .value = "s3cret",
                                                           .folder = {}}}));
    ASSERT_TRUE(s.flush());
    // Renaming keeps the slug, so the app's choice of environment, its cookies and values stay.
    const json renamed =
        h->ok("rename_environment", {{"environment", "dev"}, {"name", "Development"}});
    EXPECT_EQ(renamed["environment"], "dev");
    EXPECT_EQ(s.collection().environments.at(0).slug, "dev");
    EXPECT_EQ(s.collection().environments.at(0).name, "Development");
    // set_variable without "secret" keeps the flag (and so no stored value).
    h->ok(
        "set_variable",
        {{"scope", "environment"}, {"environment", "dev"}, {"name", "token"}, {"value", "agent"}});
    EXPECT_TRUE(s.collection().environments.at(0).variables.at(0).secret);
    EXPECT_FALSE(readText(dir + "/environments/dev.yaml").contains("agent"));
    EXPECT_EQ(h->error("set_variable", {{"scope", "environment"},
                                        {"environment", "dev"},
                                        {"name", "token"},
                                        {"secret", false}}),
              "Variable \"token\" is secret; only the user can make it plain");
    EXPECT_EQ(h->error("delete_environment", {{"environment", "dev"}}),
              "Environment \"dev\" holds values typed in the app; delete it in the app");
    EXPECT_TRUE(readText(dir + "/environments/dev.local.yaml").contains("s3cret"));
}

TEST_F(VarsTools, FolderLocalValuesSurvive) {
    h->ok("create_folder", {{"parent", json::array()}, {"name", "v1"}});
    h->ok("set_variable",
          {{"scope", "folder"}, {"folder", {"v1"}}, {"name", "id"}, {"value", "1"}});
    auto& s = h->context.session();
    ASSERT_TRUE(s.applyVariableEdits(
        std::nullopt,
        {{.scope = core::EditScope::Folder, .name = "id", .value = "7", .folder = {"v1"}}}));
    ASSERT_TRUE(s.flush());
    EXPECT_EQ(h->error("delete_item", {{"path", {"v1"}}}),
              "Folder v1 holds values typed in the app; delete it in the app");
    EXPECT_TRUE(QFileInfo::exists(dir + "/v1/folder.local.yaml"));
}

TEST_F(VarsTools, ImportDropsTypedCredentials) {
    const std::string spec = R"(openapi: 3.0.3
info: {title: Cred, version: "1"}
paths:
  /x:
    get:
      operationId: getX
      parameters:
        - {name: Cookie, in: header, example: "sid=typedCOOKIE"}
      responses: {"200": {description: ok}}
)";
    h->ok("import_openapi", {{"text", spec}});
    QDirIterator it(dir, {"*.yaml"}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString f = it.next();
        EXPECT_FALSE(readText(f).contains("typedCOOKIE")) << f.toStdString();
    }
}
