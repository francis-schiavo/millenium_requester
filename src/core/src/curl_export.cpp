#include <algorithm>
#include <cctype>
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
    if (!body.contentType.empty()) {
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

/// curl's --form value syntax wraps a path in double quotes when it holds `;`, `,` or `"`.
std::string formPath(const std::string& path) {
    if (path.find_first_of(";,\"") == std::string::npos) {
        return path;
    }
    std::string out = "\"";
    for (const char c : path) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + '"';
}

void addMultipart(const FormField& field, std::vector<std::string>& lines) {
    if (field.isFile) {
        std::string spec = field.name + "=@" + formPath(field.value);
        if (!field.contentType.empty()) {
            spec += ";type=" + field.contentType;
        }
        lines.push_back("--form " + quote(spec));
        return;
    }
    const bool special = field.value.starts_with('@') || field.value.starts_with('<') ||
                         field.value.find_first_of(";\"") != std::string::npos;
    std::string spec = field.name + '=' + field.value;
    if (!field.contentType.empty()) {
        spec += ";type=" + field.contentType;
    }
    lines.push_back((special && field.contentType.empty() ? "--form-string " : "--form ") +
                    quote(spec));
}

} // namespace

std::string toCurl(const Request& resolved) {
    const auto& body = resolved.body;
    const bool hasBody = body.kind != BodyKind::None;
    std::vector<std::string> lines{"curl " + quote(resolved.url)};

    const bool implied =
        (resolved.method == "GET" && !hasBody) || (resolved.method == "POST" && hasBody);
    if (!implied) {
        lines.push_back("--request " + quote(resolved.method));
    }
    for (const auto& header : resolved.headers) {
        if (header.enabled) {
            lines.push_back("--header " + quote(header.name + ": " + header.value));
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
