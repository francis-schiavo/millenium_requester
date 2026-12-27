#include "mr/core/cookies.h"
#include "mr/core/environment.h"
#include "variable_names.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <mr/core/json_format.h>
#include <mr/storage/app_data.h>
#include <mr/storage/format.h>
#include <mr/storage/store.h>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mr::storage {
namespace {

namespace fs = std::filesystem;

/// UTF-8 text of a path on every platform.
std::string utf8(const fs::path& p) {
    const auto u8 = p.generic_u8string();
    return {u8.begin(), u8.end()};
}

bool readText(const fs::path& file, std::string& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

bool fileExists(const fs::path& file) {
    std::error_code ec;
    return fs::exists(fs::symlink_status(file, ec));
}

/// The refusal text for names in `globals` (read from `file`) that are not snake_case, or empty.
std::string badGlobalNames(const core::Globals& globals, const fs::path& file) {
    detail::BadNames bad;
    const auto name = utf8(file.filename());
    bad.addDeclared(globals.variables, name);
    bad.addCurrent(globals.current, name);
    return bad.error();
}

} // namespace

core::Globals loadGlobals(const fs::path& file, std::string& error) {
    error.clear();
    if (!fileExists(file)) {
        return {};
    }
    std::string text;
    if (!readText(file, text)) {
        error = "Cannot read " + utf8(file);
        return {};
    }
    auto parsed = parseGlobalsYaml(text);
    if (!parsed.value) {
        error = utf8(file) + ": " + parsed.error;
        return {};
    }
    if (auto bad = badGlobalNames(*parsed.value, file); !bad.empty()) {
        error = std::move(bad);
        return {};
    }
    return std::move(*parsed.value);
}

bool saveGlobals(const fs::path& file, const core::Globals& globals, std::string& error) {
    error.clear();
    const auto contents = writeGlobalsYaml(globals);
    if (fileExists(file)) {
        std::string text;
        if (!readText(file, text)) {
            error = "Not saved: " + utf8(file) + " could not be read";
            return false;
        }
        const auto parsed = parseGlobalsYaml(text);
        if (!parsed.value) {
            error = "Not saved: " + utf8(file) + " cannot be read (" + parsed.error + ")";
            return false;
        }
        if (const auto bad = badGlobalNames(*parsed.value, file); !bad.empty()) {
            error = "Not saved: " + utf8(file) + " cannot be read (" + bad + ")";
            return false;
        }
        if (text == contents || writeGlobalsYaml(*parsed.value) == contents) {
            return true;
        }
    }
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec) {
        error = "Cannot create " + utf8(file.parent_path()) + ": " + ec.message();
        return false;
    }
    return writeFileAtomically(file, contents, error);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): documented order
std::string cookieJarKey(std::string_view collectionDir, std::string_view environmentSlug) {
    std::uint64_t hash = 14695981039346656037ULL; // FNV-1a, 64 bit
    const auto feed = [&hash](std::string_view bytes) {
        for (const char ch : bytes) {
            hash ^= static_cast<unsigned char>(ch);
            hash *= 1099511628211ULL;
        }
    };
    feed(collectionDir);
    feed("\n");
    feed(environmentSlug);
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string key(16, '0');
    for (std::size_t i = 16; i-- > 0;) {
        key[i] = kDigits[hash & 0xF];
        hash >>= 4;
    }
    return key;
}

namespace {

/// The cookies of a jar file's text, or false with `error` when it is not a jar.
bool parseJar(const std::string& text, std::vector<core::Cookie>& out, std::string& error) {
    using nlohmann::json;
    const json doc = core::jsonNestingWithin(text, core::kMaxJsonDepth)
                         ? json::parse(text, nullptr, false)
                         : json(nullptr);
    if (!doc.is_object()) {
        error = "not a cookie jar (invalid JSON)";
        return false;
    }
    if (const auto v = doc.find("version"); v == doc.end() || !v->is_number_integer() || *v != 1) {
        error = "unsupported cookie jar version";
        return false;
    }
    const auto list = doc.find("cookies");
    if (list == doc.end() || !list->is_array()) {
        error = "not a cookie jar (no cookies list)";
        return false;
    }
    const auto textOf = [](const json& o, const char* key) {
        const auto it = o.find(key);
        return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    const auto flag = [](const json& o, const char* key) {
        const auto it = o.find(key);
        return it != o.end() && it->is_boolean() && it->get<bool>();
    };
    out.clear();
    for (const json& item : *list) {
        if (!item.is_object()) {
            error = "not a cookie jar (a cookie is not an object)";
            return false;
        }
        core::Cookie c;
        c.domain = textOf(item, "domain");
        c.includeSubdomains = flag(item, "includeSubdomains");
        c.path = textOf(item, "path");
        c.secure = flag(item, "secure");
        if (const auto e = item.find("expires"); e != item.end() && e->is_number_integer()) {
            c.expires = e->get<std::int64_t>();
        }
        c.name = textOf(item, "name");
        c.value = textOf(item, "value");
        c.httpOnly = flag(item, "httpOnly");
        out.push_back(std::move(c));
    }
    return true;
}

std::int64_t nowSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// Only persistent cookies that have not expired are stored.
std::vector<core::Cookie> storable(const std::vector<core::Cookie>& cookies) {
    std::vector<core::Cookie> out;
    const std::int64_t now = nowSeconds();
    for (const core::Cookie& c : cookies) {
        if (c.expires > now) {
            out.push_back(c);
        }
    }
    return out;
}

std::string writeJar(std::string_view collection, std::string_view environment,
                     const std::vector<core::Cookie>& cookies) {
    using nlohmann::json;
    json list = json::array();
    for (const core::Cookie& c : cookies) {
        list.push_back({{"domain", c.domain},
                        {"includeSubdomains", c.includeSubdomains},
                        {"path", c.path},
                        {"secure", c.secure},
                        {"expires", c.expires},
                        {"name", c.name},
                        {"value", c.value},
                        {"httpOnly", c.httpOnly}});
    }
    const json doc = {{"version", 1},
                      {"collection", std::string(collection)},
                      {"environment", std::string(environment)},
                      {"cookies", list}};
    return doc.dump(2) + "\n";
}

} // namespace

std::vector<core::Cookie> loadCookieJar(const fs::path& file, std::string& error) {
    error.clear();
    if (!fileExists(file)) {
        return {};
    }
    std::string text;
    if (!readText(file, text)) {
        error = "Cannot read " + utf8(file);
        return {};
    }
    std::vector<core::Cookie> cookies;
    if (std::string why; !parseJar(text, cookies, why)) {
        error = utf8(file) + ": " + why;
        return {};
    }
    return storable(cookies);
}

bool saveCookieJar(const fs::path& file, std::string_view collection, std::string_view environment,
                   const std::vector<core::Cookie>& cookies, std::string& error) {
    error.clear();
    const std::vector<core::Cookie> wanted = storable(cookies);
    if (fileExists(file)) {
        std::string text;
        if (!readText(file, text)) {
            error = "Not saved: " + utf8(file) + " could not be read";
            return false;
        }
        std::vector<core::Cookie> existing;
        if (std::string why; !parseJar(text, existing, why)) {
            error = "Not saved: " + utf8(file) + " cannot be read (" + why + ")";
            return false;
        }
        if (existing == wanted) {
            return true; // same meaning (labels are informational)
        }
    } else if (wanted.empty()) {
        return true;
    }
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec) {
        error = "Cannot create " + utf8(file.parent_path()) + ": " + ec.message();
        return false;
    }
    return writeFileAtomically(file, writeJar(collection, environment, wanted), error);
}

} // namespace mr::storage
