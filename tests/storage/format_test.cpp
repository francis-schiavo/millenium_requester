#include <gtest/gtest.h>
#include <mr/storage/format.h>

using namespace mr;
using core::BodyKind;

namespace {
core::RequestItem sample() {
    core::RequestItem item;
    item.slug = "create-pet";
    item.name = "Create pet";
    item.request.method = "POST";
    item.request.url = "https://example.com/pets?x={{id}}";
    item.request.headers = {{"Accept", "application/json", true}, {"X-Debug", "1: yes", false}};
    item.request.body = {BodyKind::Json, "{\n  \"a\": 1\n}", "application/json", {}, {}};
    return item;
}
} // namespace

TEST(Format, RequestRoundTripsExactly) {
    const auto item = sample();
    const auto parsed = storage::parseRequestYaml(storage::writeRequestYaml(item), item.slug);
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_EQ(*parsed.value, item);
}

TEST(Format, BodyTextRoundTripsVerbatim) {
    for (std::string text :
         {"line1\nline2", "no newline at end", "ends\n", "  leading spaces\n\ttab",
          "---\n# not a comment\n...", "unicode ✓ é", "", "\r\nwindows"}) {
        auto item = sample();
        item.request.body = {BodyKind::Raw, text, "text/plain", {}, {}};
        item.name = text;
        item.request.headers[0].value = text;
        const auto yaml = storage::writeRequestYaml(item);
        const auto parsed = storage::parseRequestYaml(yaml, item.slug);
        ASSERT_TRUE(parsed.value) << parsed.error << "\n" << yaml;
        EXPECT_EQ(parsed.value->request.body.text, text) << yaml;
        EXPECT_EQ(parsed.value->name, text) << yaml;
        EXPECT_EQ(parsed.value->request.headers[0].value, text) << yaml;
    }
}

TEST(Format, WriteIsDeterministicAndKeyOrdered) {
    const auto item = sample();
    const auto a = storage::writeRequestYaml(item);
    EXPECT_EQ(a, storage::writeRequestYaml(item));
    EXPECT_EQ(a.back(), '\n');
    EXPECT_EQ(a.find('\r'), std::string::npos);
    EXPECT_LT(a.find("name:"), a.find("method:"));
    EXPECT_LT(a.find("method:"), a.find("url:"));
    EXPECT_LT(a.find("url:"), a.find("headers:"));
    EXPECT_LT(a.find("headers:"), a.find("body:"));
}

TEST(Format, OmitsEmptyHeadersAndNoneBody) {
    core::RequestItem item;
    item.slug = "s";
    item.name = "S";
    item.request.url = "http://x";
    const auto yaml = storage::writeRequestYaml(item);
    EXPECT_EQ(yaml.find("headers"), std::string::npos);
    EXPECT_EQ(yaml.find("body"), std::string::npos);
}

TEST(Format, ParseDefaultsNameAndMethod) {
    const auto parsed = storage::parseRequestYaml("url: http://x\n", "s");
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_EQ(parsed.value->name, "s");
    EXPECT_EQ(parsed.value->slug, "s");
    EXPECT_EQ(parsed.value->request.method, "GET");
    EXPECT_EQ(parsed.value->request.url, "http://x");
}

TEST(Format, ParseReportsSyntaxErrorWithLine) {
    const auto parsed = storage::parseRequestYaml("name: [unclosed\n", "s");
    EXPECT_FALSE(parsed.value);
    EXPECT_NE(parsed.error.find("line"), std::string::npos) << parsed.error;
    EXPECT_EQ(parsed.error.find('\n'), std::string::npos);
}

TEST(Format, ParseRejectsWrongTypes) {
    for (const char* y : {"headers: 5\n", "name: [a]\n", "body: x\n", "body:\n  kind: weird\n",
                          "- a\n", "headers:\n  - 3\n"}) {
        const auto parsed = storage::parseRequestYaml(y, "s");
        EXPECT_FALSE(parsed.value) << y;
        EXPECT_FALSE(parsed.error.empty()) << y;
    }
    EXPECT_EQ(storage::parseRequestYaml("headers: 5\n", "s").error,
              "headers: expected a list (line 1)");
}

TEST(Format, HeaderEnabledDefaultsToTrue) {
    const auto parsed = storage::parseRequestYaml("headers:\n  - name: A\n    value: b\n", "s");
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_TRUE(parsed.value->request.headers.at(0).enabled);
}

TEST(Format, FolderAndCollectionRoundTrip) {
    core::Folder f;
    f.slug = "pets";
    f.name = "Pets: all";
    f.order = {"b", "a"};
    const auto pf = storage::parseFolderYaml(storage::writeFolderYaml(f), "pets");
    ASSERT_TRUE(pf.value) << pf.error;
    EXPECT_EQ(*pf.value, f);

    core::Folder empty;
    empty.slug = "e";
    empty.name = "E";
    EXPECT_EQ(storage::writeFolderYaml(empty).find("order"), std::string::npos);

    core::Collection c;
    c.name = "Pet store";
    c.root.order = {"pets", "x"};
    const auto yaml = storage::writeCollectionYaml(c);
    EXPECT_EQ(yaml.rfind("version: 1\n", 0), 0u);
    const auto pc = storage::parseCollectionYaml(yaml);
    ASSERT_TRUE(pc.value) << pc.error;
    EXPECT_EQ(*pc.value, c);
}

TEST(Format, RefusesNewerCollectionVersion) {
    const auto parsed = storage::parseCollectionYaml("version: 2\nname: x\n");
    EXPECT_FALSE(parsed.value);
    EXPECT_EQ(parsed.error, "This collection was saved by a newer version of Millenium Requester");
    const auto old = storage::parseCollectionYaml("name: x\n");
    ASSERT_TRUE(old.value) << old.error;
}

TEST(Format, JsonBodyIsWrittenAsLiteralBlock) {
    auto item = sample();
    item.request.body = {BodyKind::Json, "{\n  \"id\": 1\n}", "application/json", {}, {}};
    const auto yaml = storage::writeRequestYaml(item);
    EXPECT_NE(yaml.find("  text: |-\n"), std::string::npos) << yaml;
    EXPECT_NE(yaml.find("\n      \"id\": 1\n"), std::string::npos) << yaml;
    const auto parsed = storage::parseRequestYaml(yaml, item.slug);
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_EQ(parsed.value->request.body.text, item.request.body.text);
}

namespace {
/// True when `s` is well-formed UTF-8 (no overlongs, surrogates or code points above U+10FFFF).
bool isValidUtf8(const std::string& s) {
    std::size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        std::size_t len = 0;
        char32_t cp = 0;
        if (c < 0x80) {
            ++i;
            continue;
        }
        if ((c & 0xE0) == 0xC0) {
            len = 2;
            cp = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            len = 4;
            cp = c & 0x07;
        } else {
            return false;
        }
        if (i + len > s.size()) {
            return false;
        }
        for (std::size_t k = 1; k < len; ++k) {
            const auto cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xC0) != 0x80) {
                return false;
            }
            cp = (cp << 6) | (cc & 0x3F);
        }
        const char32_t minimum = len == 2 ? 0x80 : (len == 3 ? 0x800 : 0x10000);
        if (cp < minimum || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            return false;
        }
        i += len;
    }
    return true;
}
} // namespace

TEST(Format, KeywordLikeValuesRoundTrip) {
    for (std::string v : {"true",
                          "null",
                          "123",
                          "- x",
                          "a: b",
                          "#x",
                          " lead",
                          "trail ",
                          "",
                          "~",
                          "1.5",
                          "0x1F",
                          "yes",
                          "x #y",
                          "ends:",
                          "\"q\"",
                          "{{baseUrl}}/p",
                          "a\tb",
                          "\xEF\xBB\xBF"
                          "bom",
                          "x\ny\n\n\n",
                          "\n\nlead",
                          "a\n  \n",
                          "  a\n b",
                          "\n",
                          "tab\n\tx"}) {
        auto item = sample();
        item.name = v;
        item.request.url = v;
        item.request.headers[0].name = v;
        item.request.headers[0].value = v;
        item.request.body = {BodyKind::Raw, v, v, {}, {}};
        const auto yaml = storage::writeRequestYaml(item);
        const auto parsed = storage::parseRequestYaml(yaml, item.slug);
        ASSERT_TRUE(parsed.value) << parsed.error << "\n" << yaml;
        EXPECT_EQ(*parsed.value, item) << "value: [" << v << "]\n" << yaml;
    }
    core::Folder f;
    f.name = "true";
    f.order = {"123", "a b", "x: y"};
    const auto pf = storage::parseFolderYaml(storage::writeFolderYaml(f), "");
    ASSERT_TRUE(pf.value) << pf.error;
    EXPECT_EQ(pf.value->name, f.name);
    EXPECT_EQ(pf.value->order, f.order);
    // NUL, NEL, U+2028, U+2029 and invalid UTF-8: the text written is valid UTF-8 with no raw
    // line-break-like characters; an invalid byte reads back as U+FFFD.
    {
        const std::string nel = "\xC2\x85";
        const std::string ls = "\xE2\x80\xA8";
        const std::string ps = "\xE2\x80\xA9";
        const std::string replacement = "\xEF\xBF\xBD";
        // {written value, value read back}
        const std::vector<std::pair<std::string, std::string>> cases = {
            {std::string("a\0b", 3), std::string("a\0b", 3)},
            {"a" + nel + "b", "a" + nel + "b"},
            {"a" + ls + "b", "a" + ls + "b"},
            {"a" + ps + "b", "a" + ps + "b"},
            {"a\xFF"
             "b",
             "a" + replacement + "b"},
            {"x\n" + nel + "y\n", "x\n" + nel + "y\n"},
            {"x\n\xFF\n", "x\n" + replacement + "\n"},
        };
        for (const auto& [v, back] : cases) {
            auto item = sample();
            item.name = v;
            item.request.url = v;
            item.request.headers[0].name = v;
            item.request.headers[0].value = v;
            item.request.body = {BodyKind::Raw, v, v, {}, {}};
            const auto yaml = storage::writeRequestYaml(item);
            EXPECT_TRUE(isValidUtf8(yaml)) << yaml;
            for (const auto& raw : {nel, ls, ps}) {
                EXPECT_EQ(yaml.find(raw), std::string::npos) << yaml;
            }
            const auto parsed = storage::parseRequestYaml(yaml, item.slug);
            ASSERT_TRUE(parsed.value) << parsed.error << "\n" << yaml;
            auto expected = item;
            expected.name = back;
            expected.request.url = back;
            expected.request.headers[0].name = back;
            expected.request.headers[0].value = back;
            expected.request.body = {BodyKind::Raw, back, back, {}, {}};
            EXPECT_EQ(*parsed.value, expected) << yaml;
        }
        core::Folder f2;
        f2.name = "f" + nel;
        f2.order = {"a" + ls, "b\xFF"};
        const auto text = storage::writeFolderYaml(f2);
        EXPECT_TRUE(isValidUtf8(text)) << text;
        const auto pf2 = storage::parseFolderYaml(text, "");
        ASSERT_TRUE(pf2.value) << pf2.error;
        EXPECT_EQ(pf2.value->name, f2.name);
        EXPECT_EQ(pf2.value->order, (std::vector<std::string>{"a" + ls, "b" + replacement}));
    }
}

TEST(Format, ProxyUrlKeptInEveryMode) {
    for (const auto mode :
         {core::ProxyMode::None, core::ProxyMode::System, core::ProxyMode::Manual}) {
        auto item = sample();
        item.request.options.proxy = mode;
        item.request.options.proxyUrl = "http://proxy.local:3128";
        const auto parsed = storage::parseRequestYaml(storage::writeRequestYaml(item), item.slug);
        ASSERT_TRUE(parsed.value) << parsed.error;
        EXPECT_EQ(parsed.value->request.options.proxyUrl, item.request.options.proxyUrl);
        EXPECT_EQ(parsed.value->request.options.proxy, mode);
    }
}

TEST(Format, NestedErrorNamesParentKeyAndLine) {
    const auto header = storage::parseRequestYaml(
        "name: x\nheaders:\n  - name: A\n  - name: [b]\n    value: v\n", "s");
    EXPECT_FALSE(header.value);
    EXPECT_EQ(header.error, "headers[1].name: expected text (line 4)");
    const auto enabled =
        storage::parseRequestYaml("headers:\n  - name: A\n    enabled: maybe\n", "s");
    EXPECT_EQ(enabled.error, "headers[0].enabled: expected true or false (line 3)");
    const auto body = storage::parseRequestYaml("url: x\nbody:\n  kind: weird\n", "s");
    EXPECT_EQ(body.error, "body.kind: expected none, json, raw, form, multipart or file (line 3)");
    const auto order = storage::parseFolderYaml("name: f\norder:\n  - a\n  - [b]\n", "f");
    EXPECT_EQ(order.error, "order[1]: expected text (line 4)");
}

TEST(Format, VersionEdgeCases) {
    const std::string notPositive = "version: expected a positive whole number";
    for (const char* v : {"0", "-1", "-5", "1.5", "abc", "[1]", "\"\"", "0000"}) {
        const auto parsed =
            storage::parseCollectionYaml(std::string("version: ") + v + "\nname: x\n");
        EXPECT_FALSE(parsed.value) << v;
        EXPECT_EQ(parsed.error, notPositive) << v;
    }
    const std::string newer = "This collection was saved by a newer version of Millenium Requester";
    for (const char* v : {"2", "999", "99999999999999999999999999", "000002"}) {
        const auto parsed =
            storage::parseCollectionYaml(std::string("version: ") + v + "\nname: x\n");
        EXPECT_FALSE(parsed.value) << v;
        EXPECT_EQ(parsed.error, newer) << v;
    }
    EXPECT_TRUE(storage::parseCollectionYaml("version: 1\nname: x\n").value);
    EXPECT_TRUE(storage::parseCollectionYaml("version: 01\nname: x\n").value);
}

namespace {
core::Auth authOf(core::AuthKind kind) {
    core::Auth a;
    a.kind = kind;
    return a;
}

core::Options fullOptions() {
    core::Options o;
    o.followRedirects = false;
    o.timeoutMs = 2500;
    o.verifyTls = false;
    o.clientCert = "certs/client.pem";
    o.clientKey = "/etc/ssl/client.key";
    o.clientKeyPassphrase = "pass: word";
    o.proxy = core::ProxyMode::Manual;
    o.proxyUrl = "http://proxy.local:3128";
    return o;
}

core::RequestItem roundTripped(const core::RequestItem& item) {
    const auto yaml = storage::writeRequestYaml(item);
    const auto parsed = storage::parseRequestYaml(yaml, item.slug);
    EXPECT_TRUE(parsed.value) << parsed.error << "\n" << yaml;
    return parsed.value.value_or(core::RequestItem{});
}
} // namespace

TEST(Format, NewFieldsRoundTrip) {
    // Every body kind.
    for (auto kind : {BodyKind::None, BodyKind::Json, BodyKind::Raw, BodyKind::Form,
                      BodyKind::Multipart, BodyKind::File}) {
        auto item = sample();
        item.request.body = {};
        item.request.body.kind = kind;
        if (kind == BodyKind::Form || kind == BodyKind::Multipart) {
            item.request.body.fields = {{"a b", "1&2", true, false, ""},
                                        {"off", "", false, false, ""}};
        }
        if (kind == BodyKind::Multipart) {
            item.request.body.fields.push_back(
                {"upload", "files/pic.png", true, true, "image/png"});
            item.request.body.fields.push_back({"note", "hi\nthere", true, false, "text/plain"});
        }
        if (kind == BodyKind::File) {
            item.request.body.filePath = "data/payload.bin";
            item.request.body.contentType = "application/octet-stream";
        }
        EXPECT_EQ(roundTripped(item), item) << storage::writeRequestYaml(item);
    }
    // Every auth kind.
    auto basic = authOf(core::AuthKind::Basic);
    basic.username = "user";
    basic.password = "pässword";
    auto bearer = authOf(core::AuthKind::Bearer);
    bearer.token = "{{token}}";
    auto key = authOf(core::AuthKind::ApiKey);
    key.keyName = "api_key";
    key.keyValue = "s3cret";
    key.in = core::ApiKeyIn::Query;
    auto headerKey = key;
    headerKey.in = core::ApiKeyIn::Header;
    for (const auto& auth : {authOf(core::AuthKind::None), basic, bearer, key, headerKey}) {
        auto item = sample();
        item.request.auth = auth;
        EXPECT_EQ(roundTripped(item), item) << storage::writeRequestYaml(item);
    }
    // Every option, and every proxy mode.
    auto item = sample();
    item.request.options = fullOptions();
    EXPECT_EQ(roundTripped(item), item) << storage::writeRequestYaml(item);
    for (auto mode : {core::ProxyMode::System, core::ProxyMode::None}) {
        item.request.options = {};
        item.request.options.proxy = mode;
        EXPECT_EQ(roundTripped(item), item);
    }
}

TEST(Format, FolderAndCollectionKeepAuthAndDefaults) {
    core::Folder folder;
    folder.slug = "pets";
    folder.name = "Pets";
    folder.auth = authOf(core::AuthKind::Bearer);
    folder.auth.token = "t";
    folder.defaults = fullOptions();
    const auto f = storage::parseFolderYaml(storage::writeFolderYaml(folder), "pets");
    ASSERT_TRUE(f.value) << f.error;
    EXPECT_EQ(*f.value, folder);

    core::Collection c;
    c.name = "C";
    c.auth = authOf(core::AuthKind::Basic);
    c.auth.username = "u";
    c.defaults = fullOptions();
    const auto parsed = storage::parseCollectionYaml(storage::writeCollectionYaml(c));
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_EQ(*parsed.value, c);
    c.auth = core::noAuth();
    EXPECT_EQ(storage::parseCollectionYaml(storage::writeCollectionYaml(c)).value->auth,
              core::noAuth());
    c.auth = core::Auth{}; // Inherit at the top is kept as written, not turned into none
    EXPECT_EQ(storage::parseCollectionYaml(storage::writeCollectionYaml(c)).value->auth.kind,
              core::AuthKind::Inherit);
}

TEST(Format, DefaultsAreOmitted) {
    core::RequestItem item;
    item.slug = "plain";
    item.name = "Plain";
    item.request.url = "https://example.com";
    const auto yaml = storage::writeRequestYaml(item);
    EXPECT_EQ(yaml.find("auth"), std::string::npos) << yaml;
    EXPECT_EQ(yaml.find("options"), std::string::npos) << yaml;
    EXPECT_EQ(yaml.find("body"), std::string::npos) << yaml;

    core::Folder folder;
    folder.name = "F";
    const auto folderYaml = storage::writeFolderYaml(folder);
    EXPECT_EQ(folderYaml.find("auth"), std::string::npos) << folderYaml;
    EXPECT_EQ(folderYaml.find("defaults"), std::string::npos) << folderYaml;

    core::Collection c;
    c.name = "C";
    const auto collectionYaml = storage::writeCollectionYaml(c);
    EXPECT_EQ(collectionYaml, "version: 1\nname: C\n");
}

TEST(Format, OldFilesStillLoad) {
    const auto parsed = storage::parseRequestYaml("name: Old\nmethod: POST\nurl: http://x\n"
                                                  "headers:\n  - name: A\n    value: b\n"
                                                  "body:\n  kind: json\n  text: '{}'\n",
                                                  "old");
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_EQ(parsed.value->request.auth, core::Auth{});
    EXPECT_EQ(parsed.value->request.auth.kind, core::AuthKind::Inherit);
    EXPECT_EQ(parsed.value->request.options, core::Options{});
    EXPECT_TRUE(parsed.value->request.body.fields.empty());
    EXPECT_TRUE(parsed.value->request.body.filePath.empty());
    // Writing it back gives the same file, so nothing is rewritten.
    EXPECT_EQ(storage::parseRequestYaml(storage::writeRequestYaml(*parsed.value), "old").value,
              parsed.value);

    const auto folder = storage::parseFolderYaml("name: F\n", "f");
    ASSERT_TRUE(folder.value);
    EXPECT_EQ(folder.value->auth.kind, core::AuthKind::Inherit);
    EXPECT_EQ(folder.value->defaults, core::Options{});
    const auto collection = storage::parseCollectionYaml("version: 1\nname: C\n");
    ASSERT_TRUE(collection.value);
    EXPECT_EQ(collection.value->auth, core::noAuth());
    EXPECT_EQ(collection.value->defaults, core::Options{});
}

TEST(Format, FilePathsUseForwardSlashes) {
    auto item = sample();
    item.request.body.kind = BodyKind::Multipart;
    item.request.body.fields = {{"f", "dir\\sub\\pic.png", true, true, ""}};
    item.request.options.clientCert = "certs\\c.pem";
    item.request.options.clientKey = "certs\\c.key";
    auto yaml = storage::writeRequestYaml(item);
    EXPECT_NE(yaml.find("dir/sub/pic.png"), std::string::npos) << yaml;
    EXPECT_NE(yaml.find("certs/c.pem"), std::string::npos) << yaml;
    EXPECT_NE(yaml.find("certs/c.key"), std::string::npos) << yaml;
    EXPECT_EQ(yaml.find("\\"), std::string::npos) << yaml;

    item.request.body.kind = BodyKind::File;
    item.request.body.filePath = "a\\b.bin";
    yaml = storage::writeRequestYaml(item);
    EXPECT_NE(yaml.find("file: a/b.bin"), std::string::npos) << yaml;

    // Hand-written backslashes are accepted when reading.
    const auto parsed = storage::parseRequestYaml("body:\n  kind: file\n  file: 'a\\b.bin'\n", "x");
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_EQ(parsed.value->request.body.filePath, "a\\b.bin");
}

TEST(Format, StrayInIsIgnoredForOtherKinds) {
    for (const char* kind : {"none", "basic", "bearer", "inherit"}) {
        const std::string yaml = std::string("auth:\n  kind: ") + kind + "\n  in: cookie\n";
        const auto parsed = storage::parseRequestYaml(yaml, "x");
        ASSERT_TRUE(parsed.value) << kind;
        EXPECT_EQ(parsed.value->request.auth.in, core::ApiKeyIn::Header) << kind;
    }
    // Still validated where it means something.
    EXPECT_FALSE(storage::parseRequestYaml("auth:\n  kind: apikey\n  in: cookie\n", "x").value);
    const auto query = storage::parseRequestYaml("auth:\n  kind: apikey\n  in: query\n", "x");
    ASSERT_TRUE(query.value);
    EXPECT_EQ(query.value->request.auth.in, core::ApiKeyIn::Query);
}

TEST(Format, BadNewValuesAreReported) {
    EXPECT_FALSE(storage::parseRequestYaml("auth:\n  kind: magic\n", "x").value);
    EXPECT_FALSE(storage::parseRequestYaml("options:\n  proxy: socks\n", "x").value);
    EXPECT_FALSE(storage::parseRequestYaml("options:\n  timeoutMs: soon\n", "x").value);
    EXPECT_FALSE(storage::parseRequestYaml("options:\n  verifyTls: maybe\n", "x").value);
    EXPECT_FALSE(storage::parseRequestYaml("body:\n  kind: json\n  fields: nope\n", "x").value);
    EXPECT_FALSE(storage::parseRequestYaml("auth:\n  kind: apikey\n  in: cookie\n", "x").value);
    EXPECT_TRUE(storage::parseRequestYaml("auth:\n  kind: bearer\n  token: t\n", "x").value);
}

namespace {
core::RequestItem oauthItem() {
    core::RequestItem item;
    item.slug = "list";
    item.name = "List";
    item.request.url = "https://api.example.com/";
    item.request.auth.kind = core::AuthKind::OAuth2;
    return item;
}

/// The `auth:` block of `yaml`, up to the next top-level key.
std::string authBlock(const std::string& yaml) {
    const auto start = yaml.find("auth:\n");
    if (start == std::string::npos) {
        return "";
    }
    auto end = start + 6;
    while (end < yaml.size() && yaml.compare(end, 2, "  ") == 0) {
        end = yaml.find('\n', end) + 1;
    }
    return yaml.substr(start, end - start);
}
} // namespace

TEST(Format, OAuth2RoundTrip) {
    auto item = oauthItem();
    core::OAuth2Settings& o = item.request.auth.oauth2;
    o.grant = core::OAuth2Grant::AuthorizationCode;
    o.authUrl = "https://id.example.com/authorize";
    o.tokenUrl = "https://id.example.com/token";
    o.clientId = "{{client_id}}";
    o.clientSecret = "{{client_secret}}";
    o.scope = "openid profile";
    o.callbackUrl = "http://127.0.0.1:8765/callback";
    o.clientAuth = core::OAuth2ClientAuth::Body;
    const std::string yaml = storage::writeRequestYaml(item);
    EXPECT_EQ(authBlock(yaml), "auth:\n"
                               "  kind: oauth2\n"
                               "  grant: authorization_code\n"
                               "  authUrl: https://id.example.com/authorize\n"
                               "  tokenUrl: https://id.example.com/token\n"
                               "  clientId: \"{{client_id}}\"\n"
                               "  clientSecret: \"{{client_secret}}\"\n"
                               "  scope: openid profile\n"
                               "  callbackUrl: http://127.0.0.1:8765/callback\n"
                               "  clientAuth: body\n")
        << yaml;
    const auto parsed = storage::parseRequestYaml(yaml, item.slug);
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_EQ(*parsed.value, item);

    // Hand-written with single quotes, as in the docs: the same request.
    const auto handWritten =
        storage::parseRequestYaml("name: List\n"
                                  "url: https://api.example.com/\n"
                                  "auth:\n"
                                  "  kind: oauth2\n"
                                  "  grant: authorization_code\n"
                                  "  authUrl: https://id.example.com/authorize\n"
                                  "  tokenUrl: https://id.example.com/token\n"
                                  "  clientId: '{{client_id}}'\n"
                                  "  clientSecret: '{{client_secret}}'\n"
                                  "  scope: openid profile\n"
                                  "  callbackUrl: http://127.0.0.1:8765/callback\n"
                                  "  clientAuth: body\n",
                                  item.slug);
    ASSERT_TRUE(handWritten.value) << handWritten.error;
    EXPECT_EQ(*handWritten.value, item);
}

TEST(Format, OAuth2DefaultsAreNotWritten) {
    const auto item = oauthItem();
    const std::string yaml = storage::writeRequestYaml(item);
    EXPECT_EQ(authBlock(yaml), "auth:\n  kind: oauth2\n") << yaml;
    const auto parsed = storage::parseRequestYaml(yaml, item.slug);
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_EQ(*parsed.value, item);
    EXPECT_EQ(parsed.value->request.auth.oauth2, core::OAuth2Settings{});
}

TEST(Format, OAuth2IgnoresKeysOfOtherKinds) {
    const auto parsed = storage::parseRequestYaml(
        "auth:\n  kind: oauth2\n  token: leftover\n  clientId: app\n", "x");
    ASSERT_TRUE(parsed.value) << parsed.error;
    EXPECT_EQ(parsed.value->request.auth.kind, core::AuthKind::OAuth2);
    EXPECT_EQ(parsed.value->request.auth.oauth2.clientId, "app");
    const std::string rewritten = storage::writeRequestYaml(*parsed.value);
    EXPECT_EQ(authBlock(rewritten), "auth:\n  kind: oauth2\n  clientId: app\n") << rewritten;

    // OAuth2 keys on another kind are ignored too, even with values OAuth2 would refuse.
    const auto bearer = storage::parseRequestYaml(
        "auth:\n  kind: bearer\n  token: t\n  grant: password\n  clientId: app\n", "x");
    ASSERT_TRUE(bearer.value) << bearer.error;
    EXPECT_EQ(bearer.value->request.auth.oauth2, core::OAuth2Settings{});
}

TEST(Format, OAuth2UnknownValuesAreReportedLikeUnknownKind) {
    // An unknown `kind:` refuses the file with a message naming the key and the allowed values.
    const auto kind = storage::parseRequestYaml("auth:\n  kind: magic\n", "x");
    EXPECT_FALSE(kind.value);
    EXPECT_EQ(kind.error,
              "auth.kind: expected inherit, none, basic, bearer, apikey or oauth2 (line 2)");
    const auto grant = storage::parseRequestYaml("auth:\n  kind: oauth2\n  grant: password\n", "x");
    EXPECT_FALSE(grant.value);
    EXPECT_EQ(grant.error,
              "auth.grant: expected client_credentials or authorization_code (line 3)");
    const auto clientAuth =
        storage::parseRequestYaml("auth:\n  kind: oauth2\n  clientAuth: header\n", "x");
    EXPECT_FALSE(clientAuth.value);
    EXPECT_EQ(clientAuth.error, "auth.clientAuth: expected basic or body (line 3)");
}

TEST(Format, InvalidUtf8VectorsBecomeReplacementCharacters) {
    // Each byte that is not part of a valid sequence becomes one U+FFFD (per byte, as
    // docs/file-format.md says): an overlong `/` gives two, a UTF-16 surrogate gives three.
    const std::string replacement = "\xEF\xBF\xBD";
    const std::vector<std::pair<std::string, std::string>> cases = {
        {"a\xC0\xAF"
         "b",
         "a" + replacement + replacement + "b"},
        {"a\xED\xA0\x80"
         "b",
         "a" + replacement + replacement + replacement + "b"},
    };
    for (const auto& [written, back] : cases) {
        auto item = sample();
        item.name = written;
        const auto yaml = storage::writeRequestYaml(item);
        EXPECT_TRUE(isValidUtf8(yaml)) << yaml;
        const auto parsed = storage::parseRequestYaml(yaml, item.slug);
        ASSERT_TRUE(parsed.value) << parsed.error << "\n" << yaml;
        EXPECT_EQ(parsed.value->name, back) << yaml;
    }
}
