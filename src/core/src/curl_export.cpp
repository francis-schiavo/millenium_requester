#include "mr/core/model.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <mr/core/curl_export.h>
#include <mr/core/url.h>
#include <string>
#include <string_view>
#include <vector>

namespace mr::core {

namespace {

std::string quote(std::string_view text) {
    std::string out = "'";
    for (const char c : text) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out += c;
        }
    }
    out += '\'';
    return out;
}

bool iequals(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) ==
               std::tolower(static_cast<unsigned char>(y));
    });
}

bool hasContentType(const Request& request) {
    return std::ranges::any_of(request.headers, [](const Header& h) {
        return h.enabled && iequals(h.name, "Content-Type");
    });
}

std::string defaultContentType(const Body& body) {
    const bool usesType =
        body.kind == BodyKind::Json || body.kind == BodyKind::Raw || body.kind == BodyKind::File;
    if (usesType && !body.contentType.empty()) {
        return body.contentType;
    }
    switch (body.kind) {
    case BodyKind::Json:
        return "application/json";
    case BodyKind::Raw:
        return "text/plain";
    case BodyKind::File:
        return "application/octet-stream";
    case BodyKind::None:
    case BodyKind::Form:
    case BodyKind::Multipart:
        break;
    }
    return {};
}

/// Seconds with up to three decimals and no trailing zeros (1500 -> "1.5").
std::string seconds(int milliseconds) {
    std::string out = std::to_string(milliseconds / 1000);
    if (const int rest = milliseconds % 1000; rest != 0) {
        std::string frac = std::to_string(rest);
        frac.insert(0, 3 - frac.size(), '0');
        while (frac.back() == '0') {
            frac.pop_back();
        }
        out += '.' + frac;
    }
    return out;
}

/// Wraps text in double quotes, escaping `\` and `"` (curl --form quoting).
std::string doubleQuoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + '"';
}

/// curl's --form value syntax wraps a path in double quotes when it holds `;`, `,` or `"`.
std::string formPath(const std::string& path) {
    return path.find_first_of(";,\"") == std::string::npos ? path : doubleQuoted(path);
}

/// Content type suffix of a --form part. curl's `;type=` cannot carry `;`, `,` or `"` (quoting
/// it is ignored or breaks filename lists), so those go through `;headers="Content-Type: ..."`.
std::string formType(const std::string& type) {
    if (type.empty()) {
        return {};
    }
    if (type.find_first_of(";,\"") == std::string::npos) {
        return ";type=" + type;
    }
    return ";headers=" + doubleQuoted("Content-Type: " + type);
}

/// curl splits `--form` at the first `=` and has no name quoting, so the characters it
/// cannot carry in a name are percent-encoded (curl itself sends `"` as `%22`).
std::string formName(const std::string& name) {
    std::string out;
    for (const char c : name) {
        if (c == '=' || c == '"' || c == ';' || c == ':') {
            constexpr std::string_view kHex = "0123456789ABCDEF";
            out += '%';
            out += kHex[static_cast<unsigned char>(c) >> 4U];
            out += kHex[static_cast<unsigned char>(c) & 0xFU];
        } else {
            out += c;
        }
    }
    return out;
}

void addMultipart(const FormField& field, std::vector<std::string>& lines) {
    const auto name = formName(field.name);
    if (field.isFile) {
        lines.push_back("--form " +
                        quote(name + "=@" + formPath(field.value) + formType(field.contentType)));
        return;
    }
    const bool special = field.value.starts_with('@') || field.value.starts_with('<') ||
                         field.value.find_first_of(";\"") != std::string::npos;
    if (!special) {
        lines.push_back("--form " + quote(name + '=' + field.value + formType(field.contentType)));
    } else if (field.contentType.empty()) {
        lines.push_back("--form-string " + quote(name + '=' + field.value));
    } else {
        // A double-quoted value is always text for curl, never a file (`@`) or a file's content
        // (`<`).
        lines.push_back("--form " + quote(name + '=' + doubleQuoted(field.value) +
                                          formType(field.contentType)));
    }
}

bool sendsBody(const Body& body) {
    switch (body.kind) {
    case BodyKind::Json:
    case BodyKind::Raw:
    case BodyKind::File:
        return true;
    case BodyKind::Form:
    case BodyKind::Multipart:
        return std::ranges::any_of(body.fields, [](const FormField& f) { return f.enabled; });
    case BodyKind::None:
        break;
    }
    return false;
}

} // namespace

bool curlLeavesOutBody(const Request& resolved) {
    return resolved.method == "HEAD" && sendsBody(resolved.body);
}

std::string toCurl(const Request& resolved) {
    const bool headOnly = resolved.method == "HEAD";
    static const Body kNoBody;
    const Body& body = headOnly ? kNoBody : resolved.body; // a reference: bodies can be large
    const bool hasBody = sendsBody(body);
    std::vector<std::string> lines{(resolved.url.starts_with('-') ? "curl --url " : "curl ") +
                                   quote(resolved.url)};
    lines.emplace_back("--globoff");

    const bool implied =
        (resolved.method == "GET" && !hasBody) || (resolved.method == "POST" && hasBody);
    if (headOnly) {
        lines.emplace_back("--head");
    } else if (!implied) {
        lines.push_back("--request " + quote(resolved.method));
    }
    for (const auto& header : resolved.headers) {
        if (header.enabled) {
            // curl sends a header with an empty value only as `Name;`.
            lines.push_back("--header " + quote(header.value.empty()
                                                    ? header.name + ';'
                                                    : header.name + ": " + header.value));
        }
    }
    if (const auto type = defaultContentType(body); !type.empty() && !hasContentType(resolved)) {
        lines.push_back("--header " + quote("Content-Type: " + type));
    }
    switch (body.kind) {
    case BodyKind::Json:
    case BodyKind::Raw:
        lines.push_back("--data-raw " + quote(body.text));
        break;
    case BodyKind::Form:
        for (const auto& field : body.fields) {
            if (field.enabled) {
                lines.push_back("--data-urlencode " +
                                quote(percentEncode(field.name) + '=' + field.value));
            }
        }
        break;
    case BodyKind::Multipart:
        for (const auto& field : body.fields) {
            if (field.enabled) {
                addMultipart(field, lines);
            }
        }
        break;
    case BodyKind::File:
        lines.push_back("--data-binary " + quote('@' + body.filePath));
        break;
    case BodyKind::None:
        break;
    }
    const auto& options = resolved.options;
    if (options.followRedirects.value_or(false)) {
        lines.emplace_back("--location");
    }
    if (options.verifyTls == false) {
        lines.emplace_back("--insecure");
    }
    if (options.timeoutMs && *options.timeoutMs > 0) {
        lines.push_back("--max-time " + seconds(*options.timeoutMs));
    }
    // The client key's passphrase is deliberately left out (a secret; curl asks for it).
    if (options.clientCert && !options.clientCert->empty()) {
        lines.push_back("--cert " + quote(*options.clientCert));
    }
    if (options.clientKey && !options.clientKey->empty()) {
        lines.push_back("--key " + quote(*options.clientKey));
    }
    switch (options.proxy.value_or(ProxyMode::System)) {
    case ProxyMode::Manual:
        if (options.proxyUrl && !options.proxyUrl->empty()) {
            lines.push_back("--proxy " + quote(*options.proxyUrl));
        }
        break;
    case ProxyMode::None:
        lines.emplace_back("--noproxy '*'");
        break;
    case ProxyMode::System:
        break;
    }

    std::string out;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) {
            out += " \\\n";
        }
        out += lines[i];
    }
    return out;
}

} // namespace mr::core
