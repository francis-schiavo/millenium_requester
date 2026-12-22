#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <iterator>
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

constexpr int kLastBodyKind = static_cast<int>(core::BodyKind::File);
constexpr int kLastAuthKind = static_cast<int>(core::AuthKind::ApiKey);
constexpr int kLastProxyMode = static_cast<int>(core::ProxyMode::Manual);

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
        options["proxy"] = static_cast<int>(*r.options.proxy);
    }
    put("proxyUrl", r.options.proxyUrl);
    return {{"method", r.method},
            {"url", r.url},
            {"headers", headersToJson(r.headers)},
            {"body",
             {{"kind", static_cast<int>(r.body.kind)},
              {"text", r.body.text},
              {"contentType", r.body.contentType},
              {"fields", fields},
              {"filePath", r.body.filePath}}},
            {"auth",
             {{"kind", static_cast<int>(r.auth.kind)},
              {"username", r.auth.username},
              {"password", r.auth.password},
              {"token", r.auth.token},
              {"keyName", r.auth.keyName},
              {"keyValue", r.auth.keyValue},
              {"in", static_cast<int>(r.auth.in)}}},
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

int boundedInt(const json& o, const char* key, int last) {
    const std::int64_t v = integer(o, key);
    return v < 0 || v > last ? 0 : static_cast<int>(v);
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
        r.body.kind = static_cast<core::BodyKind>(boundedInt(*b, "kind", kLastBodyKind));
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
        r.auth.kind = static_cast<core::AuthKind>(boundedInt(*a, "kind", kLastAuthKind));
        r.auth.username = text(*a, "username");
        r.auth.password = text(*a, "password");
        r.auth.token = text(*a, "token");
        r.auth.keyName = text(*a, "keyName");
        r.auth.keyValue = text(*a, "keyValue");
        r.auth.in = boundedInt(*a, "in", 1) == 1 ? core::ApiKeyIn::Query : core::ApiKeyIn::Header;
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
            r.options.proxy = static_cast<core::ProxyMode>(boundedInt(*p, "proxy", kLastProxyMode));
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
    const json doc = json::parse(raw.begin(), raw.end(), nullptr, false);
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
        // Never end in the middle of a UTF-8 character: back up over continuation bytes.
        while (cut > 0 &&
               (static_cast<unsigned char>(entry.response->body[cut]) & 0xC0U) == 0x80U) {
            --cut;
        }
        entry.response->body.resize(cut);
        entry.bodyTruncated = true;
    }
}

namespace {

/// True for a credential that may stay in history: empty, or made of `{{placeholders}}` only.
/// With `allowScheme`, a word such as `Bearer` may stand before them (`Bearer {{token}}`).
bool onlyPlaceholders(std::string_view value, bool allowScheme) {
    std::size_t pos = 0;
    while (pos < value.size()) {
        while (pos < value.size() && (value[pos] == ' ' || value[pos] == '\t')) {
            ++pos;
        }
        const std::size_t end = std::min(value.find_first_of(" \t", pos), value.size());
        const std::string_view word = value.substr(pos, end - pos);
        pos = end;
        if (word.empty() || word.find("{{") != std::string_view::npos) {
            continue; // a word with a placeholder in it (`sid={{id}}`)
        }
        std::string lower(word);
        std::ranges::transform(lower, lower.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!allowScheme ||
            (lower != "bearer" && lower != "basic" && lower != "digest" && lower != "token")) {
            return false;
        }
    }
    return true;
}

bool namedLike(std::string name, std::initializer_list<std::string_view> wanted) {
    std::ranges::transform(name, name.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::ranges::find(wanted, name) != wanted.end();
}

void redact(std::string& value, bool allowScheme = false) {
    if (!onlyPlaceholders(value, allowScheme)) {
        value.clear();
    }
}

} // namespace

void redactHistoryEntry(core::HistoryEntry& entry) {
    core::Request& r = entry.request;
    redact(r.auth.password);
    redact(r.auth.token);
    redact(r.auth.keyValue);
    if (r.options.clientKeyPassphrase) {
        redact(*r.options.clientKeyPassphrase);
    }
    for (core::Header& h : r.headers) {
        if (namedLike(h.name, {"authorization", "proxy-authorization", "cookie"})) {
            redact(h.value, true);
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
