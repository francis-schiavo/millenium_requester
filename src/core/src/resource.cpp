#include "mr/core/resource.h"

#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/model.h"
#include "mr/core/variables.h"

#include <algorithm>
#include <cstddef>
#include <nlohmann/json.hpp> // IWYU pragma: keep (json_fwd is ignored by the include check)
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::core {

namespace {

/// The parts of a resource path: its segments (split on '/', trailing '/' dropped), the index of
/// the first segment after the scheme and host, of the base segment and of the version segment
/// (npos when absent).
struct Segments {
    std::vector<std::string> parts;
    std::size_t first = 0;
    std::size_t base = std::string::npos;
    std::size_t version = std::string::npos;
};

std::string_view trimmed(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

bool isPlaceholder(std::string_view segment) {
    return segment.find("{{") != std::string_view::npos;
}

/// A segment that is not a folder of New Resource: a placeholder, a route parameter (`:id`,
/// `{id}`), `.` or `..`.
bool isNotFolder(std::string_view segment) {
    return segment.empty() || isPlaceholder(segment) || segment.front() == ':' ||
           (segment.front() == '{' && segment.back() == '}') || segment == "." || segment == "..";
}

bool isVersion(std::string_view segment) {
    return segment.size() >= 2 && segment.front() == 'v' &&
           std::all_of(segment.begin() + 1, segment.end(),
                       [](char c) { return c >= '0' && c <= '9'; });
}

Segments split(std::string_view path) {
    path = trimmed(path);
    while (!path.empty() && path.back() == '/') {
        path.remove_suffix(1);
    }
    Segments s;
    std::size_t start = 0;
    while (true) {
        const auto slash = path.find('/', start);
        s.parts.emplace_back(
            path.substr(start, slash == std::string_view::npos ? slash : slash - start));
        if (slash == std::string_view::npos) {
            break;
        }
        start = slash + 1;
    }
    // "https://host/..." : the scheme, the empty part and the host are never the resource.
    std::size_t& first = s.first;
    if (!s.parts.empty() && s.parts[0].ends_with(':')) {
        first = s.parts.size() > 1 && s.parts[1].empty() ? 3 : 1;
    } else if (s.parts.size() > 1 && !isPlaceholder(s.parts[0]) &&
               s.parts[0].find_first_of(".:") != std::string::npos) {
        // A host typed without a scheme: "api.example.com/..." or "localhost:8080/...".
        first = 1;
    }
    for (std::size_t i = s.parts.size(); i-- > first;) {
        if (!s.parts[i].empty() && !isPlaceholder(s.parts[i])) {
            s.base = i;
            break;
        }
    }
    for (std::size_t i = first; s.base != std::string::npos && i < s.base; ++i) {
        if (isVersion(s.parts[i])) {
            s.version = i;
            break;
        }
    }
    return s;
}

std::string baseName(std::string_view segment) {
    std::string out;
    for (const char c : segment) {
        if (c >= 'A' && c <= 'Z') {
            out += static_cast<char>(c - 'A' + 'a');
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') {
            out += c;
        } else if (c == '-' || c == '.') {
            out += '_';
        }
    }
    return out;
}

constexpr std::string_view kStatusTest = "test('status is 2xx', () => {\n"
                                         "  expect(res.status).toBeGreaterThanOrEqual(200);\n"
                                         "  expect(res.status).toBeLessThan(300);\n"
                                         "});\n";

/// The create request's tests: the 2xx check, then (on a 2xx) saving `idField` into `variable`
/// of the script store `store` (`collection` or `folder`).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): all are names; the tests pin the order
std::string createScript(const std::string& idField, const std::string& variable,
                         const std::string& store) {
    const std::string field = nlohmann::json(idField).dump();
    const std::string name = nlohmann::json("create returned \"" + idField + "\"").dump();
    return std::string(kStatusTest) + "if (res.status >= 200 && res.status < 300) {\n" + "  test(" +
           name + ", () => {\n" + "    const id = res.json()[" + field + "];\n" +
           "    expect(id === undefined || id === null).toBe(false);\n" + "    " + store +
           ".set('" + variable + "', String(id));\n" + "  });\n" + "}\n";
}

RequestItem makeItem(const std::string& name, const std::string& method, const std::string& url,
                     bool jsonBody, std::string testScript) {
    RequestItem item;
    item.slug = name;
    item.name = name;
    item.request.method = method;
    item.request.url = url;
    if (jsonBody) {
        item.request.body.kind = BodyKind::Json;
        item.request.body.text = "{}";
    }
    item.testScript = std::move(testScript);
    return item;
}

} // namespace

ResourceGuess guessResource(std::string_view path) {
    const Segments s = split(path);
    ResourceGuess guess;
    if (s.base == std::string::npos) {
        return guess;
    }
    guess.folderName = s.parts[s.base];
    const std::string variable = baseName(guess.folderName) + ":last_id";
    if (isValidVariableName(variable)) {
        guess.variable = variable;
    }
    if (s.version != std::string::npos) {
        guess.version = s.parts[s.version];
    }
    return guess;
}

std::string resourceRefusal(const ResourceOptions& options) {
    const std::string_view path = trimmed(options.path);
    if (path.empty()) {
        return "Type the resource path, for example /api/v1/categories";
    }
    if (path.find_first_of("?#") != std::string_view::npos) {
        return "The path must not have a query or fragment";
    }
    if (split(path).base == std::string::npos) {
        return "The path needs a resource name, for example /categories";
    }
    if (trimmed(options.folderName).empty()) {
        return "Type a folder name";
    }
    if (!isValidVariableName(options.variable)) {
        return "Variable name \"" + options.variable + "\" is not snake_case";
    }
    if (options.idField.empty()) {
        return "Type the ID field, for example id";
    }
    return {};
}

GeneratedResource makeResource(const ResourceOptions& options) {
    Segments s = split(options.path);
    GeneratedResource out;
    // The folders: the segments between the host and the resource that are not empty and not
    // placeholders.
    std::size_t versionAt = std::string::npos;
    for (std::size_t i = s.first; i < s.base && i < s.parts.size(); ++i) {
        if (isNotFolder(s.parts[i])) {
            continue;
        }
        if (i == s.version && options.useVersionFolder) {
            out.versionIndex = out.parents.size();
            versionAt = i;
        }
        out.parents.push_back(s.parts[i]);
    }
    if (out.versionIndex) {
        // ParentDir(0) is the resource folder; each folder below the version one adds one.
        s.parts[versionAt] =
            "{{ParentDir(" + std::to_string(out.parents.size() - *out.versionIndex) + ")}}";
    }
    std::string base;
    for (std::size_t i = 0; i < s.parts.size(); ++i) {
        if (i > 0) {
            base += '/';
        }
        base += s.parts[i];
    }
    const std::string item = base + "/{{" + options.variable + "}}";
    const std::string status(kStatusTest);
    Folder& f = out.resource;
    f.name = std::string(trimmed(options.folderName));
    f.slug = slugify(f.name);
    f.requests = {makeItem("list", "GET", base, false, status),
                  makeItem("create", "POST", base, true,
                           createScript(options.idField, options.variable,
                                        out.versionIndex ? "folder" : "collection")),
                  makeItem("show", "GET", item, false, status),
                  makeItem("update", "PATCH", item, true, status),
                  makeItem("delete", "DELETE", item, false, status)};
    for (const RequestItem& r : f.requests) {
        f.order.push_back(r.slug);
    }
    out.variable = Variable{.name = options.variable, .value = "", .secret = false};
    return out;
}

} // namespace mr::core
