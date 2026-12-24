#include "import_internal.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <map>
#include <mr/core/collection.h>
#include <mr/core/environment.h>
#include <mr/core/functions.h>
#include <mr/core/inherit.h>
#include <mr/core/model.h>
#include <mr/core/url.h>
#include <mr/openapi/export.h>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <yaml-cpp/yaml.h>

namespace mr::openapi {

namespace {

using detail::lowerAscii;

constexpr std::array<const char*, 8> kMethods = {"get",     "put",  "post",  "delete",
                                                 "options", "head", "patch", "trace"};
constexpr std::size_t kMaxExampleDepth = 100;
/// The function warning lists this many calls, then ` and <N> more`.
constexpr std::size_t kMaxListedFunctions = 10;

Json newObject() { return Json::object(); }

/// Appends @p key (no search for an existing one: keys are unique by construction).
void put(Json& object, std::string key, Json value) {
    object.get_ref<Json::object_t&>().emplace_back(std::move(key), std::move(value));
}

bool contains(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

/// The lowercase words of @p name: split at non-alphanumerics, at a lower-to-upper camelCase step
/// and before the last capital of an acronym run (`APIKey` gives `api`, `key`).
std::vector<std::string> nameWords(const std::string& name) {
    std::vector<std::string> words;
    std::string current;
    const auto flush = [&] {
        if (!current.empty()) {
            words.push_back(std::move(current));
            current.clear();
        }
    };
    const auto isUpper = [](char ch) { return ch >= 'A' && ch <= 'Z'; };
    const auto isLower = [](char ch) { return ch >= 'a' && ch <= 'z'; };
    const auto isDigit = [](char ch) { return ch >= '0' && ch <= '9'; };
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char ch = name[i];
        if (!isUpper(ch) && !isLower(ch) && !isDigit(ch)) {
            flush();
            continue;
        }
        if (isUpper(ch) && !current.empty()) {
            const char prev = name[i - 1];
            const bool nextLower = i + 1 < name.size() && isLower(name[i + 1]);
            if (isLower(prev) || isDigit(prev) || (isUpper(prev) && nextLower)) {
                flush();
            }
        }
        current += static_cast<char>(isUpper(ch) ? ch - 'A' + 'a' : ch);
    }
    flush();
    return words;
}

/// True for names that probably carry a credential: their values are never used as examples.
/// Export errs on the side of redacting. A name is sensitive when its letters and digits (any
/// case, separators dropped) contain a credential word such as `token`, `password` or `apikey`
/// (`accessToken`, `JSESSIONID`, `password1`), or when one of its words is `auth`, `key`, `pin`
/// and the like (`x-auth`, `keyId`, but not `author` or `monkey`). Words split at separators and
/// camelCase steps; non-ASCII letters count as separators.
bool sensitiveName(const std::string& name) {
    static constexpr std::array<std::string_view, 15> kParts = {
        "password", "passwd",  "passphrase", "secret",     "token",
        "apikey",   "session", "sessid",     "credential", "signature",
        "oauth",    "cookie",  "bearer",     "privatekey", "jwt"};
    static constexpr std::array<std::string_view, 7> kWords = {
        "auth", "authorization", "key", "pwd", "pin", "sid", "otp"};
    std::string squeezed;
    for (const char ch : lowerAscii(name)) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            squeezed += ch;
        }
    }
    if (std::ranges::any_of(kParts,
                            [&](std::string_view part) { return contains(squeezed, part); })) {
        return true;
    }
    const auto words = nameWords(name);
    return std::ranges::any_of(words, [&](const std::string& word) {
        return std::ranges::find(kWords, word) != kWords.end();
    });
}

/// Replaces with `""` every non-empty scalar below an object member whose name is sensitive
/// (`below` says an enclosing member already was); returns how many values it replaced.
std::size_t redactCredentials(Json& v, bool below) {
    std::size_t replaced = 0;
    if (v.is_object()) {
        for (auto& [key, value] : v.items()) {
            replaced += redactCredentials(value, below || sensitiveName(key));
        }
    } else if (v.is_array()) {
        for (Json& element : v) {
            replaced += redactCredentials(element, below);
        }
    } else if (below && !v.is_null() && v != "") {
        v = "";
        ++replaced;
    }
    return replaced;
}

/// Longest JSON key in @p v (the loader reads JSON as YAML flow, which refuses keys over 1,024).
constexpr std::size_t kMaxKeyBytes = 1000;
bool hasLongKey(const Json& v) {
    if (v.is_object()) {
        for (const auto& [key, value] : v.items()) {
            if (key.size() > kMaxKeyBytes || hasLongKey(value)) {
                return true;
            }
        }
    } else if (v.is_array()) {
        return std::ranges::any_of(v, [](const Json& e) { return hasLongKey(e); });
    }
    return false;
}

/// Nesting of brackets in JSON @p text, ignoring strings.
std::size_t bracketDepth(const std::string& text) {
    std::size_t depth = 0;
    std::size_t deepest = 0;
    bool inString = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (inString) {
            if (ch == '\\') {
                ++i;
            } else if (ch == '"') {
                inString = false;
            }
        } else if (ch == '"') {
            inString = true;
        } else if (ch == '[' || ch == '{') {
            deepest = std::max(deepest, ++depth);
        } else if ((ch == ']' || ch == '}') && depth > 0) {
            --depth;
        }
    }
    return deepest;
}

/// Parses @p text as JSON, or null with @p ok false.
Json parseExample(const std::string& text, bool& ok) {
    ok = false;
    if (text.find_first_not_of(" \t\r\n") == std::string::npos ||
        bracketDepth(text) > kMaxExampleDepth) {
        return {};
    }
    Json value = Json::parse(text, nullptr, false);
    if (value.is_discarded()) {
        return {};
    }
    ok = true;
    return value;
}

/// Media type of @p type without parameters, or @p fallback when it is not a plain token.
std::string mediaType(const std::string& type, std::string_view fallback) {
    std::string t = detail::trimBlanks(type.substr(0, type.find(';')));
    const bool plain =
        !t.empty() && t.find('/') != std::string::npos && std::ranges::none_of(t, [](char ch) {
            return static_cast<unsigned char>(ch) <= 0x20 ||
                   static_cast<unsigned char>(ch) == 0x7f || ch == '{' || ch == '}';
        });
    return plain ? lowerAscii(std::move(t)) : std::string(fallback);
}

/// Removes `user:password@` from the authority of @p origin; true when something was removed.
bool stripUserinfo(std::string& origin) {
    const auto scheme = origin.find("://");
    if (scheme == std::string::npos) {
        return false;
    }
    const auto at = origin.find('@', scheme + 3);
    if (at == std::string::npos || at > origin.find_first_of("/?#", scheme + 3)) {
        return false;
    }
    origin.erase(scheme + 3, at - scheme - 2);
    return true;
}

bool schemeChars(std::string_view s) {
    if (s.empty() || !((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z'))) {
        return false;
    }
    return std::ranges::all_of(s, [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
               ch == '+' || ch == '-' || ch == '.';
    });
}

struct Server {
    std::string url;
    std::string description;
};

struct SplitUrl {
    std::string serverVariable; ///< `{{name}}` prefix, else empty
    std::string origin;         ///< literal `scheme://host[:port]`, else empty
    std::string rest;           ///< path, query and fragment
};

SplitUrl splitUrl(const std::string& url) {
    SplitUrl out;
    if (url.starts_with("{{")) {
        const auto close = url.find("}}");
        if (close != std::string::npos) {
            const std::string name = detail::trimBlanks(url.substr(2, close - 2));
            const std::string after = url.substr(close + 2);
            if (!name.empty() && !contains(name, "{") && !contains(name, "}") &&
                !core::isFunctionName(name) &&
                (after.empty() || after[0] == '/' || after[0] == '?' || after[0] == '#')) {
                out.serverVariable = name;
                out.rest = after;
                return out;
            }
        }
    }
    const auto sep = url.find("://");
    if (sep != std::string::npos && schemeChars(std::string_view(url).substr(0, sep))) {
        const auto end = url.find_first_of("/?#", sep + 3);
        out.origin = url.substr(0, end);
        out.rest = end == std::string::npos ? std::string() : url.substr(end);
        return out;
    }
    out.rest = url;
    return out;
}

/// True when @p v is variable @p name with a stored value an exported URL may use: not secret,
/// not empty, and not of a credential-looking name.
bool urlVariable(const core::Variable& v, const std::string& name) {
    return v.name == name && !v.secret && !v.value.empty() && !sensitiveName(name);
}

/// Removes from the query of @p url every parameter with a credential-looking name; true when one
/// was removed.
bool dropSensitiveQuery(std::string& url) {
    const auto q = url.find('?');
    if (q == std::string::npos) {
        return false;
    }
    const auto hash = url.find('#', q);
    const std::string query = url.substr(q + 1, hash == std::string::npos ? hash : hash - q - 1);
    std::string kept;
    bool dropped = false;
    for (std::size_t pos = 0; pos <= query.size();) {
        const std::size_t amp = std::min(query.find('&', pos), query.size());
        const std::string pair = query.substr(pos, amp - pos);
        if (sensitiveName(pair.substr(0, pair.find('=')))) {
            dropped = true;
        } else if (!pair.empty()) {
            kept += (kept.empty() ? "" : "&") + pair;
        }
        pos = amp + 1;
    }
    if (dropped) {
        url = url.substr(0, q) + (kept.empty() ? "" : "?" + kept) +
              (hash == std::string::npos ? "" : url.substr(hash));
    }
    return dropped;
}

/// The scopes of @p scope (space-separated), without empty ones, repeats or `{{` placeholders.
std::vector<std::string> oauth2Scopes(const std::string& scope) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos < scope.size()) {
        const std::size_t begin = scope.find_first_not_of(" \t\r\n", pos);
        if (begin == std::string::npos) {
            break;
        }
        const std::size_t end = std::min(scope.find_first_of(" \t\r\n", begin), scope.size());
        std::string word = scope.substr(begin, end - begin);
        if (!contains(word, "{{") && !detail::hasControlChar(word) &&
            std::ranges::find(out, word) == out.end()) {
            out.push_back(std::move(word));
        }
        pos = end;
    }
    return out;
}

/// The security requirement naming scheme @p key for @p auth (an OAuth2 auth lists its scopes);
/// null when @p key is empty.
Json requirementFor(const core::Auth& auth, const std::string& key) {
    if (key.empty()) {
        return {};
    }
    Json scopes = Json::array();
    if (auth.kind == core::AuthKind::OAuth2) {
        for (auto& scope : oauth2Scopes(auth.oauth2.scope)) {
            scopes.push_back(std::move(scope));
        }
    }
    Json requirement = newObject();
    put(requirement, key, std::move(scopes));
    return requirement;
}

class Exporter {
  public:
    Exporter(const core::Collection& c, core::ItemPath folder, std::vector<Problem>& warnings)
        : c_(c), folderPath_(std::move(folder)), warnings_(warnings) {}

    Json build();

  private:
    void visit(const core::Folder& folder, const core::ItemPath& path, const std::string& tag,
               std::size_t depth);
    void exportRequest(const core::RequestItem& item, const core::ItemPath& path,
                       const std::string& tag);
    void addServerVariable(const std::string& name);
    void addServer(std::string url, std::string description);
    std::string schemeKey(const core::Auth& auth, const std::string& requestName);
    std::string oauth2Key(const core::OAuth2Settings& o, const std::string& requestName);
    std::optional<std::string> oauth2Url(const std::string& url, const std::string& what,
                                         const std::string& requestName);
    std::string variableValue(const std::string& name) const;
    std::string storedExample(const std::string& name) const;
    void addQuery(const std::string& rest, std::string_view name, Json& parameters,
                  std::set<std::string>& seen);
    void addHeaders(const core::RequestItem& item, Json& parameters);
    Json bodyOf(const core::RequestItem& item);
    Json formBody(const core::RequestItem& item, bool multipart);
    void noteFunctions(const std::string& text);
    void noteFunctions(const core::RequestItem& item);
    void warn(std::string where, std::string message) {
        warnings_.push_back({std::move(where), std::move(message)});
    }

    const core::Collection& c_;
    core::ItemPath folderPath_;
    std::vector<Problem>& warnings_;

    Json paths_ = newObject();
    std::unordered_map<std::string, std::size_t> pathIndex_;
    struct Shape {
        std::string key;
        std::vector<std::string> names;
    };
    std::map<std::string, Shape> shapes_;
    std::set<std::string> operations_;
    std::set<std::string> operationIds_;
    std::vector<Server> servers_;
    std::set<std::string> serverKeys_;
    std::set<std::string> serverVariables_;
    std::vector<std::string> tags_;
    bool warnedNested_ = false;
    std::vector<std::pair<std::string, Json>> schemes_;
    std::map<std::string, std::string> apiKeySchemes_;
    /// OAuth2 scheme names by grant and exported URLs.
    std::map<std::string, std::string> oauth2Schemes_;
    std::set<std::string> warnedOAuth2_;
    /// Function placeholders of the exported requests as shown in the warning, each once, in
    /// order of appearance (`functionSet_` holds the same, for lookup).
    std::vector<std::string> functions_;
    std::set<std::string> functionSet_;
    Json rootRequirement_;
};

void Exporter::noteFunctions(const std::string& text) {
    for (const core::Placeholder& placeholder : core::findPlaceholders(text)) {
        if (core::isFunctionName(placeholder.name)) {
            std::string shown = "{{" + core::shownFunctionText(placeholder.name) + "}}";
            if (functionSet_.insert(shown).second) {
                functions_.push_back(std::move(shown));
            }
        }
    }
}

void Exporter::noteFunctions(const core::RequestItem& item) {
    const core::Request& req = item.request;
    noteFunctions(req.url);
    for (const core::Header& h : req.headers) {
        if (h.enabled) {
            noteFunctions(h.name);
            noteFunctions(h.value);
        }
    }
    const core::BodyKind kind = req.body.kind;
    if (kind == core::BodyKind::Json || kind == core::BodyKind::Raw) {
        noteFunctions(req.body.text);
    }
    const bool form = kind == core::BodyKind::Form || kind == core::BodyKind::Multipart;
    for (const core::FormField& field : req.body.fields) {
        if (form && field.enabled) {
            noteFunctions(field.name);
            if (!field.isFile) {
                noteFunctions(field.value);
            }
        }
    }
}

void Exporter::addServer(std::string url, std::string description) {
    if (stripUserinfo(url)) {
        warn("", "Server URL had credentials; they were left out");
    }
    if (url.empty() || contains(url, "{") || contains(url, "}") || detail::hasControlChar(url)) {
        warn("", "Server URL \"" + url + "\" is not usable; skipped");
        return;
    }
    if (serverKeys_.insert(url + "\n" + description).second) {
        servers_.push_back({std::move(url), std::move(description)});
    }
}

void Exporter::addServerVariable(const std::string& name) {
    if (!serverVariables_.insert(name).second) {
        return;
    }
    bool any = false;
    for (const auto& env : c_.environments) {
        for (const auto& v : env.variables) {
            if (urlVariable(v, name)) {
                addServer(v.value, env.name);
                any = true;
            }
        }
    }
    if (!any) {
        for (const auto& v : c_.variables) {
            if (urlVariable(v, name)) {
                addServer(v.value, "");
                any = true;
            }
        }
    }
    if (!any) {
        warn("", "Variable \"" + name + "\" has no stored value; no server added for it");
    }
}

std::string Exporter::storedExample(const std::string& name) const {
    for (const auto& v : c_.variables) {
        if (v.name == name) {
            if (v.secret || contains(v.value, "{{") || detail::hasControlChar(v.value) ||
                sensitiveName(name)) {
                return {};
            }
            return v.value;
        }
    }
    return {};
}

std::string Exporter::schemeKey(const core::Auth& auth, const std::string& requestName) {
    const auto find = [&](const std::string& key) {
        return std::ranges::any_of(schemes_, [&](const auto& s) { return s.first == key; });
    };
    switch (auth.kind) {
    case core::AuthKind::Bearer:
        if (!find("bearerAuth")) {
            Json s = newObject();
            put(s, "type", "http");
            put(s, "scheme", "bearer");
            schemes_.emplace_back("bearerAuth", std::move(s));
        }
        return "bearerAuth";
    case core::AuthKind::Basic:
        if (!find("basicAuth")) {
            Json s = newObject();
            put(s, "type", "http");
            put(s, "scheme", "basic");
            schemes_.emplace_back("basicAuth", std::move(s));
        }
        return "basicAuth";
    case core::AuthKind::ApiKey: {
        const std::string in = auth.in == core::ApiKeyIn::Query ? "query" : "header";
        if (auth.keyName.empty() || contains(auth.keyName, "{{") ||
            detail::hasControlChar(auth.keyName) ||
            (in == "header" && !detail::isHeaderToken(auth.keyName))) {
            warn(requestName, "API key name \"" + auth.keyName + "\" is not usable; no security");
            return {};
        }
        const std::string id = in + "\n" + auth.keyName;
        auto it = apiKeySchemes_.find(id);
        if (it == apiKeySchemes_.end()) {
            const std::size_t n = apiKeySchemes_.size() + 1;
            it =
                apiKeySchemes_.emplace(id, n == 1 ? "apiKeyAuth" : "apiKeyAuth" + std::to_string(n))
                    .first;
            Json s = newObject();
            put(s, "type", "apiKey");
            put(s, "in", in);
            put(s, "name", auth.keyName);
            schemes_.emplace_back(it->second, std::move(s));
        }
        return it->second;
    }
    case core::AuthKind::OAuth2:
        return oauth2Key(auth.oauth2, requestName);
    case core::AuthKind::Inherit:
    case core::AuthKind::None:
        break;
    }
    return {};
}

std::string Exporter::variableValue(const std::string& name) const {
    for (const auto& env : c_.environments) {
        for (const auto& v : env.variables) {
            if (urlVariable(v, name)) {
                return v.value;
            }
        }
    }
    for (const auto& v : c_.variables) {
        if (urlVariable(v, name)) {
            return v.value;
        }
    }
    return {};
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the URL, its field name, then where
std::optional<std::string> Exporter::oauth2Url(const std::string& url, const std::string& what,
                                               const std::string& requestName) {
    const auto warnOnce = [&](std::string message) {
        if (warnedOAuth2_.insert(message).second) {
            warn(requestName, std::move(message));
        }
    };
    std::string shown = url;
    stripUserinfo(shown);
    dropSensitiveQuery(shown);
    std::string out = url;
    if (const SplitUrl split = splitUrl(url); !split.serverVariable.empty()) {
        const std::string value = variableValue(split.serverVariable);
        out = value.empty() ? url : value + split.rest;
    }
    if (stripUserinfo(out)) {
        warnOnce("OAuth2 " + what + " had credentials; they were left out");
    }
    if (dropSensitiveQuery(out)) {
        warnOnce("OAuth2 " + what +
                 ": values of credential-looking query parameters were left out");
    }
    if (out.empty() || contains(out, "{") || contains(out, "}") || detail::hasControlChar(out)) {
        warnOnce("OAuth2 " + what + " \"" + shown + "\" is not usable; no security");
        return std::nullopt;
    }
    return out;
}

std::string Exporter::oauth2Key(const core::OAuth2Settings& o, const std::string& requestName) {
    const bool code = o.grant == core::OAuth2Grant::AuthorizationCode;
    const auto tokenUrl = oauth2Url(o.tokenUrl, "Token URL", requestName);
    std::optional<std::string> authUrl;
    if (code) {
        authUrl = oauth2Url(o.authUrl, "Auth URL", requestName);
    }
    if (!tokenUrl || (code && !authUrl)) {
        return {};
    }
    const std::string id =
        std::string(code ? "code" : "cc") + "\n" + *tokenUrl + "\n" + authUrl.value_or("");
    auto it = oauth2Schemes_.find(id);
    if (it == oauth2Schemes_.end()) {
        const std::size_t n = oauth2Schemes_.size() + 1;
        it = oauth2Schemes_.emplace(id, n == 1 ? "oauth2Auth" : "oauth2Auth" + std::to_string(n))
                 .first;
        Json flow = newObject();
        if (code) {
            put(flow, "authorizationUrl", *authUrl);
        }
        put(flow, "tokenUrl", *tokenUrl);
        put(flow, "scopes", newObject());
        Json flows = newObject();
        put(flows, code ? "authorizationCode" : "clientCredentials", std::move(flow));
        Json s = newObject();
        put(s, "type", "oauth2");
        put(s, "flows", std::move(flows));
        schemes_.emplace_back(it->second, std::move(s));
    }
    const auto scheme = std::ranges::find_if(
        schemes_, [&](const auto& entry) { return entry.first == it->second; });
    Json& scopes = (*scheme->second["flows"].begin())["scopes"];
    for (const auto& scope : oauth2Scopes(o.scope)) {
        if (!scopes.contains(scope)) {
            put(scopes, scope, "");
        }
    }
    return it->second;
}

void Exporter::addQuery(const std::string& rest, std::string_view name, Json& parameters,
                        std::set<std::string>& seen) {
    for (const auto& q : core::splitQuery(rest)) {
        if (q.name.empty()) {
            continue;
        }
        if (contains(q.name, "{{") || detail::hasControlChar(q.name)) {
            warn(std::string(name), "Query parameter \"" + q.name +
                                        "\" has a placeholder or line break in its "
                                        "name; skipped");
            continue;
        }
        if (!seen.insert("query\n" + q.name).second) {
            continue;
        }
        Json p = newObject();
        put(p, "name", q.name);
        put(p, "in", "query");
        Json schema = newObject();
        put(schema, "type", "string");
        put(p, "schema", std::move(schema));
        if (!q.value.empty() && !contains(q.value, "{{") && !detail::hasControlChar(q.value) &&
            !sensitiveName(q.name)) {
            put(p, "example", q.value);
        }
        parameters.push_back(std::move(p));
    }
}

void Exporter::addHeaders(const core::RequestItem& item, Json& parameters) {
    std::set<std::string> seen;
    for (const auto& h : item.request.headers) {
        if (!h.enabled || h.name.empty()) {
            continue;
        }
        const std::string lower = lowerAscii(h.name);
        if (lower == "authorization" || lower == "content-type" || lower == "accept" ||
            lower == "cookie") {
            continue;
        }
        if (detail::hasControlChar(h.name) || detail::hasControlChar(h.value) ||
            !detail::isHeaderToken(h.name)) {
            warn(item.name, "Header \"" +
                                std::string(detail::hasControlChar(h.name) ? "(name)" : h.name) +
                                "\" has a line break or an invalid name; skipped");
            continue;
        }
        if (!seen.insert(lower).second) {
            continue;
        }
        Json p = newObject();
        put(p, "name", h.name);
        put(p, "in", "header");
        Json schema = newObject();
        put(schema, "type", "string");
        put(p, "schema", std::move(schema));
        if (!h.value.empty() && !contains(h.value, "{{") && !sensitiveName(h.name)) {
            put(p, "example", h.value);
        }
        parameters.push_back(std::move(p));
    }
}

Json Exporter::formBody(const core::RequestItem& item, bool multipart) {
    Json properties = newObject();
    Json example = newObject();
    std::set<std::string> seen;
    for (const auto& f : item.request.body.fields) {
        if (!f.enabled || f.name.empty() || !seen.insert(f.name).second) {
            continue;
        }
        if (f.name.size() > kMaxKeyBytes) {
            warn(item.name,
                 "A field name of \"" + item.name + "\" is longer than 1,000 characters; skipped");
            continue;
        }
        Json prop = newObject();
        put(prop, "type", "string");
        const bool file = multipart && f.isFile;
        if (file) {
            put(prop, "format", "binary");
        } else if (!sensitiveName(f.name) && !detail::hasControlChar(f.name)) {
            put(example, f.name, f.value);
        }
        put(properties, f.name, std::move(prop));
    }
    Json schema = newObject();
    put(schema, "type", "object");
    put(schema, "properties", std::move(properties));
    Json media = newObject();
    put(media, "schema", std::move(schema));
    if (!example.empty()) {
        put(media, "example", std::move(example));
    }
    Json content = newObject();
    put(content, multipart ? "multipart/form-data" : "application/x-www-form-urlencoded",
        std::move(media));
    Json body = newObject();
    put(body, "content", std::move(content));
    return body;
}

Json Exporter::bodyOf(const core::RequestItem& item) {
    const core::Body& b = item.request.body;
    std::string type;
    Json media = newObject();
    switch (b.kind) {
    case core::BodyKind::None:
        return {};
    case core::BodyKind::Json: {
        type = mediaType(b.contentType, "application/json");
        bool ok = false;
        Json parsed = parseExample(b.text, ok);
        if (ok) {
            if (redactCredentials(parsed, false) > 0) {
                warn(item.name, "Body of \"" + item.name +
                                    "\": values of credential-looking fields were left out");
            }
            if (hasLongKey(parsed)) {
                warn(item.name, "Body of \"" + item.name +
                                    "\" has a key longer than 1,000 characters; exported as text");
                put(media, "example", parsed.dump());
            } else {
                put(media, "example", std::move(parsed));
            }
        } else if (b.text.find_first_not_of(" \t\r\n") != std::string::npos) {
            warn(item.name, "Body of \"" + item.name + "\" is not valid JSON; exported as text");
            put(media, "example", b.text);
        }
        break;
    }
    case core::BodyKind::Raw:
        type = mediaType(b.contentType, "text/plain");
        if (!b.text.empty()) {
            put(media, "example", b.text);
        }
        break;
    case core::BodyKind::Form:
        return formBody(item, false);
    case core::BodyKind::Multipart:
        return formBody(item, true);
    case core::BodyKind::File: {
        type = "application/octet-stream";
        Json schema = newObject();
        put(schema, "type", "string");
        put(schema, "format", "binary");
        put(media, "schema", std::move(schema));
        break;
    }
    }
    Json content = newObject();
    put(content, type, std::move(media));
    Json body = newObject();
    put(body, "content", std::move(content));
    return body;
}

void Exporter::exportRequest(const core::RequestItem& item, const core::ItemPath& path,
                             const std::string& tag) {
    const core::Request& req = item.request;
    const std::string method = lowerAscii(req.method);
    if (std::ranges::none_of(kMethods, [&](const char* m) { return method == m; })) {
        warn(item.name, "Method \"" + req.method + "\" of \"" + item.name +
                            "\" is not an OpenAPI method; skipped");
        return;
    }
    SplitUrl url = splitUrl(req.url);
    if (!url.origin.empty()) {
        if (contains(url.origin, "{{")) {
            warn(item.name, "The host of \"" + item.name +
                                "\" contains a variable; exported without a server");
        } else {
            if (stripUserinfo(url.origin)) {
                warn(item.name,
                     "The URL of \"" + item.name + "\" has credentials; they were left out");
            }
            addServer(url.origin, "");
        }
    } else if (!url.serverVariable.empty()) {
        addServerVariable(url.serverVariable);
    }

    // Path template.
    const std::string pathPart = url.rest.substr(0, url.rest.find_first_of("?#"));
    std::string pathKey;
    std::string shape;
    std::vector<std::string> names;
    for (std::size_t i = 0; i < pathPart.size(); ++i) {
        const char ch = pathPart[i];
        if (ch == '{' && i + 1 < pathPart.size() && pathPart[i + 1] == '{') {
            const auto close = pathPart.find("}}", i + 2);
            const std::string name =
                close == std::string::npos
                    ? std::string()
                    : detail::trimBlanks(pathPart.substr(i + 2, close - i - 2));
            if (!name.empty() && !contains(name, "{") && !contains(name, "}") &&
                !contains(name, "/") && !detail::hasControlChar(name) &&
                !core::isFunctionName(name)) {
                pathKey += "{" + name + "}";
                shape += "{}";
                names.push_back(name);
                i = close + 1;
                continue;
            }
        }
        const std::string literal = ch == '{'   ? "%7B"
                                    : ch == '}' ? "%7D"
                                    : (static_cast<unsigned char>(ch) < 0x20 || ch == 0x7f)
                                        ? "_"
                                        : std::string(1, ch);
        pathKey += literal;
        shape += literal;
    }
    if (pathKey.empty() || pathKey[0] != '/') {
        pathKey.insert(0, "/");
        shape.insert(0, "/");
    }
    if (pathKey.size() > kMaxKeyBytes) {
        warn(item.name,
             "The path of \"" + item.name + "\" is longer than 1,000 characters; skipped");
        return;
    }
    // Paths that differ only in parameter names are the same path (OpenAPI 3.1 section 4.8.8).
    std::vector<std::string> finalNames = names;
    if (const auto known = shapes_.find(shape); known != shapes_.end()) {
        if (known->second.names != names) {
            warn(item.name, "Path " + pathKey + " of \"" + item.name + "\" is exported as " +
                                known->second.key + " (same path, other parameter names)");
        }
        pathKey = known->second.key;
        finalNames = known->second.names;
    } else {
        shapes_.emplace(shape, Shape{.key = pathKey, .names = names});
    }
    {
        std::set<std::string> repeated;
        for (const auto& n : finalNames) {
            if (!repeated.insert(n).second) {
                std::string message = "Path " + pathKey;
                message += " repeats the parameter \"" + n + "\"";
                warn(item.name, std::move(message));
                break;
            }
        }
    }
    if (!operations_.insert(pathKey + "\n" + method).second) {
        warn(item.name,
             "Request \"" + item.name + "\" repeats " + req.method + " " + pathKey + "; skipped");
        return;
    }
    noteFunctions(item);

    Json op = newObject();
    if (!tag.empty()) {
        Json t = Json::array();
        t.push_back(tag);
        put(op, "tags", std::move(t));
        if (std::ranges::find(tags_, tag) == tags_.end()) {
            tags_.push_back(tag);
        }
    }
    if (!item.name.empty()) {
        put(op, "summary", item.name);
    }
    std::string id;
    for (const auto& slug : path) {
        id += (id.empty() ? "" : "_") + slug;
    }
    for (int n = 2; !operationIds_.insert(id).second; ++n) {
        id += "_" + std::to_string(n);
    }
    put(op, "operationId", id);

    Json parameters = Json::array();
    std::set<std::string> doneParams;
    for (std::size_t n = 0; n < names.size(); ++n) {
        const std::string& name = finalNames[n];
        if (!doneParams.insert(name).second) {
            continue;
        }
        Json p = newObject();
        put(p, "name", name);
        put(p, "in", "path");
        put(p, "required", true);
        Json schema = newObject();
        put(schema, "type", "string");
        put(p, "schema", std::move(schema));
        if (const std::string example = storedExample(names[n]); !example.empty()) {
            put(p, "example", example);
        }
        parameters.push_back(std::move(p));
    }
    std::set<std::string> seen;
    addQuery(url.rest, item.name, parameters, seen);
    addHeaders(item, parameters);
    if (!parameters.empty()) {
        put(op, "parameters", std::move(parameters));
    }
    if (Json body = bodyOf(item); !body.is_null()) {
        put(op, "requestBody", std::move(body));
    }

    const core::Auth auth = core::effectiveAuth(c_, path);
    Json requirement = requirementFor(auth, schemeKey(auth, item.name));
    if (requirement != rootRequirement_) {
        Json security = Json::array();
        if (!requirement.is_null()) {
            security.push_back(std::move(requirement));
        }
        put(op, "security", std::move(security));
    }
    Json def = newObject();
    put(def, "description", "Response");
    Json responses = newObject();
    put(responses, "default", std::move(def));
    put(op, "responses", std::move(responses));

    auto& paths = paths_.get_ref<Json::object_t&>();
    auto it = pathIndex_.find(pathKey);
    if (it == pathIndex_.end()) {
        it = pathIndex_.emplace(pathKey, paths.size()).first;
        paths.emplace_back(pathKey, newObject());
    }
    put((paths.begin() + static_cast<std::ptrdiff_t>(it->second))->second, method, std::move(op));
}

void Exporter::visit(const core::Folder& folder, const core::ItemPath& path, const std::string& tag,
                     std::size_t depth) {
    for (const auto& slug : core::displayOrder(folder)) {
        core::ItemPath childPath = path;
        childPath.push_back(slug);
        const auto sub = std::ranges::find_if(
            folder.folders, [&](const core::Folder& f) { return f.slug == slug; });
        if (sub != folder.folders.end()) {
            visit(*sub, childPath, depth == 0 ? (sub->name.empty() ? sub->slug : sub->name) : tag,
                  depth + 1);
            continue;
        }
        const auto req = std::ranges::find_if(
            folder.requests, [&](const core::RequestItem& r) { return r.slug == slug; });
        if (req != folder.requests.end()) {
            if (depth >= 2 && !warnedNested_) {
                warnedNested_ = true;
                warn("", "Nested folders are exported as their top-level folder's tag");
            }
            exportRequest(*req, childPath, tag);
        }
    }
}

Json Exporter::build() {
    const core::Folder* root = core::findFolder(c_, folderPath_);
    Json doc = newObject();
    put(doc, "openapi", "3.1.0");
    std::string title = c_.name;
    if (!folderPath_.empty() && root != nullptr && !root->name.empty()) {
        title = root->name;
    }
    if (title.empty()) {
        title = "API";
    }
    Json info = newObject();
    put(info, "title", title);
    put(info, "version", "1.0.0");
    put(doc, "info", std::move(info));

    // effectiveAuth reads the folders above a request path: a dummy child stands for the folder.
    core::ItemPath probe = folderPath_;
    probe.emplace_back();
    const core::Auth rootAuth = core::effectiveAuth(c_, probe);
    rootRequirement_ = requirementFor(rootAuth, schemeKey(rootAuth, ""));

    if (root != nullptr) {
        visit(*root, folderPath_, "", 0);
    } else {
        warn("", "The folder to export does not exist");
    }
    if (!functions_.empty()) {
        std::string list;
        const std::size_t listed = std::min(functions_.size(), kMaxListedFunctions);
        for (std::size_t i = 0; i < listed; ++i) {
            list += (list.empty() ? "" : ", ") + functions_[i];
        }
        if (functions_.size() > listed) {
            list += " and " + std::to_string(functions_.size() - listed) + " more";
        }
        warn("", "Function placeholders are exported as plain text: " + list);
    }

    if (!servers_.empty()) {
        Json servers = Json::array();
        for (const auto& s : servers_) {
            Json o = newObject();
            put(o, "url", s.url);
            if (!s.description.empty()) {
                put(o, "description", s.description);
            }
            servers.push_back(std::move(o));
        }
        put(doc, "servers", std::move(servers));
    }
    if (!tags_.empty()) {
        Json tags = Json::array();
        for (const auto& t : tags_) {
            Json o = newObject();
            put(o, "name", t);
            tags.push_back(std::move(o));
        }
        put(doc, "tags", std::move(tags));
    }
    if (!rootRequirement_.is_null()) {
        Json security = Json::array();
        security.push_back(rootRequirement_);
        put(doc, "security", std::move(security));
    }
    put(doc, "paths", std::move(paths_));
    if (!schemes_.empty()) {
        Json schemes = newObject();
        for (auto& [name, node] : schemes_) {
            put(schemes, name, std::move(node));
        }
        Json components = newObject();
        put(components, "securitySchemes", std::move(schemes));
        put(doc, "components", std::move(components));
    }
    return doc;
}

/// A string that YAML reads back as itself when written plain.
bool plainSafe(const std::string& s) {
    if (s.empty() || !((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z'))) {
        return false;
    }
    const bool chars = std::ranges::all_of(s, [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
               ch == '_' || ch == '-' || ch == '.' || ch == ' ';
    });
    if (!chars || s.back() == ' ') {
        return false;
    }
    const std::string l = lowerAscii(s);
    return l != "true" && l != "false" && l != "null" && l != "yes" && l != "no" && l != "on" &&
           l != "off" && l != "y" && l != "n" && !l.starts_with("inf") && l != "nan";
}

/// @p s with invalid UTF-8 replaced (the emitters need valid text).
std::string validUtf8(const std::string& s) {
    if (std::ranges::none_of(s, [](char ch) { return static_cast<unsigned char>(ch) >= 0x80; })) {
        return s;
    }
    return Json::parse(Json(s).dump(-1, ' ', false, Json::error_handler_t::replace))
        .get<std::string>();
}

void emitString(YAML::Emitter& out, const std::string& raw) {
    const std::string s = validUtf8(raw);
    if (plainSafe(s)) {
        out << s;
    } else {
        out << YAML::DoubleQuoted << s;
    }
}

void emitYaml(YAML::Emitter& out, const Json& v) {
    switch (v.type()) {
    case Json::value_t::object:
        out << YAML::BeginMap;
        for (const auto& [key, value] : v.items()) {
            out << YAML::Key;
            emitString(out, key);
            out << YAML::Value;
            emitYaml(out, value);
        }
        out << YAML::EndMap;
        break;
    case Json::value_t::array:
        out << YAML::BeginSeq;
        for (const auto& value : v) {
            emitYaml(out, value);
        }
        out << YAML::EndSeq;
        break;
    case Json::value_t::string:
        emitString(out, v.get_ref<const std::string&>());
        break;
    case Json::value_t::boolean:
        out << YAML::TrueFalseBool << v.get<bool>();
        break;
    case Json::value_t::null:
        out << YAML::Null;
        break;
    default:
        out << v.dump();
        break;
    }
}

} // namespace

ExportResult exportSpec(const core::Collection& c, const core::ItemPath& folder, Format format) {
    ExportResult result;
    Exporter exporter(c, folder, result.warnings);
    const Json doc = exporter.build();
    if (format == Format::Json) {
        result.text = doc.dump(2, ' ', false, Json::error_handler_t::replace) + "\n";
        return result;
    }
    YAML::Emitter out;
    out.SetIndent(2);
    emitYaml(out, doc);
    if (!out.good()) {
        result.warnings.push_back({"", "The YAML emitter failed: " + out.GetLastError()});
    }
    result.text = std::string(out.c_str()) + "\n";
    return result;
}

} // namespace mr::openapi
