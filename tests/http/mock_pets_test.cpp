#include "mock_routes.h"
#include "mock_test_helpers.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

namespace {

using mock_test::bodyJson;
using mock_test::header;
using mock_test::req;
using mock_test::Running;
using mock_test::sendTo;
using mr::http::detail::MockResponse;
using mr::http::detail::MockState;
using nlohmann::json;

MockResponse pets(MockState& state, std::string method, std::string target, std::string body = {}) {
    return mr::http::detail::route(req(std::move(method), std::move(target), std::move(body),
                                       {{"Content-Type", "application/json"}}),
                                   state);
}

} // namespace

TEST(MockPets, Crud) {
    MockState state;
    const auto empty = pets(state, "GET", "/pets");
    ASSERT_EQ(empty.status, 200);
    EXPECT_EQ(header(empty, "Content-Type"), "application/json");
    EXPECT_EQ(bodyJson(empty), json::array());

    const auto rex = pets(state, "POST", "/pets", R"({"name":"Rex","tag":"dog","age":3})");
    ASSERT_EQ(rex.status, 201) << rex.body;
    EXPECT_EQ(header(rex, "Location"), "/pets/1");
    EXPECT_EQ(bodyJson(rex), json::parse(R"({"id":1,"name":"Rex","tag":"dog"})"));
    const auto tom = pets(state, "POST", "/pets", R"({"name":"Tom"})");
    ASSERT_EQ(tom.status, 201) << tom.body;
    EXPECT_EQ(header(tom, "Location"), "/pets/2");
    EXPECT_EQ(bodyJson(tom), json::parse(R"({"id":2,"name":"Tom"})"));

    EXPECT_EQ(bodyJson(pets(state, "GET", "/pets")),
              json::parse(R"([{"id":1,"name":"Rex","tag":"dog"},{"id":2,"name":"Tom"}])"));
    const auto one = pets(state, "GET", "/pets/2");
    EXPECT_EQ(one.status, 200);
    EXPECT_EQ(bodyJson(one), json::parse(R"({"id":2,"name":"Tom"})"));

    // PUT replaces the pet: a tag left out is gone.
    const auto put = pets(state, "PUT", "/pets/1", R"({"name":"Rexy"})");
    EXPECT_EQ(put.status, 200) << put.body;
    EXPECT_EQ(bodyJson(put), json::parse(R"({"id":1,"name":"Rexy"})"));
    EXPECT_EQ(bodyJson(pets(state, "GET", "/pets/1")), json::parse(R"({"id":1,"name":"Rexy"})"));

    const auto del = pets(state, "DELETE", "/pets/1");
    EXPECT_EQ(del.status, 204);
    EXPECT_TRUE(del.body.empty());
    for (const auto* method : {"GET", "PUT", "DELETE"}) {
        const auto missing = pets(state, method, "/pets/1", R"({"name":"Ghost"})");
        EXPECT_EQ(missing.status, 404) << method;
        EXPECT_EQ(bodyJson(missing)["error"], "No pet with id 1") << method;
    }
    EXPECT_EQ(pets(state, "GET", "/pets/99").status, 404);

    // Ids are never reused until a restart.
    const auto bella = pets(state, "POST", "/pets", R"({"name":"Bella"})");
    EXPECT_EQ(bodyJson(bella)["id"], 3);
    EXPECT_EQ(bodyJson(pets(state, "GET", "/pets")),
              json::parse(R"([{"id":2,"name":"Tom"},{"id":3,"name":"Bella"}])"));

    // Other methods.
    const auto patch = pets(state, "PATCH", "/pets/2", R"({"name":"x"})");
    EXPECT_EQ(patch.status, 405);
    EXPECT_EQ(header(patch, "Allow"), "GET, PUT, DELETE");
    const auto deleteAll = pets(state, "DELETE", "/pets");
    EXPECT_EQ(deleteAll.status, 405);
    EXPECT_EQ(header(deleteAll, "Allow"), "GET, POST");

    // Over the wire, and a restart empties the store.
    Running mock;
    const auto created = sendTo(mock.url("/pets"), "POST", R"({"name":"Rex"})", "application/json");
    ASSERT_TRUE(created.response.has_value()) << created.message;
    EXPECT_EQ(created.response->status, 201);
    const auto listed = sendTo(mock.url("/pets"));
    ASSERT_TRUE(listed.response.has_value()) << listed.message;
    EXPECT_EQ(json::parse(listed.response->body).size(), 1U);
    mock.server.stop();
    ASSERT_TRUE(mock.server.start(0).ok);
    const auto emptied = sendTo(mock.url("/pets"));
    ASSERT_TRUE(emptied.response.has_value()) << emptied.message;
    EXPECT_EQ(json::parse(emptied.response->body), json::array());
    const auto again = sendTo(mock.url("/pets"), "POST", R"({"name":"Rex"})", "application/json");
    ASSERT_TRUE(again.response.has_value()) << again.message;
    EXPECT_EQ(json::parse(again.response->body)["id"], 1);
}

TEST(MockPets, RejectsBadBodies) {
    MockState state;
    const auto bad = [&](std::string method, std::string target, std::string body, int status,
                         std::string_view message) {
        const auto res = pets(state, std::move(method), target, std::move(body));
        EXPECT_EQ(res.status, status) << target << " " << res.body;
        EXPECT_EQ(header(res, "Content-Type"), "application/json") << target;
        EXPECT_EQ(bodyJson(res)["error"], std::string(message)) << target << " " << res.body;
    };
    constexpr std::string_view kObject = "The body must be a JSON object with a name";
    constexpr std::string_view kName = "name must be a string of 1 to 200 characters";
    constexpr std::string_view kTag = "tag must be a string of at most 200 characters";
    bad("POST", "/pets", "not json", 400, kObject);
    bad("POST", "/pets", "", 400, kObject);
    bad("POST", "/pets", "[1,2]", 400, kObject);
    bad("POST", "/pets", R"("Rex")", 400, kObject);
    bad("POST", "/pets", R"({"tag":"dog"})", 400, kName);
    bad("POST", "/pets", R"({"name":""})", 400, kName);
    bad("POST", "/pets", R"({"name":42})", 400, kName);
    bad("POST", "/pets", R"({"name":null})", 400, kName);
    bad("POST", "/pets", R"({"name":")" + std::string(201, 'a') + R"("})", 400, kName);
    bad("POST", "/pets", R"({"name":"Rex","tag":7})", 400, kTag);
    bad("POST", "/pets", R"({"name":"Rex","tag":")" + std::string(201, 'b') + R"("})", 400, kTag);
    bad("POST", "/pets", std::string(100, '[') + std::string(100, ']'), 400,
        "JSON nested deeper than 64 levels");
    bad("GET", "/pets/abc", "", 400, "The pet id must be a positive whole number");
    bad("GET", "/pets/0", "", 400, "The pet id must be a positive whole number");
    bad("GET", "/pets/-1", "", 400, "The pet id must be a positive whole number");
    bad("GET", "/pets/99999999999", "", 400, "The pet id must be a positive whole number");
    bad("GET", "/pets/", "", 400, "The pet id must be a positive whole number");
    // Nothing was stored by the refused bodies.
    EXPECT_EQ(bodyJson(pets(state, "GET", "/pets")), json::array());

    // Limits count characters, not bytes: 200 two-byte letters are fine.
    std::string twoHundred;
    for (int i = 0; i < 200; ++i) {
        twoHundred += "\xc3\xa9";
    }
    const auto accented = pets(state, "POST", "/pets",
                               R"({"name":")" + twoHundred + R"(","tag":")" + twoHundred + R"("})");
    EXPECT_EQ(accented.status, 201) << accented.body;

    // A PUT is checked the same way and leaves the pet unchanged.
    bad("PUT", "/pets/1", R"({"name":""})", 400, kName);
    EXPECT_EQ(bodyJson(pets(state, "GET", "/pets/1"))["name"], twoHundred);

    // At most 1,000 pets.
    for (int i = 2; i <= 1000; ++i) {
        ASSERT_EQ(pets(state, "POST", "/pets", R"({"name":"p"})").status, 201) << i;
    }
    bad("POST", "/pets", R"({"name":"one too many"})", 409,
        "The mock server holds at most 1000 pets; delete some or restart it");
    EXPECT_EQ(bodyJson(pets(state, "GET", "/pets")).size(), 1000U);
    EXPECT_EQ(pets(state, "DELETE", "/pets/5").status, 204);
    EXPECT_EQ(bodyJson(pets(state, "POST", "/pets", R"({"name":"room again"})"))["id"], 1001);
}
