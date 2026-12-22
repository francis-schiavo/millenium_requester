#include "mr/http/client.h"
#include "test_server.h"

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <stdlib.h>
#endif

namespace {

namespace fs = std::filesystem;
using mr::core::BodyKind;
using mr::core::FormField;
using mr::core::Header;
using mr::core::Request;
using mr::http::CancelToken;
using mr::http::ErrorKind;
using mr::http::SendOptions;

/// What the echo server saw of the last request.
struct Seen {
    std::mutex mutex;
    std::string method;
    std::string target;
    std::string body;
    std::string contentType;
    std::string contentLength;
    bool hasContentType = false;
    httplib::MultipartFormDataMap files;
    std::atomic<int> count{0};
};

/// Registers handlers for every method on `/echo` that record the request in `seen`.
void addEcho(TestServer& s, Seen& seen) {
    const auto record = [&seen](const httplib::Request& req, httplib::Response& res) {
        const std::lock_guard<std::mutex> lock(seen.mutex);
        seen.method = req.method;
        seen.target = req.target;
        seen.body = req.body;
        seen.hasContentType = req.has_header("Content-Type");
        seen.contentType = req.get_header_value("Content-Type");
        seen.contentLength = req.get_header_value("Content-Length");
        seen.files = req.files;
        ++seen.count;
        res.set_content("ok", "text/plain");
    };
    s.server().Post("/echo", record);
    s.server().Put("/echo", record);
    s.server().Patch("/echo", record);
}

/// A temp directory removed on destruction.
class TempDir {
  public:
    TempDir() {
        static std::atomic<int> counter{0};
        path_ = fs::temp_directory_path() /
                ("mr_body_test_" + std::to_string(static_cast<long long>(std::rand())) + "_" +
                 std::to_string(counter++));
        fs::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    [[nodiscard]] const fs::path& path() const { return path_; }

  private:
    fs::path path_;
};

std::string writeFile(const fs::path& p, const std::string& bytes) {
    std::ofstream out(p, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return p.generic_string();
}

Request post(const TestServer& s, std::string method = "POST") {
    Request r;
    r.method = std::move(method);
    r.url = s.url("/echo");
    return r;
}

void setEnv(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

void clearEnv(const char* name) {
#ifdef _WIN32
    _putenv_s(name, "");
#else
    unsetenv(name);
#endif
}

} // namespace

TEST(HttpBody, FormBodyIsUrlEncoded) {
    TestServer s;
    Seen seen;
    addEcho(s, seen);
    Request r = post(s);
    r.body.kind = BodyKind::Form;
    r.body.fields = {{"a", "1", true, false, ""},
                     {"b", "x y&z", true, false, ""},
                     {"off", "no", false, false, ""}};
    const auto result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    const std::lock_guard<std::mutex> lock(seen.mutex);
    EXPECT_EQ(seen.body, "a=1&b=x%20y%26z");
    EXPECT_EQ(seen.contentType, "application/x-www-form-urlencoded");
}

TEST(HttpBody, MultipartSendsTextAndFileParts) {
    TestServer s;
    Seen seen;
    addEcho(s, seen);
    const TempDir dir;
    const std::string path = writeFile(dir.path() / "data.csv", std::string("a,b\0c\n", 6));
    Request r = post(s);
    r.body.kind = BodyKind::Multipart;
    r.body.fields = {{"title", "hello", true, false, ""},
                     {"upload", path, true, true, "text/csv"},
                     {"skipped", "x", false, false, ""}};
    const auto result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    const std::lock_guard<std::mutex> lock(seen.mutex);
    EXPECT_EQ(seen.contentType.rfind("multipart/form-data; boundary=", 0), 0U) << seen.contentType;
    ASSERT_TRUE(seen.files.count("title"));
    EXPECT_EQ(seen.files.find("title")->second.content, "hello");
    ASSERT_TRUE(seen.files.count("upload"));
    const auto& file = seen.files.find("upload")->second;
    EXPECT_EQ(file.filename, "data.csv");
    EXPECT_EQ(file.content, std::string("a,b\0c\n", 6));
    EXPECT_EQ(file.content_type, "text/csv");
    EXPECT_FALSE(seen.files.count("skipped"));
}

TEST(HttpBody, FileBodyStreamsBytes) {
    TestServer s;
    Seen seen;
    addEcho(s, seen);
    const TempDir dir;
    std::string bytes(3 * 1024 * 1024, '\0');
    for (std::size_t i = 0; i < bytes.size(); i += 7) {
        bytes[i] = static_cast<char>(i % 251);
    }
    Request r = post(s, "PUT");
    r.body.kind = BodyKind::File;
    r.body.filePath = writeFile(dir.path() / "blob.bin", bytes);
    auto result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    {
        const std::lock_guard<std::mutex> lock(seen.mutex);
        EXPECT_EQ(seen.method, "PUT");
        EXPECT_TRUE(seen.body == bytes);
        EXPECT_EQ(seen.contentType, "application/octet-stream");
    }
    r.method = "POST";
    r.body.contentType = "image/png";
    result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    const std::lock_guard<std::mutex> lock(seen.mutex);
    EXPECT_EQ(seen.method, "POST");
    EXPECT_TRUE(seen.body == bytes);
    EXPECT_EQ(seen.contentType, "image/png");
}

TEST(HttpBody, MissingBodyFileFailsBeforeSending) {
    TestServer s;
    Seen seen;
    addEcho(s, seen);
    const TempDir dir;
    const std::string missing = (dir.path() / "nope.bin").generic_string();
    Request r = post(s);
    r.body.kind = BodyKind::File;
    r.body.filePath = missing;
    const auto result = mr::http::send(r, {}, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::Other);
    EXPECT_EQ(result.message.rfind("Cannot read file " + missing + ": ", 0), 0U) << result.message;
    EXPECT_EQ(seen.count.load(), 0);
}

TEST(HttpBody, MissingMultipartFileFailsBeforeSending) {
    TestServer s;
    Seen seen;
    addEcho(s, seen);
    const TempDir dir;
    const std::string missing = (dir.path() / "nope.bin").generic_string();
    Request r = post(s);
    r.body.kind = BodyKind::Multipart;
    r.body.fields = {{"t", "x", true, false, ""}, {"f", missing, true, true, ""}};
    const auto result = mr::http::send(r, {}, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::Other);
    EXPECT_EQ(result.message.rfind("Cannot read file " + missing + ": ", 0), 0U) << result.message;
    EXPECT_EQ(seen.count.load(), 0);
}

TEST(HttpBody, DirectoryAsBodyFileFailsBeforeSending) {
    TestServer s;
    Seen seen;
    addEcho(s, seen);
    const TempDir dir;
    Request r = post(s);
    r.body.kind = BodyKind::File;
    r.body.filePath = dir.path().generic_string();
    const auto result = mr::http::send(r, {}, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::Other);
    EXPECT_EQ(result.message.rfind("Cannot read file ", 0), 0U) << result.message;
    EXPECT_EQ(seen.count.load(), 0);
}

TEST(HttpBody, EmptyPostWithUserContentTypeKeepsIt) {
    TestServer s;
    Seen seen;
    addEcho(s, seen);
    Request r = post(s);
    r.headers = {{"Content-Type", "application/x-custom", true}};
    const auto result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    const std::lock_guard<std::mutex> lock(seen.mutex);
    EXPECT_EQ(seen.contentType, "application/x-custom");
    EXPECT_EQ(seen.body, "");
}

TEST(HttpBody, EmptyPutAndPatchSendNoContentType) {
    TestServer s;
    Seen seen;
    addEcho(s, seen);
    for (const char* method : {"PUT", "PATCH"}) {
        const auto result = mr::http::send(post(s, method), {}, CancelToken{});
        ASSERT_EQ(result.error, ErrorKind::None) << result.message;
        const std::lock_guard<std::mutex> lock(seen.mutex);
        EXPECT_EQ(seen.method, method);
        EXPECT_FALSE(seen.hasContentType) << method << ": " << seen.contentType;
        EXPECT_EQ(seen.contentLength, "0") << method;
    }
}

TEST(HttpProxy, ManualProxyIsUsed) {
    TestServer proxy;
    std::mutex mutex;
    std::string target;
    proxy.server().Get(R"(.*)", [&](const httplib::Request& req, httplib::Response& res) {
        const std::lock_guard<std::mutex> lock(mutex);
        target = req.target;
        res.set_content("via proxy", "text/plain");
    });
    Request r;
    r.url = "http://example.test/x";
    SendOptions options;
    options.proxy = SendOptions::Proxy::Manual;
    options.proxyUrl = "http://127.0.0.1:" + std::to_string(proxy.port());
    const auto result = mr::http::send(r, options, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->body, "via proxy");
    const std::lock_guard<std::mutex> lock(mutex);
    EXPECT_EQ(target, "http://example.test/x");
}

TEST(HttpProxy, ProxyNoneBypassesEnvironmentProxy) {
    TestServer s;
    s.server().Get("/hello", [](const httplib::Request&, httplib::Response& res) {
        res.set_content("direct", "text/plain");
    });
    const char* old = std::getenv("http_proxy");
    const bool hadPrevious = old != nullptr;
    const std::string previous = hadPrevious ? old : "";
    // Point the proxy at a port nothing listens on.
    int deadPort = 0;
    {
        TestServer temp;
        deadPort = temp.port();
    }
    setEnv("http_proxy", ("http://127.0.0.1:" + std::to_string(deadPort)).c_str());
    SendOptions options;
    Request r;
    r.url = "http://example.test:" + std::to_string(s.port()) + "/hello";
    // Sanity: with the System mode the dead proxy is used and the request fails.
    options.proxy = SendOptions::Proxy::System;
    const auto viaEnv = mr::http::send(r, options, CancelToken{});
    options.proxy = SendOptions::Proxy::None;
    r.url = s.url("/hello");
    const auto direct = mr::http::send(r, options, CancelToken{});
    if (hadPrevious) {
        setEnv("http_proxy", previous.c_str());
    } else {
        clearEnv("http_proxy");
    }
    EXPECT_NE(viaEnv.error, ErrorKind::None);
    ASSERT_EQ(direct.error, ErrorKind::None) << direct.message;
    EXPECT_EQ(direct.response->body, "direct");
}

TEST(HttpTls, ClientCertMissingFileIsReported) {
    TestServer s;
    Seen seen;
    addEcho(s, seen);
    const TempDir dir;
    const std::string cert = (dir.path() / "client.pem").generic_string();
    SendOptions options;
    options.clientCert = cert;
    const auto result = mr::http::send(post(s), options, CancelToken{});
    EXPECT_TRUE(result.error == ErrorKind::Tls || result.error == ErrorKind::Other);
    EXPECT_NE(result.message.find(cert), std::string::npos) << result.message;
    EXPECT_EQ(seen.count.load(), 0);
}
