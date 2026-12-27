#include "cookies.h"

#include "mr/core/cookies.h"

#include <charconv>
#include <cstdint>
#include <ctime>
#include <curl/curl.h>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mr::http::detail {
namespace {

struct ListDeleter {
    void operator()(curl_slist* l) const noexcept { curl_slist_free_all(l); }
};

constexpr std::string_view kHttpOnly = "#HttpOnly_";

bool clean(const std::string& field) { return field.find_first_of("\t\r\n") == std::string::npos; }

} // namespace

std::string toNetscapeLine(const core::Cookie& c) {
    if (c.domain.empty() || c.name.empty() || !clean(c.domain) || !clean(c.path) ||
        !clean(c.name) || !clean(c.value)) {
        return {};
    }
    std::string line;
    if (c.httpOnly) {
        line += kHttpOnly;
    }
    line += c.domain + '\t' + (c.includeSubdomains ? "TRUE" : "FALSE") + '\t' +
            (c.path.empty() ? "/" : c.path) + '\t' + (c.secure ? "TRUE" : "FALSE") + '\t' +
            std::to_string(c.expires) + '\t' + c.name + '\t' + c.value;
    return line;
}

bool fromNetscapeLine(const std::string& raw, core::Cookie& out) {
    std::string_view line = raw;
    bool httpOnly = false;
    if (line.starts_with(kHttpOnly)) {
        httpOnly = true;
        line.remove_prefix(kHttpOnly.size());
    } else if (line.starts_with('#')) {
        return false;
    }
    std::vector<std::string_view> fields;
    while (fields.size() < 6) {
        const auto tab = line.find('\t');
        if (tab == std::string_view::npos) {
            return false;
        }
        fields.push_back(line.substr(0, tab));
        line.remove_prefix(tab + 1);
    }
    fields.push_back(line); // the value keeps any further tabs
    core::Cookie c;
    c.domain = std::string(fields[0]);
    c.includeSubdomains = fields[1] == "TRUE";
    c.path = std::string(fields[2]);
    c.secure = fields[3] == "TRUE";
    const std::string expires(fields[4]);
    if (std::from_chars(expires.data(), expires.data() + expires.size(), c.expires).ec !=
        std::errc{}) {
        return false;
    }
    c.name = std::string(fields[5]);
    c.value = std::string(fields[6]);
    c.httpOnly = httpOnly;
    out = std::move(c);
    return true;
}

CURLcode loadCookies(CURL* handle, const std::vector<core::Cookie>& cookies) {
    // An empty file name turns the engine on without reading a file.
    if (const CURLcode code = curl_easy_setopt(handle, CURLOPT_COOKIEFILE, ""); code != CURLE_OK) {
        return code;
    }
    for (const core::Cookie& cookie : cookies) {
        const std::string line = toNetscapeLine(cookie);
        if (line.empty()) {
            continue;
        }
        if (const CURLcode code = curl_easy_setopt(handle, CURLOPT_COOKIELIST, line.c_str());
            code != CURLE_OK) {
            return code;
        }
    }
    return CURLE_OK;
}

std::vector<core::Cookie> readCookies(CURL* handle) {
    std::vector<core::Cookie> result;
    curl_slist* raw = nullptr;
    if (curl_easy_getinfo(handle, CURLINFO_COOKIELIST, &raw) != CURLE_OK) {
        return result;
    }
    const std::unique_ptr<curl_slist, ListDeleter> list(raw);
    // libcurl keeps a cookie the server expired (`Max-Age=0`) listed with a past expiry.
    const auto now = static_cast<std::int64_t>(std::time(nullptr));
    for (const curl_slist* item = list.get(); item != nullptr; item = item->next) {
        core::Cookie cookie;
        if (item->data != nullptr && fromNetscapeLine(item->data, cookie) &&
            (cookie.expires == 0 || cookie.expires > now)) {
            result.push_back(std::move(cookie));
        }
    }
    return result;
}

} // namespace mr::http::detail
