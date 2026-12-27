#include "format_internal.h"
#include "mr/core/model.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mr::storage::detail {
namespace {

using core::AuthKind;
using core::ProxyMode;

const char* authKindName(AuthKind kind) {
    switch (kind) {
    case AuthKind::Inherit:
        return "inherit";
    case AuthKind::None:
        return "none";
    case AuthKind::Basic:
        return "basic";
    case AuthKind::Bearer:
        return "bearer";
    case AuthKind::ApiKey:
        return "apikey";
    case AuthKind::OAuth2:
        return "oauth2";
    }
    return "none";
}

const char* proxyName(ProxyMode mode) {
    switch (mode) {
    case ProxyMode::System:
        return "system";
    case ProxyMode::None:
        return "none";
    case ProxyMode::Manual:
        return "manual";
    }
    return "system";
}

void emitIfSet(std::string& out, int indent, const char* key, const std::string& text) {
    if (!text.empty()) {
        emitKey(out, indent, key, text);
    }
}

void emitScalar(std::string& out, const char* key, const std::string& text) {
    out += "  ";
    out += key;
    out += ": ";
    out += text;
    out += '\n';
}

/// Reads the OAuth 2.0 keys of the `auth:` map `n` into `o`; an unknown `grant` or `clientAuth`
/// refuses the file, like an unknown `kind`.
void readOAuth2(const YAML::Node& n, core::OAuth2Settings& o) {
    const auto grant = grantFromName(readText(n, "grant", "client_credentials", "auth."));
    if (grant) {
        o.grant = *grant;
    } else {
        throw FormatError(
            problem("auth.grant", "expected client_credentials or authorization_code", n["grant"]));
    }
    o.authUrl = readText(n, "authUrl", "", "auth.");
    o.tokenUrl = readText(n, "tokenUrl", "", "auth.");
    o.clientId = readText(n, "clientId", "", "auth.");
    o.clientSecret = readText(n, "clientSecret", "", "auth.");
    o.scope = readText(n, "scope", "", "auth.");
    o.callbackUrl = readText(n, "callbackUrl", "", "auth.");
    const std::string clientAuth = readText(n, "clientAuth", "basic", "auth.");
    if (clientAuth == "basic") {
        o.clientAuth = core::OAuth2ClientAuth::Basic;
    } else if (clientAuth == "body") {
        o.clientAuth = core::OAuth2ClientAuth::Body;
    } else {
        throw FormatError(problem("auth.clientAuth", "expected basic or body", n["clientAuth"]));
    }
}

} // namespace

const char* grantName(core::OAuth2Grant grant) {
    return grant == core::OAuth2Grant::AuthorizationCode ? "authorization_code"
                                                         : "client_credentials";
}

std::optional<core::OAuth2Grant> grantFromName(std::string_view name) {
    if (name == "client_credentials") {
        return core::OAuth2Grant::ClientCredentials;
    }
    if (name == "authorization_code") {
        return core::OAuth2Grant::AuthorizationCode;
    }
    return std::nullopt;
}

std::string yamlPath(const std::string& path) {
    std::string out = path;
    std::ranges::replace(out, '\\', '/');
    return out;
}

std::optional<bool> readBool(const YAML::Node& map, const char* key, const std::string& parent) {
    const YAML::Node n = map[key];
    if (!n.IsDefined() || n.IsNull()) {
        return std::nullopt;
    }
    bool value = true;
    if (!n.IsScalar() || !YAML::convert<bool>::decode(n, value)) {
        throw FormatError(problem(parent + key, "expected true or false", n));
    }
    return value;
}

void emitAuth(std::string& out, const core::Auth& auth, AuthKind defaultKind) {
    if (auth.kind == defaultKind) {
        return;
    }
    out += "auth:\n";
    emitKey(out, 2, "kind", authKindName(auth.kind));
    switch (auth.kind) {
    case AuthKind::Basic:
        emitIfSet(out, 2, "username", auth.username);
        emitIfSet(out, 2, "password", auth.password);
        break;
    case AuthKind::Bearer:
        emitIfSet(out, 2, "token", auth.token);
        break;
    case AuthKind::ApiKey:
        emitIfSet(out, 2, "key", auth.keyName);
        emitIfSet(out, 2, "value", auth.keyValue);
        emitScalar(out, "in", auth.in == core::ApiKeyIn::Query ? "query" : "header");
        break;
    case AuthKind::OAuth2: {
        const core::OAuth2Settings& o = auth.oauth2;
        if (o.grant == core::OAuth2Grant::AuthorizationCode) {
            emitScalar(out, "grant", grantName(o.grant));
        }
        emitIfSet(out, 2, "authUrl", o.authUrl);
        emitIfSet(out, 2, "tokenUrl", o.tokenUrl);
        emitIfSet(out, 2, "clientId", o.clientId);
        emitIfSet(out, 2, "clientSecret", o.clientSecret);
        emitIfSet(out, 2, "scope", o.scope);
        emitIfSet(out, 2, "callbackUrl", o.callbackUrl);
        if (o.clientAuth == core::OAuth2ClientAuth::Body) {
            emitScalar(out, "clientAuth", "body");
        }
        break;
    }
    case AuthKind::Inherit:
    case AuthKind::None:
        break;
    }
}

core::Auth readAuth(const YAML::Node& map, AuthKind defaultKind) {
    core::Auth auth;
    auth.kind = defaultKind;
    const YAML::Node n = readContainer(map, "auth", YAML::NodeType::Map);
    if (!n.IsDefined()) {
        return auth;
    }
    const std::string kind = readText(n, "kind", authKindName(defaultKind), "auth.");
    if (kind == "inherit") {
        auth.kind = AuthKind::Inherit;
    } else if (kind == "none") {
        auth.kind = AuthKind::None;
    } else if (kind == "basic") {
        auth.kind = AuthKind::Basic;
    } else if (kind == "bearer") {
        auth.kind = AuthKind::Bearer;
    } else if (kind == "apikey") {
        auth.kind = AuthKind::ApiKey;
    } else if (kind == "oauth2") {
        auth.kind = AuthKind::OAuth2;
    } else {
        throw FormatError(problem(
            "auth.kind", "expected inherit, none, basic, bearer, apikey or oauth2", n["kind"]));
    }
    auth.username = readText(n, "username", "", "auth.");
    auth.password = readText(n, "password", "", "auth.");
    auth.token = readText(n, "token", "", "auth.");
    auth.keyName = readText(n, "key", "", "auth.");
    auth.keyValue = readText(n, "value", "", "auth.");
    // `in` means something only for an API key; a stray one on other kinds is ignored.
    if (auth.kind == AuthKind::ApiKey) {
        const std::string in = readText(n, "in", "header", "auth.");
        if (in == "header") {
            auth.in = core::ApiKeyIn::Header;
        } else if (in == "query") {
            auth.in = core::ApiKeyIn::Query;
        } else {
            throw FormatError(problem("auth.in", "expected header or query", n["in"]));
        }
    }
    // Likewise the OAuth 2.0 keys, validated only where they mean something.
    if (auth.kind == AuthKind::OAuth2) {
        readOAuth2(n, auth.oauth2);
    }
    return auth;
}

void emitOptions(std::string& out, const char* key, const core::Options& o) {
    if (o == core::Options{}) {
        return;
    }
    out += key;
    out += ":\n";
    const auto flag = [](bool value) { return std::string(value ? "true" : "false"); };
    if (o.followRedirects) {
        emitScalar(out, "followRedirects", flag(*o.followRedirects));
    }
    if (o.timeoutMs) {
        emitScalar(out, "timeoutMs", std::to_string(*o.timeoutMs));
    }
    if (o.verifyTls) {
        emitScalar(out, "verifyTls", flag(*o.verifyTls));
    }
    if (o.clientCert) {
        emitKey(out, 2, "clientCert", yamlPath(*o.clientCert));
    }
    if (o.clientKey) {
        emitKey(out, 2, "clientKey", yamlPath(*o.clientKey));
    }
    if (o.clientKeyPassphrase) {
        emitKey(out, 2, "clientKeyPassphrase", *o.clientKeyPassphrase);
    }
    if (o.proxy) {
        emitScalar(out, "proxy", proxyName(*o.proxy));
    }
    if (o.proxyUrl) {
        emitKey(out, 2, "proxyUrl", *o.proxyUrl);
    }
}

core::Options readOptions(const YAML::Node& map, const char* key) {
    core::Options o;
    const YAML::Node n = readContainer(map, key, YAML::NodeType::Map);
    if (!n.IsDefined()) {
        return o;
    }
    const std::string where = std::string(key) + ".";
    o.followRedirects = readBool(n, "followRedirects", where);
    o.verifyTls = readBool(n, "verifyTls", where);
    const YAML::Node timeout = n["timeoutMs"];
    if (timeout.IsDefined() && !timeout.IsNull()) {
        int value = 0;
        const std::string text = timeout.IsScalar() ? timeout.Scalar() : "";
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (text.empty() || ec != std::errc{} || end != text.data() + text.size() || value < 0) {
            throw FormatError(
                problem(where + "timeoutMs", "expected a whole number of milliseconds", timeout));
        }
        o.timeoutMs = value;
    }
    for (const auto& [name, target] :
         {std::pair{"clientCert", &o.clientCert}, std::pair{"clientKey", &o.clientKey},
          std::pair{"clientKeyPassphrase", &o.clientKeyPassphrase},
          std::pair{"proxyUrl", &o.proxyUrl}}) {
        if (const YAML::Node v = n[name]; v.IsDefined() && !v.IsNull()) {
            *target = readText(n, name, "", where);
        }
    }
    if (const YAML::Node v = n["proxy"]; v.IsDefined() && !v.IsNull()) {
        const std::string mode = readText(n, "proxy", "", where);
        if (mode == "system") {
            o.proxy = ProxyMode::System;
        } else if (mode == "none") {
            o.proxy = ProxyMode::None;
        } else if (mode == "manual") {
            o.proxy = ProxyMode::Manual;
        } else {
            throw FormatError(problem(where + "proxy", "expected system, none or manual", v));
        }
    }
    return o;
}

void emitFormFields(std::string& out, const std::vector<core::FormField>& fields) {
    if (fields.empty()) {
        return;
    }
    out += "  fields:\n";
    for (const auto& f : fields) {
        out += "    - ";
        std::string entry;
        emitKey(entry, 6, "name", f.name);
        entry.erase(0, 6); // the "    - " prefix already occupies the key column
        if (f.isFile) {
            emitKey(entry, 6, "file", yamlPath(f.value));
        } else {
            emitKey(entry, 6, "value", f.value);
        }
        out += entry;
        out += f.enabled ? "      enabled: true\n" : "      enabled: false\n";
        if (!f.contentType.empty()) {
            emitKey(out, 6, "contentType", f.contentType);
        }
    }
}

std::vector<core::FormField> readFormFields(const YAML::Node& body) {
    std::vector<core::FormField> fields;
    const YAML::Node seq = readContainer(body, "fields", YAML::NodeType::Sequence);
    if (!seq.IsDefined()) {
        return fields;
    }
    for (std::size_t i = 0; i < seq.size(); ++i) {
        const std::string where = "body.fields[" + std::to_string(i) + "]";
        const YAML::Node n = seq[i];
        if (!n.IsMap()) {
            throw FormatError(problem(where, "expected a map", n));
        }
        core::FormField f;
        f.name = readText(n, "name", "", where + ".");
        const YAML::Node file = n["file"];
        if (file.IsDefined() && !file.IsNull()) {
            f.isFile = true;
            f.value = readText(n, "file", "", where + ".");
        } else {
            f.value = readText(n, "value", "", where + ".");
        }
        f.enabled = readBool(n, "enabled", where + ".").value_or(true);
        f.contentType = readText(n, "contentType", "", where + ".");
        fields.push_back(std::move(f));
    }
    return fields;
}

} // namespace mr::storage::detail
