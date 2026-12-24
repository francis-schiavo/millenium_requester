#include "mock_routes.h"

#include "mr/core/digest.h"
#include "mr/core/json_format.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <exception>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mr::http::detail {

namespace {

using nlohmann::json;
using Params = std::vector<std::pair<std::string, std::string>>;

/// The routes listed in the body of a 404.
const std::vector<std::string>& routeList() {
    static const std::vector<std::string> routes = {
        "/anything",
        "/anything/{path}",
        "/status/{code}",
        "/delay/{s}",
        "/bytes/{n}",
        "/json",
        "/xml",
        "/html",
        "/basic-auth/{user}/{pass}",
        "/bearer",
        "/api-key",
        "/cookies",
        "/cookies/set?{name}={value}",
        "/cookies/delete?{name}",
        "/redirect/{n}",
        "/redirect-to?url={path}",
    };
    return routes;
}

char lower(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

std::string lowered(std::string_view text) {
    std::string out(text);
    std::ranges::transform(out, out.begin(), lower);
    return out;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
                                              [](char x, char y) { return lower(x) == lower(y); });
}

bool startsWithIgnoreCase(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && equalsIgnoreCase(text.substr(0, prefix.size()), prefix);
}

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

std::optional<std::string> findHeader(const MockRequest& request, std::string_view name) {
    for (const auto& [n, v] : request.headers) {
        if (equalsIgnoreCase(n, name)) {
            return v;
        }
    }
    return std::nullopt;
}

std::string dumped(const json& value) {
    return value.dump(2, ' ', false, json::error_handler_t::replace);
}

MockResponse jsonResponse(int status, const json& value) {
    MockResponse res;
    res.status = status;
    res.headers.emplace_back("Content-Type", "application/json");
    res.body = dumped(value);
    return res;
}

MockResponse errorResponse(int status, std::string message) {
    return jsonResponse(status, json{{"error", std::move(message)}});
}

MockResponse textResponse(std::string contentType, std::string body) {
    MockResponse res;
    res.headers.emplace_back("Content-Type", std::move(contentType));
    res.body = std::move(body);
    return res;
}

MockResponse redirect(std::string location) {
    MockResponse res;
    res.status = 302;
    res.headers.emplace_back("Location", std::move(location));
    return res;
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/// Decodes `%XX` (and `+` as a space when @p plusIsSpace); nullopt for a malformed `%`.
std::optional<std::string> decoded(std::string_view text, bool plusIsSpace) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '%') {
            if (i + 2 >= text.size()) {
                return std::nullopt;
            }
            const int hi = hexValue(text[i + 1]);
            const int lo = hexValue(text[i + 2]);
            if (hi < 0 || lo < 0) {
                return std::nullopt;
            }
            out.push_back(static_cast<char>((hi * 16) + lo));
            i += 2;
        } else if (c == '+' && plusIsSpace) {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

/// `a=1&b=2` into pairs (decoded); nullopt for a malformed `%`.
std::optional<Params> parsedParams(std::string_view text) {
    Params params;
    while (!text.empty()) {
        const auto amp = text.find('&');
        const auto part = text.substr(0, amp);
        text = amp == std::string_view::npos ? std::string_view{} : text.substr(amp + 1);
        if (part.empty()) {
            continue;
        }
        const auto eq = part.find('=');
        auto name = decoded(part.substr(0, eq), true);
        auto value = eq == std::string_view::npos ? std::optional<std::string>{""}
                                                  : decoded(part.substr(eq + 1), true);
        if (!name || !value) {
            return std::nullopt;
        }
        params.emplace_back(std::move(*name), std::move(*value));
    }
    return params;
}

/// Pairs as a JSON object: one value as a string, a repeated name as an array.
json paramsJson(const Params& params) {
    json out = json::object();
    for (const auto& [name, value] : params) {
        if (!out.contains(name)) {
            out[name] = value;
        } else if (out[name].is_array()) {
            out[name].push_back(value);
        } else {
            out[name] = json::array({out[name], value});
        }
    }
    return out;
}

bool hasControl(std::string_view text) {
    return std::ranges::any_of(text, [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u < 0x20U || u == 0x7FU;
    });
}

/// The decoded segments of @p path (`/a/b` gives `a`, `b`). Nullopt when the path does not start
/// with `/`, has an empty segment other than the last, a `.` or `..` segment, a malformed `%` or
/// a control character.
std::optional<std::vector<std::string>> pathSegments(std::string_view path) {
    if (path.empty() || path.front() != '/') {
        return std::nullopt;
    }
    std::vector<std::string> segments;
    std::string_view rest = path.substr(1);
    while (true) {
        const auto slash = rest.find('/');
        const auto raw = rest.substr(0, slash);
        const bool last = slash == std::string_view::npos;
        auto segment = decoded(raw, false);
        if (!segment || hasControl(*segment) || *segment == "." || *segment == ".." ||
            (segment->empty() && !last)) {
            return std::nullopt;
        }
        segments.push_back(std::move(*segment));
        if (last) {
            break;
        }
        rest = rest.substr(slash + 1);
    }
    return segments;
}

/// A whole number of 1 to 10 ASCII digits in [@p min, @p max]; nullopt otherwise.
std::optional<std::int64_t> number(std::string_view text, std::int64_t min, std::int64_t max) {
    if (text.empty() || text.size() > 10 ||
        !std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    std::int64_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size() || value < min || value > max) {
        return std::nullopt;
    }
    return value;
}

/// The media type of a `Content-Type` value, lower case, without parameters.
std::string mediaType(std::string_view contentType) {
    return lowered(trimmed(contentType.substr(0, contentType.find(';'))));
}

/// The value of parameter @p name in a header value such as `multipart/form-data; boundary=x`.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a header value, then a parameter name.
std::string headerParam(std::string_view value, std::string_view name) {
    auto pos = value.find(';');
    while (pos != std::string_view::npos) {
        value = value.substr(pos + 1);
        pos = value.find(';');
        const auto part = trimmed(value.substr(0, pos));
        const auto eq = part.find('=');
        if (eq != std::string_view::npos && equalsIgnoreCase(trimmed(part.substr(0, eq)), name)) {
            auto v = trimmed(part.substr(eq + 1));
            if (v.size() >= 2 && v.front() == '"' && v.back() == '"') {
                v = v.substr(1, v.size() - 2);
            }
            return std::string(v);
        }
    }
    return {};
}

/// Text fields and files of a `multipart/form-data` body; stops quietly at anything malformed.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the body, then its boundary.
void parseMultipart(std::string_view body, std::string_view boundary, Params& fields,
                    Params& files) {
    if (boundary.empty() || boundary.size() > 200) {
        return;
    }
    const std::string delimiter = "--" + std::string(boundary);
    auto pos = body.find(delimiter);
    while (pos != std::string_view::npos) {
        pos += delimiter.size();
        if (body.substr(pos, 2) != "\r\n") {
            return; // "--" closes the body; anything else is malformed
        }
        pos += 2;
        const auto headEnd = body.find("\r\n\r\n", pos);
        if (headEnd == std::string_view::npos) {
            return;
        }
        const auto head = body.substr(pos, headEnd - pos);
        const auto contentStart = headEnd + 4;
        const auto next = body.find("\r\n" + delimiter, contentStart);
        if (next == std::string_view::npos) {
            return;
        }
        std::string name;
        bool isFile = false;
        std::string_view lines = head;
        while (!lines.empty()) {
            const auto eol = lines.find("\r\n");
            const auto line = lines.substr(0, eol);
            lines = eol == std::string_view::npos ? std::string_view{} : lines.substr(eol + 2);
            const auto colon = line.find(':');
            if (colon != std::string_view::npos &&
                equalsIgnoreCase(trimmed(line.substr(0, colon)), "Content-Disposition")) {
                const auto value = line.substr(colon + 1);
                name = headerParam(value, "name");
                isFile = value.find("filename=") != std::string_view::npos;
            }
        }
        (isFile ? files : fields)
            .emplace_back(std::move(name),
                          std::string(body.substr(contentStart, next - contentStart)));
        pos = next + 2;
    }
}

/// The `/anything` echo of @p request: `200` with the echo, or `400` for a JSON body nested too
/// deeply.
MockResponse echo(const MockRequest& request, const Params& args) {
    json headers = json::object();
    for (const auto& [name, value] : request.headers) {
        const auto key = lowered(name);
        if (headers.contains(key)) {
            headers[key] = headers[key].get<std::string>() + ", " + value;
        } else {
            headers[key] = value;
        }
    }
    const auto host = findHeader(request, "Host").value_or("127.0.0.1");
    std::string url = "http://" + host + request.path;
    if (!request.query.empty()) {
        url += "?" + request.query;
    }

    json parsed = nullptr;
    Params form;
    Params files;
    const auto contentType = findHeader(request, "Content-Type").value_or("");
    const auto media = mediaType(contentType);
    if (media == "application/json" || (media.size() > 5 && media.ends_with("+json"))) {
        auto body = parseJsonLimited(request.body);
        if (body.result == MockJson::Result::TooDeep) {
            return errorResponse(400, std::string(kMockJsonTooDeepMessage));
        }
        parsed = std::move(body.value);
    } else if (media == "application/x-www-form-urlencoded") {
        form = parsedParams(request.body).value_or(Params{});
    } else if (media == "multipart/form-data") {
        parseMultipart(request.body, headerParam(contentType, "boundary"), form, files);
    }
    return jsonResponse(200, json{{"method", request.method},
                                  {"url", url},
                                  {"args", paramsJson(args)},
                                  {"headers", headers},
                                  {"body", request.body},
                                  {"json", parsed},
                                  {"form", paramsJson(form)},
                                  {"files", paramsJson(files)}});
}

/// The same bytes on every call: xorshift32 from a fixed seed.
std::string deterministicBytes(std::size_t count) {
    std::string out(count, '\0');
    std::uint32_t x = 0x2545F491U;
    for (auto& c : out) {
        x ^= x << 13U;
        x ^= x >> 17U;
        x ^= x << 5U;
        c = static_cast<char>(x & 0xFFU);
    }
    return out;
}

constexpr std::string_view kJsonDocument = R"({
  "slideshow": {
    "title": "Sample Slide Show",
    "author": "Millenium Requester",
    "date": "2026-12-24",
    "slides": [
      {"title": "Wake up to WonderWidgets!", "type": "all"},
      {"title": "Overview", "type": "all", "items": ["Why WonderWidgets are great", "Who buys WonderWidgets"]}
    ]
  }
}
)";

constexpr std::string_view kXmlDocument = R"(<?xml version="1.0" encoding="UTF-8"?>
<slideshow title="Sample Slide Show" author="Millenium Requester" date="2026-12-24">
  <slide type="all">
    <title>Wake up to WonderWidgets!</title>
  </slide>
  <slide type="all">
    <title>Overview</title>
    <item>Why WonderWidgets are great</item>
    <item>Who buys WonderWidgets</item>
  </slide>
</slideshow>
)";

constexpr std::string_view kHtmlDocument = R"(<!DOCTYPE html>
<html lang="en">
<head><meta charset="utf-8"><title>Mock server</title></head>
<body>
<h1>Millenium Requester mock server</h1>
<p>This page comes from the mock server inside the app.</p>
</body>
</html>
)";

/// RFC 7230 token characters (cookie names).
bool isTokenChar(char c) {
    const auto u = static_cast<unsigned char>(c);
    if (u <= 0x20U || u >= 0x7FU) {
        return false;
    }
    return std::string_view("()<>@,;:\\\"/[]?={}").find(c) == std::string_view::npos;
}

bool isCookieName(std::string_view name) {
    return !name.empty() && std::ranges::all_of(name, isTokenChar);
}

/// RFC 6265 cookie-octet characters.
bool isCookieValue(std::string_view value) {
    return std::ranges::all_of(value, [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u == 0x21U || (u >= 0x23U && u <= 0x2BU) || (u >= 0x2DU && u <= 0x3AU) ||
               (u >= 0x3CU && u <= 0x5BU) || (u >= 0x5DU && u <= 0x7EU);
    });
}

MockResponse cookiesEcho(const MockRequest& request) {
    json cookies = json::object();
    std::string_view rest;
    const auto header = findHeader(request, "Cookie").value_or("");
    rest = header;
    while (!rest.empty()) {
        const auto semi = rest.find(';');
        const auto part = trimmed(rest.substr(0, semi));
        rest = semi == std::string_view::npos ? std::string_view{} : rest.substr(semi + 1);
        const auto eq = part.find('=');
        if (eq == std::string_view::npos || eq == 0) {
            continue;
        }
        cookies[std::string(part.substr(0, eq))] = std::string(part.substr(eq + 1));
    }
    return jsonResponse(200, json{{"cookies", cookies}});
}

MockResponse cookiesChange(const Params& params, bool remove) {
    MockResponse res = redirect("/cookies");
    for (const auto& [name, value] : params) {
        if (!isCookieName(name) || (!remove && !isCookieValue(value))) {
            return errorResponse(400, "Invalid cookie name or value");
        }
        std::string cookie = name;
        cookie += '=';
        cookie += remove ? "; Expires=Thu, 01 Jan 1970 00:00:00 GMT; Max-Age=0" : value;
        cookie += "; Path=/";
        res.headers.emplace_back("Set-Cookie", std::move(cookie));
    }
    return res;
}

MockResponse redirectTo(const Params& params) {
    const auto it = std::ranges::find_if(params, [](const auto& p) { return p.first == "url"; });
    if (it == params.end()) {
        return errorResponse(400, "redirect-to needs ?url=<path on the mock server>");
    }
    const std::string& target = it->second;
    const bool printable = std::ranges::all_of(target, [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u > 0x20U && u < 0x7FU && c != '\\';
    });
    if (target.empty() || target.front() != '/' || target.starts_with("//") || !printable) {
        return errorResponse(400,
                             "redirect-to only goes to a path on the mock server, such as /json");
    }
    return redirect(target);
}

MockResponse basicAuth(const MockRequest& request, const std::string& user,
                       const std::string& pass) {
    const auto header = findHeader(request, "Authorization").value_or("");
    if (startsWithIgnoreCase(header, "Basic ")) {
        const auto credentials =
            mr::core::base64Decode(trimmed(std::string_view(header).substr(6)));
        if (credentials && *credentials == user + ":" + pass) {
            return jsonResponse(200, json{{"authenticated", true}, {"user", user}});
        }
    }
    auto res = errorResponse(401, "Wrong or missing user name and password");
    res.headers.emplace_back("WWW-Authenticate", R"(Basic realm="mock")");
    return res;
}

MockResponse bearer(const MockRequest& request) {
    const auto header = findHeader(request, "Authorization").value_or("");
    if (startsWithIgnoreCase(header, "Bearer ")) {
        const auto token = trimmed(std::string_view(header).substr(7));
        if (!token.empty()) {
            return jsonResponse(200, json{{"authenticated", true}, {"token", std::string(token)}});
        }
    }
    auto res = errorResponse(401, "Missing bearer token");
    res.headers.emplace_back("WWW-Authenticate", "Bearer");
    return res;
}

MockResponse apiKey(const MockRequest& request) {
    const auto key = findHeader(request, "X-API-Key");
    if (!key) {
        return errorResponse(401, "Missing X-API-Key header");
    }
    if (*key != "mock-key") {
        return errorResponse(403, "Wrong API key; the mock server accepts mock-key");
    }
    return jsonResponse(200, json{{"authenticated", true}});
}

MockResponse notFound(const std::string& path) {
    return jsonResponse(404, json{{"error", "No route for " + path}, {"routes", routeList()}});
}

MockResponse dispatch(const MockRequest& request, const std::vector<std::string>& segments,
                      const Params& params) {
    const auto& first = segments.front();
    const std::size_t count = segments.size();
    const auto second = count > 1 ? std::string_view(segments[1]) : std::string_view{};

    if (first == "anything") {
        return echo(request, params);
    }
    if (first == "status" && count == 2) {
        const auto code = number(second, 100, 599);
        if (!code) {
            return errorResponse(400, "The status code must be a number from 100 to 599");
        }
        MockResponse res;
        res.status = static_cast<int>(*code);
        return res;
    }
    if (first == "delay" && count == 2) {
        const auto seconds = number(second, 0, kMockMaxDelaySeconds);
        if (!seconds) {
            return errorResponse(400, "The delay must be a whole number of seconds from 0 to 10");
        }
        auto res = echo(request, params);
        if (res.status == 200) {
            res.delay = std::chrono::seconds(*seconds);
        }
        return res;
    }
    if (first == "bytes" && count == 2) {
        const auto n = number(second, 0, static_cast<std::int64_t>(kMockMaxBytes));
        if (!n) {
            return errorResponse(400, "The byte count must be a number from 0 to 1048576");
        }
        return textResponse("application/octet-stream",
                            deterministicBytes(static_cast<std::size_t>(*n)));
    }
    if (count == 1 && first == "json") {
        return textResponse("application/json", std::string(kJsonDocument));
    }
    if (count == 1 && first == "xml") {
        return textResponse("application/xml", std::string(kXmlDocument));
    }
    if (count == 1 && first == "html") {
        return textResponse("text/html; charset=utf-8", std::string(kHtmlDocument));
    }
    if (first == "basic-auth" && count == 3) {
        return basicAuth(request, segments[1], segments[2]);
    }
    if (count == 1 && first == "bearer") {
        return bearer(request);
    }
    if (count == 1 && first == "api-key") {
        return apiKey(request);
    }
    if (first == "cookies") {
        if (count == 1) {
            return cookiesEcho(request);
        }
        if (count == 2 && (second == "set" || second == "delete")) {
            return cookiesChange(params, second == "delete");
        }
    }
    if (first == "redirect" && count == 2) {
        const auto n = number(second, 1, kMockMaxRedirects);
        if (!n) {
            return errorResponse(400, "The redirect count must be a number from 1 to 10");
        }
        return redirect(*n == 1 ? "/anything" : "/redirect/" + std::to_string(*n - 1));
    }
    if (count == 1 && first == "redirect-to") {
        return redirectTo(params);
    }
    return notFound(request.path);
}

} // namespace

MockJson parseJsonLimited(std::string_view body, int maxDepth) {
    MockJson out;
    if (!mr::core::jsonNestingWithin(body, maxDepth)) {
        out.result = MockJson::Result::TooDeep;
        return out;
    }
    auto value = json::parse(body, nullptr, false);
    if (value.is_discarded()) {
        return out;
    }
    out.result = MockJson::Result::Ok;
    out.value = std::move(value);
    return out;
}

void MockState::reset() { const std::lock_guard<std::mutex> lock(mutex_); }

MockResponse route(const MockRequest& request, [[maybe_unused]] MockState& state) {
    try {
        if (request.body.size() > kMockMaxBodyBytes) {
            return errorResponse(413, "The request body is larger than 1 MB");
        }
        const auto segments = pathSegments(request.path);
        if (!segments) {
            return errorResponse(400, "Invalid path");
        }
        const auto params = parsedParams(request.query);
        if (!params) {
            return errorResponse(400, "Invalid query");
        }
        return dispatch(request, *segments, *params);
    } catch (const std::exception&) {
        return errorResponse(400, "The mock server could not read this request");
    }
}

} // namespace mr::http::detail
