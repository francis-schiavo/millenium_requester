#include "mr/http/client.h"
#include "test_server.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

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
        // Parallel ctest runs one process per test: a random value per directory keeps them apart.
        std::random_device rd;
        path_ =
            fs::temp_directory_path() / ("mr_body_test_" + std::to_string(rd()) + "_" +
                                         std::to_string(rd()) + "_" + std::to_string(counter++));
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

std::string utf8(const fs::path& p);

std::string writeFile(const fs::path& p, const std::string& bytes) {
    std::ofstream out(p, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return utf8(p);
}

Request post(const TestServer& s, std::string method = "POST") {
    Request r;
    r.method = std::move(method);
    r.url = s.url("/echo");
    return r;
}

/// UTF-8 text of `p` with '/' separators.
std::string utf8(const fs::path& p) {
    const std::u8string text = p.generic_u8string();
    return {text.begin(), text.end()};
}

std::optional<std::string> getEnv(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) {
        return std::nullopt;
    }
    std::string result(value);
    free(value);
    return result;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::optional<std::string>(value) : std::nullopt;
#endif
}

void setEnv(const char* name, const std::optional<std::string>& value) {
#ifdef _WIN32
    _putenv_s(name, value ? value->c_str() : "");
#else
    if (value) {
        setenv(name, value->c_str(), 1);
    } else {
        unsetenv(name);
    }
#endif
}

/// Clears every proxy environment variable libcurl reads for the life of the guard and restores
/// the previous values afterwards.
class ProxyEnvGuard {
  public:
    ProxyEnvGuard() {
        for (const char* name : kNames) {
            saved_.emplace_back(name, getEnv(name));
            setEnv(name, std::nullopt);
        }
    }
    ~ProxyEnvGuard() {
        for (const auto& [name, value] : saved_) {
            setEnv(name.c_str(), value);
        }
    }
    ProxyEnvGuard(const ProxyEnvGuard&) = delete;
    ProxyEnvGuard& operator=(const ProxyEnvGuard&) = delete;

    /// Sets `name` until the guard ends.
    static void set(const char* name, const std::string& value) { setEnv(name, value); }

  private:
    static constexpr std::array<const char*, 8> kNames = {
        "http_proxy", "HTTP_PROXY", "https_proxy", "HTTPS_PROXY",
        "all_proxy",  "ALL_PROXY",  "no_proxy",    "NO_PROXY"};
    std::vector<std::pair<std::string, std::optional<std::string>>> saved_;
};

} // namespace

TEST(HttpBody, FormBodyIsUrlEncoded) {
    Seen seen;
    TestServer s;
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
    Seen seen;
    TestServer s;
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
    Seen seen;
    TestServer s;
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
    Seen seen;
    TestServer s;
    addEcho(s, seen);
    const TempDir dir;
    const std::string missing = utf8(dir.path() / "nope.bin");
    Request r = post(s);
    r.body.kind = BodyKind::File;
    r.body.filePath = missing;
    const auto result = mr::http::send(r, {}, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::Other);
    EXPECT_EQ(result.message.rfind("Cannot read file " + missing + ": ", 0), 0U) << result.message;
    EXPECT_EQ(seen.count.load(), 0);
}

TEST(HttpBody, MissingMultipartFileFailsBeforeSending) {
    Seen seen;
    TestServer s;
    addEcho(s, seen);
    const TempDir dir;
    const std::string missing = utf8(dir.path() / "nope.bin");
    Request r = post(s);
    r.body.kind = BodyKind::Multipart;
    r.body.fields = {{"t", "x", true, false, ""}, {"f", missing, true, true, ""}};
    const auto result = mr::http::send(r, {}, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::Other);
    EXPECT_EQ(result.message.rfind("Cannot read file " + missing + ": ", 0), 0U) << result.message;
    EXPECT_EQ(seen.count.load(), 0);
}

TEST(HttpBody, DirectoryAsBodyFileFailsBeforeSending) {
    Seen seen;
    TestServer s;
    addEcho(s, seen);
    const TempDir dir;
    Request r = post(s);
    r.body.kind = BodyKind::File;
    r.body.filePath = utf8(dir.path());
    const auto result = mr::http::send(r, {}, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::Other);
    EXPECT_EQ(result.message.rfind("Cannot read file ", 0), 0U) << result.message;
    EXPECT_EQ(seen.count.load(), 0);
}

TEST(HttpBody, EmptyPostWithUserContentTypeKeepsIt) {
    Seen seen;
    TestServer s;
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
    Seen seen;
    TestServer s;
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
    std::mutex mutex;
    std::string target;
    TestServer proxy;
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
    // A port nothing listens on: using it as proxy would fail the request.
    int deadPort = 0;
    {
        const TestServer temp;
        deadPort = temp.port();
    }
    const ProxyEnvGuard env;
    ProxyEnvGuard::set("http_proxy", "http://127.0.0.1:" + std::to_string(deadPort));
    SendOptions options;
    Request r;
    r.url = "http://example.test:" + std::to_string(s.port()) + "/hello";
    // Sanity: System mode uses the dead proxy and fails.
    options.proxy = SendOptions::Proxy::System;
    const auto viaEnv = mr::http::send(r, options, CancelToken{});
    options.proxy = SendOptions::Proxy::None;
    r.url = s.url("/hello");
    const auto direct = mr::http::send(r, options, CancelToken{});
    EXPECT_NE(viaEnv.error, ErrorKind::None);
    ASSERT_EQ(direct.error, ErrorKind::None) << direct.message;
    EXPECT_EQ(direct.response->body, "direct");
}

TEST(HttpProxy, SystemModeUsesEnvironmentVariables) {
    std::mutex mutex;
    std::string target;
    TestServer proxy;
    proxy.server().Get(R"(.*)", [&](const httplib::Request& req, httplib::Response& res) {
        const std::lock_guard<std::mutex> lock(mutex);
        target = req.target;
        res.set_content("via env proxy", "text/plain");
    });
    const ProxyEnvGuard env;
    ProxyEnvGuard::set("http_proxy", "http://127.0.0.1:" + std::to_string(proxy.port()));
    Request r;
    r.url = "http://example.test/env";
    const auto result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    EXPECT_EQ(result.response->body, "via env proxy");
    const std::lock_guard<std::mutex> lock(mutex);
    EXPECT_EQ(target, "http://example.test/env");
}

TEST(HttpProxy, ManualProxyWithoutUrlFailsBeforeSending) {
    Seen seen;
    TestServer s;
    addEcho(s, seen);
    SendOptions options;
    options.proxy = SendOptions::Proxy::Manual;
    const auto result = mr::http::send(post(s), options, CancelToken{});
    EXPECT_EQ(result.error, ErrorKind::Other);
    EXPECT_EQ(result.message, "Manual proxy needs a proxy URL");
    EXPECT_EQ(seen.count.load(), 0);
}

TEST(HttpBody, MultipartIgnoresUserContentTypeHeader) {
    Seen seen;
    TestServer s;
    addEcho(s, seen);
    Request r = post(s);
    r.headers = {{"content-type", "application/json", true}};
    r.body.kind = BodyKind::Multipart;
    r.body.fields = {{"t", "x", true, false, ""}};
    const auto result = mr::http::send(r, {}, CancelToken{});
    ASSERT_EQ(result.error, ErrorKind::None) << result.message;
    const std::lock_guard<std::mutex> lock(seen.mutex);
    EXPECT_NE(seen.contentType.find("boundary="), std::string::npos) << seen.contentType;
    ASSERT_TRUE(seen.files.count("t"));
    EXPECT_EQ(seen.files.find("t")->second.content, "x");
}

TEST(HttpTls, ClientCertMissingFileIsReported) {
    Seen seen;
    TestServer s;
    addEcho(s, seen);
    const TempDir dir;
    const std::string cert = utf8(dir.path() / "client.pem");
    SendOptions options;
    options.clientCert = cert;
    const auto result = mr::http::send(post(s), options, CancelToken{});
    EXPECT_TRUE(result.error == ErrorKind::Tls || result.error == ErrorKind::Other);
    EXPECT_NE(result.message.find(cert), std::string::npos) << result.message;
    EXPECT_EQ(seen.count.load(), 0);
}

TEST(HttpTls, ClientCertUnderNonAsciiFolder) {
    // Windows is where this matters (libcurl would open the path in the ANSI code page); the
    // checks hold on every platform, so they run everywhere.
    Seen seen;
    TestServer s;
    addEcho(s, seen);
    const TempDir dir;
    const fs::path folder = dir.path() / fs::path(u8"s\u00e9rtificat");
    fs::create_directories(folder);
    for (const auto* what : {"client certificate", "client key"}) {
        const std::string isCert = what;
        const fs::path file = folder / (isCert == "client certificate" ? "client.pem" : "key.pem");
        const std::string path = utf8(file);
        const std::string missing = "Cannot read " + isCert + " " + path;
        SendOptions options;
        (isCert == "client certificate" ? options.clientCert : options.clientKey) = path;
        const auto absent = mr::http::send(post(s), options, CancelToken{});
        EXPECT_EQ(absent.error, ErrorKind::Other);
        EXPECT_TRUE(absent.message.starts_with(missing)) << absent.message;
        writeFile(file, "-----BEGIN CERTIFICATE-----\nAAAA\n-----END CERTIFICATE-----\n");
        const auto present = mr::http::send(post(s), options, CancelToken{});
        EXPECT_FALSE(present.message.starts_with(missing)) << present.message;
    }
}
