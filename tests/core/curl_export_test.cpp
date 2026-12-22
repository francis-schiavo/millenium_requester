#include <array>
#include <cstdio>
#include <gtest/gtest.h>
#include <mr/core/curl_export.h>
#include <mr/core/variables.h>
#include <string>
#include <vector>

using namespace mr::core;

namespace {

std::vector<std::string> splitNul(const std::string& text) {
    std::vector<std::string> parts;
    std::string current;
    for (const char c : text) {
        if (c == '\0') {
            parts.push_back(current);
            current.clear();
        } else {
            current += c;
        }
    }
    return parts;
}

Request quotingRequest() {
    Request r;
    r.method = "POST";
    r.url = "http://h/a'b?x=$HOME";
    r.headers = {{"X", "it's \"q\"\nnext", true}, {"Off", "no", false}};
    r.body.kind = BodyKind::Raw;
    r.body.contentType = "text/plain";
    r.body.text = "line1\nline2 \\ é";
    return r;
}

} // namespace

TEST(CurlExport, CurlCommandQuotesForPosixShells) {
    const auto command = toCurl(quotingRequest());
    EXPECT_EQ(command, "curl 'http://h/a'\\''b?x=$HOME' \\\n"
                       "--header 'X: it'\\''s \"q\"\nnext' \\\n"
                       "--header 'Content-Type: text/plain' \\\n"
                       "--data-raw 'line1\nline2 \\ é'");
    EXPECT_NE(command.back(), '\n');

#ifndef __linux__
    GTEST_SKIP() << "needs /bin/sh";
#else
    const std::string script = "printf '%s\\0'" + command.substr(4);
    const std::string full = "/bin/sh -c '" + [&] {
        std::string escaped;
        for (const char c : script) {
            escaped += c == '\'' ? std::string("'\\''") : std::string(1, c);
        }
        return escaped;
    }() + "'";
    std::string output;
    FILE* pipe = popen(full.c_str(), "r");
    ASSERT_NE(pipe, nullptr);
    std::array<char, 256> buffer{};
    std::size_t n = 0;
    while ((n = fread(buffer.data(), 1, buffer.size(), pipe)) > 0) {
        output.append(buffer.data(), n);
    }
    ASSERT_EQ(pclose(pipe), 0);
    const std::vector<std::string> expected{
        "http://h/a'b?x=$HOME",     "--header",   "X: it's \"q\"\nnext", "--header",
        "Content-Type: text/plain", "--data-raw", "line1\nline2 \\ é"};
    // "--request" is implied for POST with a body, so the arguments are exactly these.
    EXPECT_EQ(splitNul(output), expected);
#endif
}

TEST(CurlExport, CurlCommandPerBodyKind) {
    Request json;
    json.method = "PUT";
    json.url = "http://h/j";
    json.body.kind = BodyKind::Json;
    json.body.text = R"({"a":1})";
    EXPECT_EQ(toCurl(json), "curl 'http://h/j' \\\n"
                            "--request 'PUT' \\\n"
                            "--header 'Content-Type: application/json' \\\n"
                            "--data-raw '{\"a\":1}'");

    Request form;
    form.method = "POST";
    form.url = "http://h/f";
    form.body.kind = BodyKind::Form;
    form.body.fields = {{"a b", "x&y", true, false, ""}, {"off", "1", false, false, ""}};
    EXPECT_EQ(toCurl(form), "curl 'http://h/f' \\\n"
                            "--data-urlencode 'a%20b=x&y'");

    Request multi;
    multi.method = "POST";
    multi.url = "http://h/m";
    multi.body.kind = BodyKind::Multipart;
    multi.body.fields = {{"note", "hi", true, false, ""},
                         {"up", "/tmp/a b.png", true, true, "image/png"},
                         {"raw", "@literal", true, false, ""}};
    EXPECT_EQ(toCurl(multi), "curl 'http://h/m' \\\n"
                             "--form 'note=hi' \\\n"
                             "--form 'up=@/tmp/a b.png;type=image/png' \\\n"
                             "--form-string 'raw=@literal'");

    Request file;
    file.method = "POST";
    file.url = "http://h/b";
    file.body.kind = BodyKind::File;
    file.body.filePath = "/tmp/data.bin";
    EXPECT_EQ(toCurl(file), "curl 'http://h/b' \\\n"
                            "--header 'Content-Type: application/octet-stream' \\\n"
                            "--data-binary '@/tmp/data.bin'");
}

TEST(CurlExport, MethodAndOptions) {
    Request r;
    r.url = "http://h/";
    EXPECT_EQ(toCurl(r), "curl 'http://h/'");
    r.method = "DELETE";
    r.options.followRedirects = true;
    r.options.verifyTls = false;
    r.options.timeoutMs = 1500;
    EXPECT_EQ(toCurl(r), "curl 'http://h/' \\\n"
                         "--request 'DELETE' \\\n"
                         "--location \\\n"
                         "--insecure \\\n"
                         "--max-time 1.5");
    r.options.timeoutMs = 30000;
    EXPECT_NE(toCurl(r).find("--max-time 30"), std::string::npos);
    r.options.timeoutMs = 250;
    EXPECT_NE(toCurl(r).find("--max-time 0.25"), std::string::npos);
}

TEST(CurlExport, UserContentTypeHeaderIsNotDuplicated) {
    Request r;
    r.method = "POST";
    r.url = "http://h/";
    r.headers = {{"content-type", "application/vnd.x+json", true}};
    r.body.kind = BodyKind::Json;
    r.body.text = "{}";
    EXPECT_EQ(toCurl(r), "curl 'http://h/' \\\n"
                         "--header 'content-type: application/vnd.x+json' \\\n"
                         "--data-raw '{}'");
}

TEST(CurlExport, ResolveRequestCoversNewFields) {
    VariableScopes scopes;
    scopes.push({{"v", "VAL"}});
    Request r;
    r.body.kind = BodyKind::Multipart;
    r.body.filePath = "{{v}}.bin";
    r.body.fields = {{"{{v}}", "{{v}}", true, false, ""}};
    r.auth.kind = AuthKind::Basic;
    r.auth.username = "{{v}}";
    r.auth.password = "{{v}}";
    r.auth.token = "{{v}}";
    r.auth.keyName = "{{v}}";
    r.auth.keyValue = "{{v}}";
    r.options.proxyUrl = "http://{{v}}:8080";
    std::vector<std::string> unresolved;
    const auto out = resolveRequest(r, scopes, unresolved);
    EXPECT_EQ(out.body.filePath, "VAL.bin");
    EXPECT_EQ(out.body.fields[0].name, "VAL");
    EXPECT_EQ(out.body.fields[0].value, "VAL");
    EXPECT_EQ(out.auth.username, "VAL");
    EXPECT_EQ(out.auth.password, "VAL");
    EXPECT_EQ(out.auth.token, "VAL");
    EXPECT_EQ(out.auth.keyName, "VAL");
    EXPECT_EQ(out.auth.keyValue, "VAL");
    EXPECT_EQ(*out.options.proxyUrl, "http://VAL:8080");
    EXPECT_TRUE(unresolved.empty());
}
