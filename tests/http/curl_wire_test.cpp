#include "test_server.h"

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <mr/core/curl_export.h>
#include <mutex>
#include <string>

namespace {

using mr::core::BodyKind;
using mr::core::Request;

#ifdef __linux__
/// Runs `command` in /bin/sh and returns true when it exits with status 0.
bool runShell(const std::string& command) {
    std::string escaped;
    for (const char c : command) {
        escaped += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
    FILE* pipe = popen(("/bin/sh -c '" + escaped + "' 2>&1").c_str(), "r");
    if (pipe == nullptr) {
        return false;
    }
    std::array<char, 256> buffer{};
    while (fread(buffer.data(), 1, buffer.size(), pipe) > 0) {
    }
    return pclose(pipe) == 0;
}
#endif

} // namespace

TEST(CurlWire, CopyAsCurlMultipartReachesServer) {
#ifndef __linux__
    GTEST_SKIP() << "needs /bin/sh";
#else
    if (!runShell("command -v curl >/dev/null")) {
        GTEST_SKIP() << "curl is not installed";
    }
    const auto dir = std::filesystem::temp_directory_path() / "mr_curl_wire_test";
    std::filesystem::create_directories(dir);
    const auto file = dir / "part.txt";
    {
        std::ofstream out(file, std::ios::binary);
        out << "file-content";
    }

    TestServer server;
    std::mutex mutex;
    httplib::Request seen;
    server.server().Post("/m", [&](const httplib::Request& req, httplib::Response& res) {
        const std::lock_guard<std::mutex> lock(mutex);
        seen = req;
        res.set_content("ok", "text/plain");
    });

    Request r;
    r.method = "POST";
    r.url = server.url("/m");
    r.headers = {{"X-Empty", "", true}};
    r.body.kind = BodyKind::Multipart;
    r.body.fields = {{"a", "@secret;x\"y", true, false, "text/plain"},
                     {"b", "plain", true, false, "text/plain; charset=utf-8"},
                     {"f", file.string(), true, true, "text/a,b"},
                     {"c", "<notafile", true, false, ""}};
    const bool ok = runShell(mr::core::toCurl(r) + " --silent --show-error");
    std::filesystem::remove_all(dir);
    ASSERT_TRUE(ok);

    const std::lock_guard<std::mutex> lock(mutex);
    ASSERT_TRUE(seen.has_header("X-Empty"));
    EXPECT_EQ(seen.get_header_value("X-Empty"), "");
    const auto part = [&](const std::string& name) { return seen.get_file_value(name); };
    ASSERT_TRUE(seen.has_file("a"));
    EXPECT_EQ(part("a").content, "@secret;x\"y");
    EXPECT_EQ(part("a").content_type, "text/plain");
    ASSERT_TRUE(seen.has_file("b"));
    EXPECT_EQ(part("b").content, "plain");
    EXPECT_EQ(part("b").content_type, "text/plain; charset=utf-8");
    ASSERT_TRUE(seen.has_file("f"));
    EXPECT_EQ(part("f").content, "file-content");
    EXPECT_EQ(part("f").content_type, "text/a,b");
    ASSERT_TRUE(seen.has_file("c"));
    EXPECT_EQ(part("c").content, "<notafile");
#endif
}
