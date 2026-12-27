#include "mr/core/history.h"

#include "mr/core/model.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <iterator>
#include <mr/core/json_format.h>
#include <mr/core/variables.h>
#include <mr/storage/app_data.h>
#include <mr/storage/store.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mr::storage {
namespace {

namespace fs = std::filesystem;
using nlohmann::json;

std::string pathText(const fs::path& p) {
    const auto u8 = p.generic_u8string();
    return {u8.begin(), u8.end()};
}

// The names are those of the YAML request format; the enumerators are in declaration order, so
// the position in each list is also the integer older versions wrote.
constexpr std::array<const char*, 6> kBodyKinds = {"none", "json",      "raw",
                                                   "form", "multipart", "file"};
constexpr std::array<const char*, 6> kAuthKinds = {"inherit", "none",   "basic",
                                                   "bearer",  "apikey", "oauth2"};
constexpr std::array<const char*, 3> kProxyModes = {"system", "none", "manual"};
constexpr std::array<const char*, 2> kApiKeyIn = {"header", "query"};
constexpr std::array<const char*, 2> kOAuth2Grants = {"client_credentials", "authorization_code"};
constexpr std::array<const char*, 2> kOAuth2ClientAuths = {"basic", "body"};

static_assert(kBodyKinds.size() == static_cast<std::size_t>(core::BodyKind::File) + 1,
              "kBodyKinds must list every BodyKind");
static_assert(kAuthKinds.size() == static_cast<std::size_t>(core::AuthKind::OAuth2) + 1,
              "kAuthKinds must list every AuthKind");
static_assert(kProxyModes.size() == static_cast<std::size_t>(core::ProxyMode::Manual) + 1,
              "kProxyModes must list every ProxyMode");
static_assert(kApiKeyIn.size() == static_cast<std::size_t>(core::ApiKeyIn::Query) + 1,
              "kApiKeyIn must list every ApiKeyIn");
static_assert(kOAuth2Grants.size() ==
                  static_cast<std::size_t>(core::OAuth2Grant::AuthorizationCode) + 1,
              "kOAuth2Grants must list every OAuth2Grant");
static_assert(kOAuth2ClientAuths.size() ==
                  static_cast<std::size_t>(core::OAuth2ClientAuth::Body) + 1,
              "kOAuth2ClientAuths must list every OAuth2ClientAuth");

template <std::size_t N>
const char* nameOf(const std::array<const char*, N>& names, std::uint8_t value) {
    return value < N ? names[value] : names[0];
}

json headersToJson(const std::vector<core::Header>& headers) {
    json list = json::array();
    for (const core::Header& h : headers) {
        list.push_back({{"name", h.name}, {"value", h.value}, {"enabled", h.enabled}});
    }
    return list;
}

json requestToJson(const core::Request& r) {
    json fields = json::array();
    for (const core::FormField& f : r.body.fields) {
        fields.push_back({{"name", f.name},
                          {"value", f.value},
                          {"enabled", f.enabled},
                          {"isFile", f.isFile},
                          {"contentType", f.contentType}});
    }
    json options = json::object();
    const auto put = [&options](const char* key, const auto& optional) {
        if (optional) {
            options[key] = *optional;
        }
    };
    put("followRedirects", r.options.followRedirects);
    put("timeoutMs", r.options.timeoutMs);
    put("verifyTls", r.options.verifyTls);
    put("clientCert", r.options.clientCert);
    put("clientKey", r.options.clientKey);
    put("clientKeyPassphrase", r.options.clientKeyPassphrase);
    if (r.options.proxy) {
        options["proxy"] = nameOf(kProxyModes, static_cast<std::uint8_t>(*r.options.proxy));
    }
    put("proxyUrl", r.options.proxyUrl);
    json auth = {{"kind", nameOf(kAuthKinds, static_cast<std::uint8_t>(r.auth.kind))},
                 {"username", r.auth.username},
                 {"password", r.auth.password},
                 {"token", r.auth.token},
                 {"keyName", r.auth.keyName},
                 {"keyValue", r.auth.keyValue},
                 {"in", nameOf(kApiKeyIn, static_cast<std::uint8_t>(r.auth.in))}};
    if (r.auth.kind == core::AuthKind::OAuth2) {
        // Only an OAuth 2.0 request carries its settings; reading a line without them gives the
        // defaults.
        auth["oauth2"] = {
            {"grant", nameOf(kOAuth2Grants, static_cast<std::uint8_t>(r.auth.oauth2.grant))},
            {"authUrl", r.auth.oauth2.authUrl},
            {"tokenUrl", r.auth.oauth2.tokenUrl},
            {"clientId", r.auth.oauth2.clientId},
            {"clientSecret", r.auth.oauth2.clientSecret},
            {"scope", r.auth.oauth2.scope},
            {"callbackUrl", r.auth.oauth2.callbackUrl},
            {"clientAuth",
             nameOf(kOAuth2ClientAuths, static_cast<std::uint8_t>(r.auth.oauth2.clientAuth))}};
    }
    return {{"method", r.method},
            {"url", r.url},
            {"headers", headersToJson(r.headers)},
            {"body",
             {{"kind", nameOf(kBodyKinds, static_cast<std::uint8_t>(r.body.kind))},
              {"text", r.body.text},
              {"contentType", r.body.contentType},
              {"fields", fields},
              {"filePath", r.body.filePath}}},
            {"auth", auth},
            {"options", options}};
}

std::string line(const core::HistoryEntry& e) {
    json doc = {{"sentAtMs", e.sentAtMs},
                {"collectionDir", e.collectionDir},
                {"name", e.name},
                {"itemPath", e.itemPath},
                {"environment", e.environment},
                {"request", requestToJson(e.request)},
                {"error", e.error},
                {"bodyTruncated", e.bodyTruncated}};
    if (e.response) {
        const core::Response& r = *e.response;
        doc["response"] = {
            {"status", r.status},
            {"reason", r.reason},
            {"httpVersion", r.httpVersion},
            {"headers", headersToJson(r.headers)},
            {"body", r.body},
            {"truncated", r.truncated},
            {"timingsUs",
             {r.timings.dns.count(), r.timings.connect.count(), r.timings.tls.count(),
              r.timings.firstByte.count(), r.timings.total.count()}}};
    }
    // Bodies are bytes, not always UTF-8: invalid sequences become U+FFFD instead of throwing.
    return doc.dump(-1, ' ', false, json::error_handler_t::replace);
}

std::string text(const json& o, const char* key) {
    const auto it = o.find(key);
    return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool flag(const json& o, const char* key, bool fallback) {
    const auto it = o.find(key);
    return it != o.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

std::int64_t integer(const json& o, const char* key) {
    const auto it = o.find(key);
    return it != o.end() && it->is_number_integer() ? it->get<std::int64_t>() : 0;
}

/// The position of `key`'s value in `names`: read from its name, or from the integer older
/// versions wrote; 0 (the first name) when it is missing, unknown or out of range.
template <std::size_t N>
std::uint8_t choice(const json& o, const char* key, const std::array<const char*, N>& names) {
    const auto it = o.find(key);
    if (it == o.end()) {
        return 0;
    }
    if (it->is_string()) {
        const auto name = it->get<std::string>();
        for (std::size_t i = 0; i < N; ++i) {
            if (name == names[i]) {
                return static_cast<std::uint8_t>(i);
            }
        }
    } else if (it->is_number_integer()) {
        const auto v = it->get<std::int64_t>();
        if (v >= 0 && v < static_cast<std::int64_t>(N)) {
            return static_cast<std::uint8_t>(v);
        }
    }
    return 0;
}

std::vector<core::Header> headersFromJson(const json& o, const char* key) {
    std::vector<core::Header> out;
    const auto it = o.find(key);
    if (it == o.end() || !it->is_array()) {
        return out;
    }
    for (const json& h : *it) {
        if (h.is_object()) {
            out.push_back({text(h, "name"), text(h, "value"), flag(h, "enabled", true)});
        }
    }
    return out;
}

core::Request requestFromJson(const json& o) {
    core::Request r;
    r.method = text(o, "method");
    r.url = text(o, "url");
    r.headers = headersFromJson(o, "headers");
    if (const auto b = o.find("body"); b != o.end() && b->is_object()) {
        r.body.kind = static_cast<core::BodyKind>(choice(*b, "kind", kBodyKinds));
        r.body.text = text(*b, "text");
        r.body.contentType = text(*b, "contentType");
        r.body.filePath = text(*b, "filePath");
        if (const auto f = b->find("fields"); f != b->end() && f->is_array()) {
            for (const json& item : *f) {
                if (item.is_object()) {
                    r.body.fields.push_back(
                        {text(item, "name"), text(item, "value"), flag(item, "enabled", true),
                         flag(item, "isFile", false), text(item, "contentType")});
                }
            }
        }
    }
    if (const auto a = o.find("auth"); a != o.end() && a->is_object()) {
        r.auth.kind = static_cast<core::AuthKind>(choice(*a, "kind", kAuthKinds));
        r.auth.username = text(*a, "username");
        r.auth.password = text(*a, "password");
        r.auth.token = text(*a, "token");
        r.auth.keyName = text(*a, "keyName");
        r.auth.keyValue = text(*a, "keyValue");
        r.auth.in =
            choice(*a, "in", kApiKeyIn) == 1 ? core::ApiKeyIn::Query : core::ApiKeyIn::Header;
        if (const auto oauth = a->find("oauth2"); oauth != a->end() && oauth->is_object()) {
            core::OAuth2Settings& settings = r.auth.oauth2;
            settings.grant = static_cast<core::OAuth2Grant>(choice(*oauth, "grant", kOAuth2Grants));
            settings.authUrl = text(*oauth, "authUrl");
            settings.tokenUrl = text(*oauth, "tokenUrl");
            settings.clientId = text(*oauth, "clientId");
            settings.clientSecret = text(*oauth, "clientSecret");
            settings.scope = text(*oauth, "scope");
            settings.callbackUrl = text(*oauth, "callbackUrl");
            settings.clientAuth = static_cast<core::OAuth2ClientAuth>(
                choice(*oauth, "clientAuth", kOAuth2ClientAuths));
        }
    }
    if (const auto p = o.find("options"); p != o.end() && p->is_object()) {
        const auto str = [&p](const char* key) -> std::optional<std::string> {
            const auto it = p->find(key);
            if (it != p->end() && it->is_string()) {
                return it->get<std::string>();
            }
            return std::nullopt;
        };
        if (const auto it = p->find("followRedirects"); it != p->end() && it->is_boolean()) {
            r.options.followRedirects = it->get<bool>();
        }
        if (const auto it = p->find("verifyTls"); it != p->end() && it->is_boolean()) {
            r.options.verifyTls = it->get<bool>();
        }
        if (const auto it = p->find("timeoutMs"); it != p->end() && it->is_number_integer()) {
            r.options.timeoutMs = it->get<int>();
        }
        if (p->contains("proxy")) {
            r.options.proxy = static_cast<core::ProxyMode>(choice(*p, "proxy", kProxyModes));
        }
        r.options.clientCert = str("clientCert");
        r.options.clientKey = str("clientKey");
        r.options.clientKeyPassphrase = str("clientKeyPassphrase");
        r.options.proxyUrl = str("proxyUrl");
    }
    return r;
}

/// The entry of one line, or false when the line is not a history entry.
bool parseLine(std::string_view raw, core::HistoryEntry& out) {
    const json doc = core::jsonNestingWithin(raw, core::kMaxJsonDepth)
                         ? json::parse(raw.begin(), raw.end(), nullptr, false)
                         : json(nullptr);
    if (!doc.is_object() || !doc.contains("sentAtMs") || !doc["sentAtMs"].is_number_integer()) {
        return false;
    }
    const auto request = doc.find("request");
    if (request == doc.end() || !request->is_object()) {
        return false;
    }
    core::HistoryEntry e;
    e.sentAtMs = integer(doc, "sentAtMs");
    e.collectionDir = text(doc, "collectionDir");
    e.name = text(doc, "name");
    if (const auto p = doc.find("itemPath"); p != doc.end() && p->is_array()) {
        for (const json& s : *p) {
            if (s.is_string()) {
                e.itemPath.push_back(s.get<std::string>());
            }
        }
    }
    e.environment = text(doc, "environment");
    e.request = requestFromJson(*request);
    e.error = text(doc, "error");
    e.bodyTruncated = flag(doc, "bodyTruncated", false);
    if (const auto r = doc.find("response"); r != doc.end() && r->is_object()) {
        core::Response response;
        response.status = static_cast<int>(integer(*r, "status"));
        response.reason = text(*r, "reason");
        response.httpVersion = text(*r, "httpVersion");
        response.headers = headersFromJson(*r, "headers");
        response.body = text(*r, "body");
        response.truncated = flag(*r, "truncated", false);
        if (const auto t = r->find("timingsUs"); t != r->end() && t->is_array() && t->size() == 5) {
            const auto us = [&t](std::size_t i) {
                return std::chrono::microseconds(
                    (*t)[i].is_number_integer() ? (*t)[i].get<std::int64_t>() : 0);
            };
            response.timings = {
                .dns = us(0), .connect = us(1), .tls = us(2), .firstByte = us(3), .total = us(4)};
        }
        e.response = std::move(response);
    }
    out = std::move(e);
    return true;
}

bool readAll(const fs::path& file, std::string& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

/// The non-empty lines of `contents`, without their line feeds.
std::vector<std::string_view> splitLines(std::string_view contents) {
    std::vector<std::string_view> lines;
    std::size_t begin = 0;
    while (begin < contents.size()) {
        std::size_t end = contents.find('\n', begin);
        if (end == std::string_view::npos) {
            end = contents.size();
        }
        std::string_view one = contents.substr(begin, end - begin);
        if (!one.empty() && one.back() == '\r') {
            one.remove_suffix(1);
        }
        if (!one.empty()) {
            lines.push_back(one);
        }
        begin = end + 1;
    }
    return lines;
}

/// Rewrites the file with the newest lines within the limits (age is the only reason a line goes,
/// readable or not).
bool trim(const fs::path& file, const HistoryLimits& limits, std::string& error) {
    // Over a limit: go down to 90% of it, so the next sends do not rewrite the file again.
    const auto headroom = [](std::size_t limit) {
        return std::max<std::size_t>(1, limit * 9 / 10);
    };
    std::string contents;
    if (!readAll(file, contents)) {
        error = "Cannot read " + pathText(file);
        return false;
    }
    const std::vector<std::string_view> lines = splitLines(contents);
    std::size_t total = 0;
    for (const std::string_view one : lines) {
        total += one.size() + 1;
    }
    const std::size_t keepEntries =
        lines.size() > limits.maxEntries ? headroom(limits.maxEntries) : limits.maxEntries;
    const std::size_t keepBytes =
        total > limits.maxFileBytes ? headroom(limits.maxFileBytes) : limits.maxFileBytes;
    std::size_t first = lines.size() > keepEntries ? lines.size() - keepEntries : 0;
    std::size_t bytes = 0;
    for (std::size_t i = first; i < lines.size(); ++i) {
        bytes += lines[i].size() + 1;
    }
    while (bytes > keepBytes && first + 1 < lines.size()) {
        bytes -= lines[first].size() + 1;
        ++first;
    }
    std::string kept;
    kept.reserve(bytes);
    for (std::size_t i = first; i < lines.size(); ++i) {
        kept.append(lines[i]);
        kept.push_back('\n');
    }
    return writeFileAtomically(file, kept, error);
}

} // namespace

fs::path historyFile(const fs::path& dataDir) { return dataDir / "history" / "history.jsonl"; }

void limitHistoryBody(core::HistoryEntry& entry, const HistoryLimits& limits) {
    if (entry.response && entry.response->body.size() > limits.maxBodyBytes) {
        std::size_t cut = limits.maxBodyBytes;
        // Never end in the middle of a UTF-8 character: if the first dropped byte continues one,
        // cut before its lead byte, looked for within 3 bytes (otherwise it is not UTF-8: cut as
        // is).
        const std::string& body = entry.response->body;
        const auto continues = [&body](std::size_t i) {
            return (static_cast<unsigned char>(body[i]) & 0xC0U) == 0x80U;
        };
        if (continues(cut)) {
            for (std::size_t back = 1; back <= 3 && back <= cut; ++back) {
                if (!continues(cut - back)) {
                    cut -= back;
                    break;
                }
            }
        }
        entry.response->body.resize(cut);
        entry.bodyTruncated = true;
    }
}

namespace {

constexpr char kMark = '\x01'; // stands for one well-formed placeholder

/// `value` with every well-formed placeholder (the grammar of variable resolution) replaced by
/// `kMark`; empty (and `false`) when `value` already holds `kMark`.
bool maskPlaceholders(std::string_view value, std::string& masked) {
    masked.clear();
    if (value.find(kMark) != std::string_view::npos) {
        return false;
    }
    std::size_t at = 0;
    for (const core::Placeholder& p : core::findPlaceholders(value)) {
        masked.append(value.substr(at, p.begin - at));
        masked.push_back(kMark);
        at = p.end;
    }
    masked.append(value.substr(at));
    return true;
}

bool blank(std::string_view text) {
    return std::ranges::all_of(text, [](char c) { return c == ' ' || c == '\t' || c == kMark; });
}

std::string lowered(std::string text) {
    std::ranges::transform(text, text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

/// A `Cookie` header value that is `name={{placeholder}}` pairs and bare placeholders only.
bool cookieOfPlaceholders(std::string_view masked) {
    std::size_t pos = 0;
    while (pos <= masked.size()) {
        std::size_t end = masked.find(';', pos);
        if (end == std::string_view::npos) {
            end = masked.size();
        }
        std::string_view part = masked.substr(pos, end - pos);
        pos = end + 1;
        if (const auto eq = part.find('='); eq != std::string_view::npos) {
            const std::string_view name = part.substr(0, eq);
            const bool nameOk = std::ranges::all_of(name, [](char c) {
                return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '-' ||
                       c == '.' || c == ' ' || c == kMark;
            });
            if (!nameOk || !blank(part.substr(eq + 1))) {
                return false;
            }
        } else if (!blank(part)) {
            return false;
        }
    }
    return true;
}

enum class Shape : std::uint8_t { Plain, Authorization, Cookie };

/// True for a credential that may stay in history: empty, or made of `{{placeholders}}` and
/// nothing typed around them. An `Authorization` value may also start with a scheme word
/// (`Bearer {{token}}`); a `Cookie` value may hold `name=` before each placeholder.
bool onlyPlaceholders(std::string_view value, Shape shape) {
    std::string masked;
    if (!maskPlaceholders(value, masked)) {
        return false;
    }
    switch (shape) {
    case Shape::Plain:
        return blank(masked);
    case Shape::Cookie:
        return cookieOfPlaceholders(masked);
    case Shape::Authorization:
        break;
    }
    if (blank(masked)) {
        return true;
    }
    const std::size_t start = masked.find_first_not_of(" \t");
    const std::size_t end = std::min(masked.find_first_of(" \t", start), masked.size());
    const std::string scheme = lowered(masked.substr(start, end - start));
    return (scheme == "bearer" || scheme == "basic" || scheme == "digest" || scheme == "token") &&
           blank(std::string_view(masked).substr(end));
}

bool namedLike(std::string name, std::initializer_list<std::string_view> wanted) {
    std::ranges::transform(name, name.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::ranges::find(wanted, name) != wanted.end();
}

void redact(std::string& value, Shape shape = Shape::Plain) {
    if (!onlyPlaceholders(value, shape)) {
        value.clear();
    }
}

} // namespace

void redactHistoryEntry(core::HistoryEntry& entry) {
    core::Request& r = entry.request;
    redact(r.auth.password);
    redact(r.auth.token);
    redact(r.auth.keyValue);
    redact(r.auth.oauth2.clientSecret);
    if (r.options.clientKeyPassphrase) {
        redact(*r.options.clientKeyPassphrase);
    }
    for (core::Header& h : r.headers) {
        if (namedLike(h.name, {"authorization", "proxy-authorization"})) {
            redact(h.value, Shape::Authorization);
        } else if (namedLike(h.name, {"cookie"})) {
            redact(h.value, Shape::Cookie);
        }
    }
    if (entry.response) {
        std::erase_if(entry.response->headers, [](const core::Header& h) {
            return namedLike(h.name, {"set-cookie", "set-cookie2"});
        });
    }
}

bool appendHistory(const fs::path& dataDir, const core::HistoryEntry& entry,
                   const HistoryLimits& limits, std::string& error, bool* trimmed) {
    error.clear();
    if (trimmed != nullptr) {
        *trimmed = false;
    }
    const fs::path file = historyFile(dataDir);
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec) {
        error = "Cannot create " + pathText(file.parent_path()) + ": " + ec.message();
        return false;
    }
    core::HistoryEntry limited = entry;
    redactHistoryEntry(limited);
    limitHistoryBody(limited, limits);
    std::string record = line(limited);
    record.push_back('\n');
    {
        // A file that does not end in a line feed (a crash, a hand edit) gets one first, so the
        // new entry never joins a broken line.
        bool needsBreak = false;
        if (std::ifstream probe(file, std::ios::binary | std::ios::ate);
            probe && probe.tellg() > 0) {
            probe.seekg(-1, std::ios::end);
            needsBreak = probe.get() != '\n';
        }
        std::ofstream out(file, std::ios::binary | std::ios::app);
        if (!out) {
            error = "Cannot write " + pathText(file);
            return false;
        }
        if (needsBreak) {
            out.put('\n');
        }
        out.write(record.data(), static_cast<std::streamsize>(record.size()));
        out.flush();
        if (!out) {
            error = "Cannot write " + pathText(file);
            return false;
        }
    }
    // Over a limit? Count lines in chunks, without keeping the file in memory.
    std::size_t count = 0;
    {
        std::ifstream in(file, std::ios::binary);
        std::string chunk(1 << 20, '\0');
        while (in) {
            in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            count += static_cast<std::size_t>(
                std::count(chunk.begin(), chunk.begin() + in.gcount(), '\n'));
        }
    }
    const std::uintmax_t size = fs::file_size(file, ec);
    if (count > limits.maxEntries || (!ec && size > limits.maxFileBytes)) {
        if (trimmed != nullptr) {
            *trimmed = true;
        }
        return trim(file, limits, error);
    }
    return true;
}

std::vector<core::HistoryEntry> loadHistory(const fs::path& dataDir, std::string& error) {
    error.clear();
    const fs::path file = historyFile(dataDir);
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        return {};
    }
    std::string contents;
    if (!readAll(file, contents)) {
        error = "Cannot read " + pathText(file);
        return {};
    }
    std::vector<core::HistoryEntry> entries;
    std::size_t skipped = 0;
    for (const std::string_view one : splitLines(contents)) {
        core::HistoryEntry entry;
        if (parseLine(one, entry)) {
            entries.push_back(std::move(entry));
        } else {
            ++skipped;
        }
    }
    if (skipped > 0) {
        error = std::to_string(skipped) + (skipped == 1 ? " unreadable history line was skipped"
                                                        : " unreadable history lines were skipped");
    }
    return entries;
}

bool clearHistory(const fs::path& dataDir, std::string& error) {
    error.clear();
    const fs::path file = historyFile(dataDir);
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        return true;
    }
    return writeFileAtomically(file, "", error);
}

} // namespace mr::storage
