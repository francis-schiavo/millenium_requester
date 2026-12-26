#include "mock_routes.h"
#include "mock_test_helpers.h"
#include "mr/http/client.h"
#include "mr/http/mock_server.h"
#include "socket_test_helpers.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <future>
#include <gtest/gtest.h>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;
using mock_test::bodyJson;
using mock_test::call;
using mock_test::header;
using mock_test::headers;
using mock_test::req;
using mock_test::Running;
using mock_test::sendTo;
using mr::http::CancelToken;
using mr::http::ErrorKind;
using mr::http::MockServer;
using mr::http::SendOptions;
using mr::http::detail::MockRequest;
using mr::http::detail::MockResponse;
using mr::http::detail::MockState;
using nlohmann::json;

} // namespace

TEST(MockRoutes, AnythingEchoes) {
    const auto res = call(req("POST", "/anything/x?a=1&a=2&b=%20z", R"({"k":[1,2]})",
                              {{"Content-Type", "application/json"}, {"X-Thing", "v"}}));
    ASSERT_EQ(res.status, 200);
    EXPECT_EQ(header(res, "Content-Type"), "application/json");
    const auto j = bodyJson(res);
    EXPECT_EQ(j["method"], "POST");
    EXPECT_EQ(j["url"], "http://127.0.0.1:8086/anything/x?a=1&a=2&b=%20z");
    EXPECT_EQ(j["args"]["a"], json::array({"1", "2"}));
    EXPECT_EQ(j["args"]["b"], " z");
    EXPECT_EQ(j["headers"]["x-thing"], "v");
    EXPECT_EQ(j["headers"]["content-type"], "application/json");
    EXPECT_EQ(j["body"], R"({"k":[1,2]})");
    EXPECT_EQ(j["json"], json::parse(R"({"k":[1,2]})"));
    EXPECT_TRUE(j["form"].empty());

    const auto form = bodyJson(call(req("PUT", "/anything", "name=Ada+L&tag=x&tag=y",
                                        {{"Content-Type", "application/x-www-form-urlencoded"}})));
    EXPECT_EQ(form["form"]["name"], "Ada L");
    EXPECT_EQ(form["form"]["tag"], json::array({"x", "y"}));
    EXPECT_TRUE(form["json"].is_null());

    const auto multipart = bodyJson(
        call(req("POST", "/anything",
                 "--XyZ\r\nContent-Disposition: form-data; name=\"note\"\r\n\r\nhello\r\n"
                 "--XyZ\r\nContent-Disposition: form-data; name=\"file\"; "
                 "filename=\"a.txt\"\r\nContent-Type: text/plain\r\n\r\nfile text\r\n--XyZ--\r\n",
                 {{"Content-Type", "multipart/form-data; boundary=XyZ"}})));
    EXPECT_EQ(multipart["form"]["note"], "hello");
    EXPECT_EQ(multipart["files"]["file"], "file text");

    // Not JSON on /anything is echoed, never an error.
    const auto notJson =
        call(req("POST", "/anything", "{nope", {{"Content-Type", "application/json"}}));
    EXPECT_EQ(notJson.status, 200);
    EXPECT_TRUE(bodyJson(notJson)["json"].is_null());

    // Bytes that are not UTF-8 do not break the echo.
    EXPECT_EQ(call(req("POST", "/anything", std::string("\xff\xfe", 2))).status, 200);

    // Every method.
    for (const char* m : {"GET", "HEAD", "DELETE", "PATCH", "OPTIONS"}) {
        EXPECT_EQ(bodyJson(call(req(m, "/anything")))["method"], m);
    }
}

TEST(MockRoutes, StatusDelayBytesFormats) {
    EXPECT_EQ(call(req("GET", "/status/418")).status, 418);
    EXPECT_EQ(call(req("POST", "/status/201")).status, 201);
    EXPECT_EQ(call(req("GET", "/status/100")).status, 100);
    EXPECT_EQ(call(req("GET", "/status/599")).status, 599);

    const auto delayed = call(req("GET", "/delay/2"));
    EXPECT_EQ(delayed.status, 200);
    EXPECT_EQ(delayed.delay, 2000ms);
    EXPECT_EQ(call(req("GET", "/delay/0")).delay, 0ms);
    EXPECT_EQ(call(req("GET", "/delay/10")).delay, 10000ms);

    const auto bytes = call(req("GET", "/bytes/16"));
    EXPECT_EQ(bytes.status, 200);
    EXPECT_EQ(bytes.body.size(), 16U);
    EXPECT_EQ(header(bytes, "Content-Type"), "application/octet-stream");
    EXPECT_EQ(call(req("GET", "/bytes/16")).body, bytes.body);
    EXPECT_EQ(call(req("GET", "/bytes/1048576")).body.size(), 1048576U);
    EXPECT_EQ(call(req("GET", "/bytes/1048576")).body.substr(0, 16), bytes.body);
    EXPECT_TRUE(call(req("GET", "/bytes/0")).body.empty());

    const auto j = call(req("GET", "/json"));
    EXPECT_EQ(j.status, 200);
    EXPECT_EQ(header(j, "Content-Type"), "application/json");
    EXPECT_NO_THROW((void)bodyJson(j));
    const auto x = call(req("GET", "/xml"));
    EXPECT_EQ(header(x, "Content-Type"), "application/xml");
    EXPECT_EQ(x.body.rfind("<?xml", 0), 0U);
    const auto h = call(req("GET", "/html"));
    EXPECT_EQ(header(h, "Content-Type"), "text/html; charset=utf-8");
    EXPECT_EQ(h.body.rfind("<!DOCTYPE html>", 0), 0U);
}

TEST(MockRoutes, AuthRoutes) {
    // "ada:s3cret" in Base64.
    const auto ok = call(
        req("GET", "/basic-auth/ada/s3cret", {}, {{"Authorization", "Basic YWRhOnMzY3JldA=="}}));
    EXPECT_EQ(ok.status, 200);
    EXPECT_EQ(bodyJson(ok)["authenticated"], true);
    EXPECT_EQ(bodyJson(ok)["user"], "ada");
    const auto wrong = call(
        req("GET", "/basic-auth/ada/other", {}, {{"Authorization", "Basic YWRhOnMzY3JldA=="}}));
    EXPECT_EQ(wrong.status, 401);
    EXPECT_EQ(header(wrong, "WWW-Authenticate"), R"(Basic realm="mock")");
    EXPECT_TRUE(bodyJson(wrong).contains("error"));
    const auto none = call(req("GET", "/basic-auth/ada/s3cret"));
    EXPECT_EQ(none.status, 401);
    EXPECT_EQ(header(none, "WWW-Authenticate"), R"(Basic realm="mock")");
    EXPECT_EQ(
        call(req("GET", "/basic-auth/ada/s3cret", {}, {{"Authorization", "Basic !!!"}})).status,
        401);

    const auto bearer = call(req("GET", "/bearer", {}, {{"Authorization", "Bearer abc.def"}}));
    EXPECT_EQ(bearer.status, 200);
    EXPECT_EQ(bodyJson(bearer)["token"], "abc.def");
    const auto noBearer = call(req("GET", "/bearer"));
    EXPECT_EQ(noBearer.status, 401);
    EXPECT_EQ(header(noBearer, "WWW-Authenticate"), "Bearer");
    EXPECT_EQ(call(req("GET", "/bearer", {}, {{"Authorization", "Bearer "}})).status, 401);
    EXPECT_EQ(call(req("GET", "/bearer", {}, {{"Authorization", "Basic YWRhOnMzY3JldA=="}})).status,
              401);

    EXPECT_EQ(call(req("GET", "/api-key", {}, {{"X-API-Key", "mock-key"}})).status, 200);
    EXPECT_EQ(call(req("GET", "/api-key", {}, {{"x-api-key", "mock-key"}})).status, 200);
    const auto wrongKey = call(req("GET", "/api-key", {}, {{"X-API-Key", "nope"}}));
    EXPECT_EQ(wrongKey.status, 403);
    EXPECT_TRUE(bodyJson(wrongKey).contains("error"));
    const auto missingKey = call(req("GET", "/api-key"));
    EXPECT_EQ(missingKey.status, 401);
    EXPECT_TRUE(bodyJson(missingKey).contains("error"));
}

TEST(MockRoutes, CookiesAndRedirects) {
    const auto set = call(req("GET", "/cookies/set?flavor=oat"));
    EXPECT_EQ(set.status, 302);
    EXPECT_EQ(header(set, "Location"), "/cookies");
    EXPECT_EQ(headers(set, "Set-Cookie"), std::vector<std::string>{"flavor=oat; Path=/"});
    const auto two = call(req("GET", "/cookies/set?a=1&b=2"));
    EXPECT_EQ(headers(two, "Set-Cookie"), (std::vector<std::string>{"a=1; Path=/", "b=2; Path=/"}));

    const auto echo = call(req("GET", "/cookies", {}, {{"Cookie", "flavor=oat; size=big"}}));
    EXPECT_EQ(echo.status, 200);
    EXPECT_EQ(bodyJson(echo)["cookies"], json({{"flavor", "oat"}, {"size", "big"}}));
    EXPECT_EQ(bodyJson(call(req("GET", "/cookies")))["cookies"], json::object());

    const auto del = call(req("GET", "/cookies/delete?flavor"));
    EXPECT_EQ(del.status, 302);
    EXPECT_EQ(header(del, "Location"), "/cookies");
    EXPECT_EQ(headers(del, "Set-Cookie"),
              std::vector<std::string>{
                  "flavor=; Expires=Thu, 01 Jan 1970 00:00:00 GMT; Max-Age=0; Path=/"});

    const auto r3 = call(req("GET", "/redirect/3"));
    EXPECT_EQ(r3.status, 302);
    EXPECT_EQ(header(r3, "Location"), "/redirect/2");
    EXPECT_EQ(header(call(req("GET", "/redirect/1")), "Location"), "/anything");
    EXPECT_EQ(call(req("GET", "/redirect/10")).status, 302);

    const auto to = call(req("GET", "/redirect-to?url=/json"));
    EXPECT_EQ(to.status, 302);
    EXPECT_EQ(header(to, "Location"), "/json");
    EXPECT_EQ(header(call(req("GET", "/redirect-to?url=%2Fanything%3Fa%3D1")), "Location"),
              "/anything?a=1");
}

TEST(MockRoutes, RejectsBadInput) {
    const std::vector<MockRequest> bad = {
        req("GET", "/status/abc"),
        req("GET", "/status/99999999999"),
        req("GET", "/status/99"),
        req("GET", "/status/600"),
        req("GET", "/status/"),
        req("GET", "/status/+200"),
        req("GET", "/delay/-1"),
        req("GET", "/delay/11"),
        req("GET", "/delay/1.5"),
        req("GET", "/bytes/1e9"),
        req("GET", "/bytes/1048577"),
        req("GET", "/bytes/-1"),
        req("GET", "/redirect/0"),
        req("GET", "/redirect/11"),
        req("GET", "/redirect/x"),
        req("GET", "/redirect-to?url=http://example.com"),
        req("GET", "/redirect-to?url=https%3A%2F%2Fexample.com%2F"),
        req("GET", "/redirect-to?url=//evil"),
        req("GET", "/redirect-to?url=/%5Cevil"),
        req("GET", "/redirect-to?url=/a%0d%0aSet-Cookie:%20x=1"),
        req("GET", "/redirect-to"),
        req("GET", "/cookies/set?bad%20name=1"),
        req("GET", "/cookies/set?a=x%3By"),
        req("GET", "/cookies/set?a=%0d%0a"),
        req("GET", "/cookies/delete?bad;name"),
        req("GET", "//evil"),
        req("GET", "/%2e%2e/"),
        req("GET", "/anything/%2e%2e/json"),
        req("GET", "/anything/%zz"),
        req("GET", "/anything/a%00b"),
        req("GET", "http://example.com/anything"),
        req("GET", ""),
        req("GET", "/anything?a=%zz"),
        req("POST", "/anything", std::string(2 * 1024 * 1024, 'x')),
    };
    for (const auto& r : bad) {
        const auto res = call(r);
        EXPECT_GE(res.status, 400) << r.path << "?" << r.query;
        EXPECT_LT(res.status, 500) << r.path << "?" << r.query;
        EXPECT_EQ(header(res, "Content-Type"), "application/json") << r.path;
        json j;
        ASSERT_NO_THROW(j = bodyJson(res)) << r.path;
        EXPECT_TRUE(j.contains("error") && j["error"].is_string()) << r.path;
        EXPECT_FALSE(header(res, "Location").has_value()) << r.path;
        EXPECT_TRUE(headers(res, "Set-Cookie").empty()) << r.path;
    }
    EXPECT_EQ(call(req("POST", "/anything", std::string(2 * 1024 * 1024, 'x'))).status, 413);

    const auto missing = call(req("GET", "/nothing/here"));
    EXPECT_EQ(missing.status, 404);
    const auto j = bodyJson(missing);
    EXPECT_TRUE(j["error"].is_string());
    ASSERT_TRUE(j["routes"].is_array());
    const auto routes = j["routes"].dump();
    for (const char* route :
         {"/anything", "/status/{code}", "/delay/{s}", "/bytes/{n}", "/json", "/xml", "/html",
          "/basic-auth/{user}/{pass}", "/bearer", "/api-key", "/cookies", "/cookies/set",
          "/cookies/delete", "/redirect/{n}", "/redirect-to"}) {
        EXPECT_NE(routes.find(route), std::string::npos) << route;
    }
    EXPECT_EQ(call(req("GET", "/")).status, 404);
    EXPECT_EQ(call(req("GET", "/anythingelse")).status, 404);
}

TEST(MockRoutes, RejectsDeepJson) {
    const auto deepArrays = std::string(100000, '[') + std::string(100000, ']');
    std::string deepObjects;
    for (int i = 0; i < 100000; ++i) {
        deepObjects += R"({"a":)";
    }
    deepObjects += "1" + std::string(100000, '}');
    // 20 KB of nested arrays: below the crash depth, but its indented echo would be 200 MB.
    const auto twentyKb = std::string(10000, '[') + std::string(10000, ']');
    for (const std::string* body :
         std::initializer_list<const std::string*>{&deepArrays, &deepObjects, &twentyKb}) {
        for (const char* type : {"application/json", "application/problem+json; charset=utf-8"}) {
            for (const char* path : {"/anything", "/delay/1"}) {
                const auto t0 = std::chrono::steady_clock::now();
                const auto res = call(req("POST", path, *body, {{"Content-Type", type}}));
                EXPECT_LT(std::chrono::steady_clock::now() - t0, 1s);
                EXPECT_EQ(res.status, 400) << path;
                EXPECT_EQ(res.delay, 0ms);
                EXPECT_EQ(bodyJson(res)["error"], "JSON nested deeper than 64 levels");
            }
        }
    }
    // 64 levels are fine.
    const auto ok = call(req("POST", "/anything", std::string(64, '[') + std::string(64, ']'),
                             {{"Content-Type", "application/json"}}));
    EXPECT_EQ(ok.status, 200);
    EXPECT_TRUE(bodyJson(ok)["json"].is_array());
    EXPECT_EQ(call(req("POST", "/anything", std::string(65, '[') + std::string(65, ']'),
                       {{"Content-Type", "application/json"}}))
                  .status,
              400);
    // Not a JSON content type: echoed as text, never parsed.
    EXPECT_EQ(call(req("POST", "/anything", deepArrays, {{"Content-Type", "text/plain"}})).status,
              200);

    using mr::http::detail::parseJsonLimited;
    using Result = mr::http::detail::MockJson::Result;
    EXPECT_EQ(parseJsonLimited(deepArrays).result, Result::TooDeep);
    EXPECT_EQ(parseJsonLimited("{nope").result, Result::Invalid);
    const auto parsed = parseJsonLimited(R"({"a":[1]})");
    EXPECT_EQ(parsed.result, Result::Ok);
    EXPECT_EQ(parsed.value["a"][0], 1);
    EXPECT_EQ(parseJsonLimited("[[]]", 1).result, Result::TooDeep);
}

TEST(MockServer, LongPathsAreAnswered) {
    Running mock;
    // An 8000-character segment: answered by the route (no regex over the path).
    const auto longSegment = sendTo(mock.url("/" + std::string(8000, 'a')));
    ASSERT_EQ(longSegment.error, ErrorKind::None) << longSegment.message;
    EXPECT_EQ(longSegment.response->status, 404);
    EXPECT_TRUE(json::parse(longSegment.response->body)["routes"].is_array());
    const auto longEcho = sendTo(mock.url("/anything/" + std::string(8000, 'b')));
    ASSERT_EQ(longEcho.error, ErrorKind::None) << longEcho.message;
    EXPECT_EQ(longEcho.response->status, 200);
    // A 60 KB target is past httplib's request-line cap (8192): 414 with a JSON error.
    const auto huge = sendTo(mock.url("/anything/" + std::string(60 * 1024, 'c')));
    ASSERT_EQ(huge.error, ErrorKind::None) << huge.message;
    EXPECT_EQ(huge.response->status, 414);
    EXPECT_EQ(json::parse(huge.response->body)["error"], "URI Too Long");
    // A status without a reason phrase httplib knows.
    const auto odd = sendTo(mock.url("/status/450"));
    ASSERT_EQ(odd.error, ErrorKind::None) << odd.message;
    EXPECT_EQ(json::parse(odd.response->body)["error"], "Status 450");
    EXPECT_EQ(json::parse(sendTo(mock.url("/status/500")).response->body)["error"],
              "Internal Server Error");
    // TRACE reaches the routes too.
    const auto trace = sendTo(mock.url("/anything/t"), "TRACE");
    ASSERT_EQ(trace.error, ErrorKind::None) << trace.message;
    EXPECT_EQ(json::parse(trace.response->body)["method"], "TRACE");
    // Still serving.
    EXPECT_EQ(sendTo(mock.url("/json")).error, ErrorKind::None);
}

TEST(MockServer, EchoesBodiesSentOverTheWire) {
    Running mock;
    const auto wire = [&](const std::string& body, const std::string& contentType,
                          std::vector<mr::core::Header> extra = {}) {
        mr::core::Request r;
        r.method = "POST";
        r.url = mock.url("/anything/wire");
        r.headers = std::move(extra);
        r.headers.push_back({"Content-Type", contentType});
        r.body.kind = mr::core::BodyKind::Raw;
        r.body.text = body;
        const auto sent = mr::http::send(r, mock_test::sendOptions(), CancelToken{});
        EXPECT_TRUE(sent.response.has_value()) << sent.message;
        EXPECT_EQ(sent.response.has_value() ? sent.response->status : 0, 200);
        return sent.response ? json::parse(sent.response->body) : json();
    };
    const auto direct = [](const std::string& body, const std::string& contentType) {
        return bodyJson(call(req("POST", "/anything/wire", body, {{"Content-Type", contentType}})));
    };

    // Multipart: text parts, a JSON-typed part and a file part, the same as a direct route call.
    const std::string multipart =
        "--XyZ\r\nContent-Disposition: form-data; name=\"note\"\r\n\r\nhello\r\n"
        "--XyZ\r\nContent-Disposition: form-data; name=\"note\"\r\n\r\nagain\r\n"
        "--XyZ\r\nContent-Disposition: form-data; name=\"meta\"\r\n"
        "Content-Type: application/json\r\n\r\n{\"a\":1}\r\n"
        "--XyZ\r\nContent-Disposition: form-data; name=\"file\"; filename=\"a.txt\"\r\n"
        "Content-Type: text/plain\r\n\r\nfile text\r\n--XyZ--\r\n";
    const std::string multipartType = "multipart/form-data; boundary=XyZ";
    auto echoed = wire(multipart, multipartType);
    EXPECT_EQ(echoed["body"], multipart);
    EXPECT_EQ(echoed["form"]["note"], json::array({"hello", "again"}));
    EXPECT_EQ(echoed["form"]["meta"], R"({"a":1})");
    EXPECT_EQ(echoed["files"]["file"], "file text");
    EXPECT_EQ(echoed["headers"]["content-type"], multipartType);
    auto expected = direct(multipart, multipartType);
    for (const auto* key : {"body", "form", "files", "json"}) {
        EXPECT_EQ(echoed[key], expected[key]) << key;
    }

    // A URL-encoded body above httplib's own 8 KB form limit is echoed, not refused.
    const std::string bigForm = "a=" + std::string(20000, 'x') + "&b=2";
    auto form = wire(bigForm, "application/x-www-form-urlencoded");
    EXPECT_EQ(form["form"]["b"], "2");
    EXPECT_EQ(form["body"], bigForm);

    // The client cannot pass a Content-Type through the server's internal header.
    auto spoofed = wire("plain", "text/plain",
                        {{"X-Mock-Content-Type", multipartType}, {"x-mock-content-type", "a/b"}});
    EXPECT_EQ(spoofed["headers"]["content-type"], "text/plain");
    EXPECT_FALSE(spoofed["headers"].contains("x-mock-content-type")) << spoofed.dump();
    EXPECT_EQ(spoofed["body"], "plain");
    EXPECT_TRUE(spoofed["form"].empty());
}

TEST(MockServer, ServesOnLoopbackOnly) {
    Running mock;
    ASSERT_TRUE(mock.server.isRunning());
    ASSERT_NE(mock.server.port(), 0);
    const auto result =
        sendTo(mock.url("/anything/wire?q=1"), "POST", R"({"a":1})", "application/json");
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->status, 200);
    const auto j = json::parse(result.response->body);
    EXPECT_EQ(j["method"], "POST");
    EXPECT_EQ(j["url"], mock.url("/anything/wire?q=1"));
    EXPECT_EQ(j["json"]["a"], 1);
    EXPECT_FALSE(j["headers"].contains("remote_addr"));
    EXPECT_FALSE(j["headers"].contains("local_addr"));
    EXPECT_EQ(j["headers"]["host"], "127.0.0.1:" + std::to_string(mock.server.port()));

    // The listener is bound to 127.0.0.1 only: another loopback address does not reach it.
    // Linux and Windows route all of 127.0.0.0/8 to loopback, so 127.0.0.2 is reachable there and
    // the request fails because nothing listens on it; macOS has no 127.0.0.2 unless configured.
    const auto other = sendTo("http://127.0.0.2:" + std::to_string(mock.server.port()) + "/json");
    EXPECT_NE(other.error, ErrorKind::None);

    // An error status the route answers without a body gets a JSON error over the wire.
    const auto teapot = sendTo(mock.url("/status/418"));
    ASSERT_EQ(teapot.error, ErrorKind::None) << teapot.message;
    EXPECT_EQ(teapot.response->status, 418);
    EXPECT_TRUE(json::parse(teapot.response->body).contains("error"));

    // A body above 1 MB is refused before the route runs.
    const auto big = sendTo(mock.url("/anything"), "POST", std::string(2 * 1024 * 1024, 'x'));
    ASSERT_EQ(big.error, ErrorKind::None) << big.message;
    EXPECT_EQ(big.response->status, 413);
    EXPECT_EQ(json::parse(big.response->body)["error"], "The request body is larger than 1 MB");
    // A 1xx is not a final response: the connection closes at once instead of the client waiting.
    for (const char* path : {"/status/100", "/status/199"}) {
        const auto t0 = std::chrono::steady_clock::now();
        EXPECT_NE(sendTo(mock.url(path)).error, ErrorKind::None) << path;
        EXPECT_LT(std::chrono::steady_clock::now() - t0, 2s) << path;
    }
    const auto noContent = sendTo(mock.url("/status/204"));
    ASSERT_EQ(noContent.error, ErrorKind::None) << noContent.message;
    EXPECT_EQ(noContent.response->status, 204);
    // ... and the server still answers.
    const auto after = sendTo(mock.url("/bytes/1048576"));
    ASSERT_EQ(after.error, ErrorKind::None) << after.message;
    EXPECT_EQ(after.response->body.size(), 1048576U);

    // Hostile paths over the wire: a 4xx, never a crash.
    for (const char* path :
         {"//evil", "/%2e%2e/", "/status/abc", "/redirect-to?url=http://example.com"}) {
        const auto r = sendTo(mock.url(path));
        ASSERT_EQ(r.error, ErrorKind::None) << path << ": " << r.message;
        EXPECT_GE(r.response->status, 400) << path;
        EXPECT_LT(r.response->status, 500) << path;
    }

    // Redirects followed by the client end on /anything.
    mr::core::Request follow;
    follow.url = mock.url("/redirect/3");
    SendOptions options;
    options.proxy = SendOptions::Proxy::None;
    const auto followed = mr::http::send(follow, options, CancelToken{});
    ASSERT_EQ(followed.error, ErrorKind::None) << followed.message;
    EXPECT_EQ(followed.response->status, 200);
    EXPECT_EQ(json::parse(followed.response->body)["url"], mock.url("/anything"));

    mock.server.stop();
    EXPECT_FALSE(mock.server.isRunning());
    mock.server.stop(); // idempotent
    EXPECT_NE(sendTo(mock.url("/json")).error, ErrorKind::None);
}

TEST(MockServer, RestartsAfterStop) {
    MockServer server;
    for (int i = 0; i < 3; ++i) {
        const auto started = server.start(0);
        ASSERT_TRUE(started.ok) << started.error;
        const auto r = sendTo("http://127.0.0.1:" + std::to_string(server.port()) + "/json");
        ASSERT_EQ(r.error, ErrorKind::None) << r.message;
        server.stop();
    }
}

TEST(MockServer, PortInUse) {
    MockServer first;
    const auto started = first.start(0);
    ASSERT_TRUE(started.ok) << started.error;
    const std::uint16_t port = first.port();

    MockServer second;
    const auto clash = second.start(port);
    EXPECT_FALSE(clash.ok);
    EXPECT_EQ(clash.error, "Port " + std::to_string(port) + " is in use; change it in Preferences");
    EXPECT_FALSE(second.isRunning());
    // The first one still serves.
    EXPECT_EQ(sendTo("http://127.0.0.1:" + std::to_string(port) + "/json").error, ErrorKind::None);

    // Starting a running server again is refused the same way and keeps it running.
    const auto again = first.start(port);
    EXPECT_FALSE(again.ok);
    EXPECT_TRUE(first.isRunning());

    // Once the first one stops, the port can be used at once.
    first.stop();
    const auto retry = second.start(port);
    EXPECT_TRUE(retry.ok) << retry.error;
    EXPECT_TRUE(second.isRunning());
}

TEST(MockServer, RestartsOnTheSamePort) {
    MockServer server;
    ASSERT_TRUE(server.start(0).ok);
    const std::uint16_t port = server.port();
    for (int i = 0; i < 3; ++i) {
        // A 1xx makes the server close the connection itself (its side of it may still be
        // closing when it stops); the same port can still be used again at once.
        const std::string base = "http://127.0.0.1:" + std::to_string(port);
        EXPECT_EQ(sendTo(base + "/json").error, ErrorKind::None);
        (void)sendTo(base + "/status/103");
        server.stop();
        const auto again = server.start(port);
        ASSERT_TRUE(again.ok) << again.error;
        EXPECT_EQ(server.port(), port);
    }

    // A port that another server took after the stop is still reported as in use.
    server.stop();
    MockServer other;
    ASSERT_TRUE(other.start(port).ok);
    const auto clash = server.start(port);
    EXPECT_FALSE(clash.ok);
    EXPECT_EQ(clash.error, "Port " + std::to_string(port) + " is in use; change it in Preferences");
    EXPECT_FALSE(server.isRunning());
}

TEST(MockServer, StopDuringDelayIsPrompt) {
    for (int round = 0; round < 5; ++round) {
        MockServer server;
        const auto started = server.start(0);
        ASSERT_TRUE(started.ok) << started.error;
        const std::string base = "http://127.0.0.1:" + std::to_string(server.port());
        auto delayed =
            std::async(std::launch::async, [base] { return sendTo(base + "/delay/10"); });
        auto bytes =
            std::async(std::launch::async, [base] { return sendTo(base + "/bytes/1048576"); });
        std::this_thread::sleep_for(200ms);
        const auto t0 = std::chrono::steady_clock::now();
        server.stop();
        const auto took = std::chrono::steady_clock::now() - t0;
        EXPECT_LT(took, 1s) << "round " << round;
        EXPECT_FALSE(server.isRunning());
        ASSERT_EQ(delayed.wait_for(5s), std::future_status::ready);
        const auto r = delayed.get();
        if (r.error == ErrorKind::None) {
            EXPECT_NE(r.response->status, 200);
        }
        ASSERT_EQ(bytes.wait_for(5s), std::future_status::ready);
        (void)bytes.get();
    }
}

TEST(MockServer, DestructorStops) {
    std::uint16_t port = 0;
    {
        MockServer server;
        ASSERT_TRUE(server.start(0).ok);
        port = server.port();
    }
    EXPECT_NE(sendTo("http://127.0.0.1:" + std::to_string(port) + "/json").error, ErrorKind::None);
    EXPECT_EQ(mr::http::kMockDefaultPort, 8086);
}

TEST(MockServer, PortHeldOnWildcardIsInUse) {
    [[maybe_unused]] const socket_test::Network network;
    const socket_test::WildcardHolder holder;
    ASSERT_GT(holder.port(), 0);
    MockServer server;
    const auto clash = server.start(static_cast<std::uint16_t>(holder.port()));
    EXPECT_FALSE(clash.ok);
    EXPECT_EQ(clash.error,
              "Port " + std::to_string(holder.port()) + " is in use; change it in Preferences");
    EXPECT_FALSE(server.isRunning());
}

TEST(MockServer, RestartOnSamePortAfterUseWorks) {
    [[maybe_unused]] const socket_test::Network network;
    MockServer server;
    ASSERT_TRUE(server.start(0).ok);
    const std::uint16_t port = server.port();
    for (int i = 0; i < 3; ++i) {
        // A keep-alive connection the client closes last: the server's side ends first (in
        // TIME_WAIT where the system keeps one).
        socket_test::Socket client;
        ASSERT_TRUE(client.connectToLoopback(port));
        ASSERT_TRUE(client.sendAll("GET /json HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"));
        EXPECT_NE(client.readResponse().find("200 OK"), std::string::npos);
        server.stop();
        client.close();
        const auto again = server.start(port);
        ASSERT_TRUE(again.ok) << again.error;
        EXPECT_EQ(server.port(), port);
    }
}

TEST(MockServer, FifthConcurrentDelayGets503) {
    MockServer server;
    ASSERT_TRUE(server.start(0).ok);
    const std::string base = "http://127.0.0.1:" + std::to_string(server.port());
    std::vector<std::future<mr::http::SendResult>> waiting;
    for (int i = 0; i < 4; ++i) {
        waiting.push_back(
            std::async(std::launch::async, [base] { return sendTo(base + "/delay/10"); }));
    }
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (server.waitingDelays() < 4 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(5ms);
    }
    ASSERT_EQ(server.waitingDelays(), 4);

    auto t0 = std::chrono::steady_clock::now();
    const auto fifth = sendTo(base + "/delay/1");
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 1s);
    ASSERT_EQ(fifth.error, ErrorKind::None) << fifth.message;
    EXPECT_EQ(fifth.response->status, 503);
    EXPECT_EQ(fifth.response->body,
              R"({"error":"Too many delayed requests at once (at most 4); try again later"})");

    t0 = std::chrono::steady_clock::now();
    const auto json = sendTo(base + "/json");
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 1s);
    ASSERT_EQ(json.error, ErrorKind::None) << json.message;
    EXPECT_EQ(json.response->status, 200);
    EXPECT_EQ(server.waitingDelays(), 4);

    server.stop();
    for (auto& w : waiting) {
        ASSERT_EQ(w.wait_for(5s), std::future_status::ready);
        const auto r = w.get();
        ASSERT_EQ(r.error, ErrorKind::None) << r.message;
        EXPECT_EQ(r.response->status, 503);
        EXPECT_EQ(r.response->body, R"({"error":"The mock server stopped"})");
    }
}
