#include <array>
#include <cstdio>
#include <gtest/gtest.h>
#include <mr/core/curl_export.h>
#include <mr/core/variables.h>
#include <string>
#include <vector>

using namespace mr::core;

namespace {

#ifdef __linux__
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
#endif

/// Runs `command` through /bin/sh with `curl` replaced by `printf '%s\0'` and returns the
/// arguments curl would receive. False when not on Linux.
bool shArguments(const std::string& command, std::vector<std::string>& args) {
#ifndef __linux__
    (void)command;
    (void)args;
    return false;
#else
    const std::string script = "printf '%s\\0'" + command.substr(4);
    std::string escaped;
    for (const char c : script) {
        escaped += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
    const std::string full = "/bin/sh -c '" + escaped + "'";
    std::string output;
    FILE* pipe = popen(full.c_str(), "r");
    if (pipe == nullptr) {
        return false;
    }
    std::array<char, 256> buffer{};
    std::size_t n = 0;
    while ((n = fread(buffer.data(), 1, buffer.size(), pipe)) > 0) {
        output.append(buffer.data(), n);
    }
    pclose(pipe);
    args = splitNul(output);
    return true;
#endif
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
                       "--globoff \\\n"
                       "--header 'X: it'\\''s \"q\"\nnext' \\\n"
                       "--header 'Content-Type: text/plain' \\\n"
                       "--data-raw 'line1\nline2 \\ é'");
    EXPECT_NE(command.back(), '\n');

    std::vector<std::string> args;
    if (!shArguments(command, args)) {
        GTEST_SKIP() << "needs /bin/sh";
    }
    const std::vector<std::string> expected{
        "http://h/a'b?x=$HOME", "--globoff",        "--header",
        "X: it's \"q\"\nnext",  "--header",         "Content-Type: text/plain",
        "--data-raw",           "line1\nline2 \\ é"};
    // "--request" is implied for POST with a body, so the arguments are exactly these.
    EXPECT_EQ(args, expected);
}

TEST(CurlExport, CurlCommandPerBodyKind) {
    Request json;
    json.method = "PUT";
    json.url = "http://h/j";
    json.body.kind = BodyKind::Json;
    json.body.text = R"({"a":1})";
    EXPECT_EQ(toCurl(json), "curl 'http://h/j' \\\n"
                            "--globoff \\\n"
                            "--request 'PUT' \\\n"
                            "--header 'Content-Type: application/json' \\\n"
                            "--data-raw '{\"a\":1}'");

    Request form;
    form.method = "POST";
    form.url = "http://h/f";
    form.body.kind = BodyKind::Form;
    form.body.fields = {{"a b", "x&y", true, false, ""}, {"off", "1", false, false, ""}};
    EXPECT_EQ(toCurl(form), "curl 'http://h/f' \\\n"
                            "--globoff \\\n"
                            "--data-urlencode 'a%20b=x&y'");

    Request multi;
    multi.method = "POST";
    multi.url = "http://h/m";
    multi.body.kind = BodyKind::Multipart;
    multi.body.fields = {{"note", "hi", true, false, ""},
                         {"up", "/tmp/a b.png", true, true, "image/png"},
                         {"raw", "@literal", true, false, ""}};
    EXPECT_EQ(toCurl(multi), "curl 'http://h/m' \\\n"
                             "--globoff \\\n"
                             "--form 'note=hi' \\\n"
                             "--form 'up=@/tmp/a b.png;type=image/png' \\\n"
                             "--form-string 'raw=@literal'");

    Request file;
    file.method = "POST";
    file.url = "http://h/b";
    file.body.kind = BodyKind::File;
    file.body.filePath = "/tmp/data.bin";
    EXPECT_EQ(toCurl(file), "curl 'http://h/b' \\\n"
                            "--globoff \\\n"
                            "--header 'Content-Type: application/octet-stream' \\\n"
                            "--data-binary '@/tmp/data.bin'");
}

TEST(CurlExport, HeadWithBodyUsesHeadAndDropsBody) {
    Request r;
    r.method = "HEAD";
    r.url = "http://h/x";
    r.body.kind = BodyKind::Json;
    r.body.text = "{}";
    const auto cmd = toCurl(r);
    EXPECT_NE(cmd.find("--head"), std::string::npos) << cmd;
    EXPECT_EQ(cmd.find("--request"), std::string::npos) << cmd;
    EXPECT_EQ(cmd.find("--data-raw"), std::string::npos) << cmd;
    EXPECT_TRUE(curlLeavesOutBody(r));
    r.body = {};
    EXPECT_FALSE(curlLeavesOutBody(r));
}

TEST(CurlExport, HeadWithJsonBodyHasNoContentType) {
    Request r;
    r.method = "HEAD";
    r.url = "http://h/x";
    r.body.kind = BodyKind::Json;
    r.body.text = "{\"a\":1}";
    const auto cmd = toCurl(r);
    EXPECT_EQ(cmd.find("Content-Type"), std::string::npos) << cmd;
    EXPECT_EQ(cmd, "curl 'http://h/x' \\\n--globoff \\\n--head");
}

TEST(CurlExport, MethodAndOptions) {
    Request r;
    r.url = "http://h/";
    EXPECT_EQ(toCurl(r), "curl 'http://h/' \\\n--globoff");
    r.method = "DELETE";
    r.options.followRedirects = true;
    r.options.verifyTls = false;
    r.options.timeoutMs = 1500;
    EXPECT_EQ(toCurl(r), "curl 'http://h/' \\\n"
                         "--globoff \\\n"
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
                         "--globoff \\\n"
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
    r.auth.kind = AuthKind::ApiKey; // only the fields of the kind are resolved
    r.auth.username = "{{v}}";
    r.auth.password = "{{v}}";
    r.auth.token = "{{v}}";
    r.auth.keyName = "{{v}}";
    r.auth.keyValue = "{{v}}";
    r.options.proxy = ProxyMode::Manual;
    r.options.proxyUrl = "http://{{v}}:8080";
    std::vector<std::string> unresolved;
    const auto out = resolveRequest(r, scopes, unresolved);
    EXPECT_EQ(out.body.filePath, "VAL.bin");
    EXPECT_EQ(out.body.fields[0].name, "VAL");
    EXPECT_EQ(out.body.fields[0].value, "VAL");
    EXPECT_EQ(out.auth.username, "{{v}}");
    EXPECT_EQ(out.auth.password, "{{v}}");
    EXPECT_EQ(out.auth.token, "{{v}}");
    EXPECT_EQ(out.auth.keyName, "VAL");
    EXPECT_EQ(out.auth.keyValue, "VAL");
    EXPECT_EQ(*out.options.proxyUrl, "http://VAL:8080");
    EXPECT_TRUE(unresolved.empty());
}

TEST(CurlExport, SpecialMultipartTextWithTypeIsQuotedAsText) {
    Request r;
    r.method = "POST";
    r.url = "http://h/m";
    r.body.kind = BodyKind::Multipart;
    r.body.fields = {{"a", "@secret;x\"y", true, false, "text/plain"},
                     {"b", "plain", true, false, "text/plain; charset=utf-8"},
                     {"f", "/tmp/x.txt", true, true, "text/a,b"}};
    const auto command = toCurl(r);
    EXPECT_EQ(command, "curl 'http://h/m' \\\n"
                       "--globoff \\\n"
                       "--form 'a=\"@secret;x\\\"y\";type=text/plain' \\\n"
                       "--form 'b=plain;headers=\"Content-Type: text/plain; charset=utf-8\"' \\\n"
                       "--form 'f=@/tmp/x.txt;headers=\"Content-Type: text/a,b\"'");
    std::vector<std::string> args;
    if (shArguments(command, args)) {
        ASSERT_EQ(args.size(), 8U);
        EXPECT_EQ(args[0], "http://h/m");
        EXPECT_EQ(args[1], "--globoff");
        EXPECT_EQ(args[2], "--form");
        EXPECT_EQ(args[3], "a=\"@secret;x\\\"y\";type=text/plain");
        EXPECT_EQ(args[4], "--form");
        EXPECT_EQ(args[5], "b=plain;headers=\"Content-Type: text/plain; charset=utf-8\"");
        EXPECT_EQ(args[6], "--form");
        EXPECT_EQ(args[7], "f=@/tmp/x.txt;headers=\"Content-Type: text/a,b\"");
    }
}

TEST(CurlExport, GlobbingIsOffAndUnusualUrlsAreSafe) {
    Request r;
    r.url = "http://h/{a,b}/[1-2]";
    auto command = toCurl(r);
    EXPECT_EQ(command, "curl 'http://h/{a,b}/[1-2]' \\\n--globoff");
    std::vector<std::string> args;
    if (shArguments(command, args)) {
        EXPECT_EQ(args, (std::vector<std::string>{"http://h/{a,b}/[1-2]", "--globoff"}));
    }
    r.url = "-evil";
    EXPECT_EQ(toCurl(r), "curl --url '-evil' \\\n--globoff");
}

TEST(CurlExport, MethodEdgeCases) {
    Request r;
    r.url = "http://h/";
    r.method = "POST";
    r.body.kind = BodyKind::Form;
    r.body.fields = {{"a", "1", false, false, ""}};
    EXPECT_EQ(toCurl(r), "curl 'http://h/' \\\n--globoff \\\n--request 'POST'");
    r.body = {};
    r.method = "HEAD";
    EXPECT_EQ(toCurl(r), "curl 'http://h/' \\\n--globoff \\\n--head");
}

TEST(CurlExport, EmptyHeaderValueUsesSemicolonSyntax) {
    Request r;
    r.url = "http://h/";
    r.headers = {{"X-Empty", "", true}};
    EXPECT_EQ(toCurl(r), "curl 'http://h/' \\\n--globoff \\\n--header 'X-Empty;'");
}

TEST(CurlExport, MultipartNamesWithSyntaxCharactersArePercentEncoded) {
    Request r;
    r.method = "POST";
    r.url = "http://h/";
    r.body.kind = BodyKind::Multipart;
    r.body.fields = {{"a=b;c:\"d", "v", true, false, ""}};
    EXPECT_EQ(toCurl(r), "curl 'http://h/' \\\n--globoff \\\n--form 'a%3Db%3Bc%3A%22d=v'");
}

TEST(CurlExport, CurlIgnoresContentTypeForMultipart) {
    for (const BodyKind kind : {BodyKind::Multipart, BodyKind::Form, BodyKind::None}) {
        Request r;
        r.method = "POST";
        r.url = "http://x.test/";
        r.body.kind = kind;
        r.body.contentType = "text/stale";
        r.body.fields = {{"a", "b", true, false, ""}};
        const std::string curl = toCurl(r);
        EXPECT_EQ(curl.find("text/stale"), std::string::npos) << curl;
    }
    Request raw;
    raw.method = "POST";
    raw.url = "http://x.test/";
    raw.body.kind = BodyKind::Raw;
    raw.body.text = "x";
    raw.body.contentType = "text/special";
    EXPECT_NE(toCurl(raw).find("Content-Type: text/special"), std::string::npos);
}

TEST(CurlExport, CurlExportsProxyAndCert) {
    Request r;
    r.url = "http://x.test/";
    r.options.proxy = ProxyMode::Manual;
    r.options.proxyUrl = "http://proxy.test:3128";
    r.options.clientCert = "/certs/c.pem";
    r.options.clientKey = "/certs/k.pem";
    r.options.clientKeyPassphrase = "secret";
    const std::string curl = toCurl(r);
    EXPECT_NE(curl.find("--proxy 'http://proxy.test:3128'"), std::string::npos) << curl;
    EXPECT_NE(curl.find("--cert '/certs/c.pem'"), std::string::npos) << curl;
    EXPECT_NE(curl.find("--key '/certs/k.pem'"), std::string::npos) << curl;
    EXPECT_EQ(curl.find("secret"), std::string::npos) << curl;

    r.options.proxy = ProxyMode::None;
    EXPECT_NE(toCurl(r).find("--noproxy '*'"), std::string::npos);
    EXPECT_EQ(toCurl(r).find("--proxy"), std::string::npos);

    r.options.proxy = ProxyMode::System;
    const std::string system = toCurl(r);
    EXPECT_EQ(system.find("--proxy"), std::string::npos);
    EXPECT_EQ(system.find("--noproxy"), std::string::npos);
}
