#include <cstddef>
#include <mr/core/url.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::core {

namespace {

bool isUnreserved(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '.' || c == '_' || c == '~';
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

/// Length of the `{{...}}` placeholder starting at `pos`, or 0 if there is none.
std::size_t placeholderLength(std::string_view text, std::size_t pos) {
    if (text.compare(pos, 2, "{{") != 0) {
        return 0;
    }
    const auto close = text.find("}}", pos + 2);
    return close == std::string_view::npos ? 0 : close + 2 - pos;
}

std::string decode(std::string_view text, bool plusIsSpace) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        if (const auto len = placeholderLength(text, i); len > 0) {
            out.append(text.substr(i, len));
            i += len;
            continue;
        }
        const char c = text[i];
        if (c == '%' && i + 2 < text.size() && hexValue(text[i + 1]) >= 0 &&
            hexValue(text[i + 2]) >= 0) {
            out += static_cast<char>(hexValue(text[i + 1]) * 16 + hexValue(text[i + 2]));
            i += 3;
        } else {
            out += (plusIsSpace && c == '+') ? ' ' : c;
            ++i;
        }
    }
    return out;
}

/// Position of the first `target` outside `{{...}}` placeholders, or npos.
std::size_t findOutsidePlaceholder(std::string_view text, char target) {
    for (std::size_t i = 0; i < text.size();) {
        if (const auto len = placeholderLength(text, i); len > 0) {
            i += len;
        } else if (text[i] == target) {
            return i;
        } else {
            ++i;
        }
    }
    return std::string_view::npos;
}

} // namespace

std::string percentEncode(std::string_view text) {
    constexpr std::string_view kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        if (const auto len = placeholderLength(text, i); len > 0) {
            out.append(text.substr(i, len));
            i += len;
            continue;
        }
        const char c = text[i++];
        if (isUnreserved(c)) {
            out += c;
        } else {
            const auto byte = static_cast<unsigned char>(c);
            out += '%';
            out += kHex[byte >> 4U];
            out += kHex[byte & 0xFU];
        }
    }
    return out;
}

std::string percentDecode(std::string_view text) { return decode(text, false); }

std::vector<QueryParam> splitQuery(std::string_view url) {
    std::vector<QueryParam> params;
    if (const auto hash = url.find('#'); hash != std::string_view::npos) {
        url = url.substr(0, hash);
    }
    const auto question = url.find('?');
    if (question == std::string_view::npos) {
        return params;
    }
    auto rest = url.substr(question + 1);
    while (!rest.empty()) {
        const auto amp = findOutsidePlaceholder(rest, '&');
        const auto segment = rest.substr(0, amp);
        rest = amp == std::string_view::npos ? std::string_view{} : rest.substr(amp + 1);
        if (segment.empty()) {
            continue;
        }
        const auto eq = findOutsidePlaceholder(segment, '=');
        QueryParam param;
        param.name = decode(segment.substr(0, eq), true);
        if (eq != std::string_view::npos) {
            param.value = decode(segment.substr(eq + 1), true);
        }
        params.push_back(std::move(param));
    }
    return params;
}

std::string withQuery(std::string_view url, const std::vector<QueryParam>& params) {
    std::string_view fragment;
    if (const auto hash = url.find('#'); hash != std::string_view::npos) {
        fragment = url.substr(hash);
        url = url.substr(0, hash);
    }
    if (const auto question = url.find('?'); question != std::string_view::npos) {
        url = url.substr(0, question);
    }
    std::string out(url);
    char separator = '?';
    for (const auto& param : params) {
        if (!param.enabled) {
            continue;
        }
        out += separator;
        separator = '&';
        out += percentEncode(param.name);
        out += '=';
        out += percentEncode(param.value);
    }
    out.append(fragment);
    return out;
}

bool isHttpUrl(std::string_view url) {
    constexpr std::string_view kHttps = "https://";
    std::string head(url.substr(0, kHttps.size()));
    for (char& c : head) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return head.starts_with("http://") || head.starts_with(kHttps);
}

} // namespace mr::core
