#include "mr/http/oauth2.h"

#include "mr/core/digest.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::http {
namespace {

constexpr std::string_view kNoAccessToken =
    "Token request failed: the response has no access_token";

/// Percent-encodes every byte outside `A-Za-z0-9-._~` (no placeholder is kept: values are
/// resolved). Used for query values and `application/x-www-form-urlencoded` fields alike.
std::string encode(std::string_view text) {
    constexpr std::string_view kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        const bool unreserved = (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') ||
                                (byte >= '0' && byte <= '9') || c == '-' || c == '.' || c == '_' ||
                                c == '~';
        if (unreserved) {
            out += c;
        } else {
            out += '%';
            out += kHex[byte >> 4U];
            out += kHex[byte & 0xFU];
        }
    }
    return out;
}

/// `name=value&...` with every name and value encoded.
std::string formEncode(const std::vector<std::pair<std::string_view, std::string_view>>& fields) {
    std::string out;
    for (const auto& [name, value] : fields) {
        if (!out.empty()) {
            out += '&';
        }
        out += encode(name);
        out += '=';
        out += encode(value);
    }
    return out;
}

/// Unpadded base64url of @p bytes.
std::string base64Url(std::string_view bytes) {
    std::string out = core::base64Encode(bytes);
    while (!out.empty() && out.back() == '=') {
        out.pop_back();
    }
    for (char& c : out) {
        if (c == '+') {
            c = '-';
        } else if (c == '/') {
            c = '_';
        }
    }
    return out;
}

/// One byte from the operating system's random source.
unsigned char randomByte(std::random_device& rd) {
    return static_cast<unsigned char>(rd() & 0xFFU);
}

/// @p text cut to its first @p limit UTF-8 code points.
std::string cutCodePoints(std::string_view text, std::size_t limit) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto byte = static_cast<unsigned char>(text[i]);
        if ((byte & 0xC0U) != 0x80U) {
            if (count == limit) {
                return std::string(text.substr(0, i));
            }
            ++count;
        }
    }
    return std::string(text);
}

/// The string member @p name of @p object, or empty when missing or not a string.
std::string stringMember(const nlohmann::json& object, const char* name) {
    const auto it = object.find(name);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

std::chrono::seconds clampSeconds(double seconds) {
    if (seconds <= 0) {
        return std::chrono::seconds{0};
    }
    if (seconds >= static_cast<double>(kMaxExpiresIn.count())) {
        return kMaxExpiresIn;
    }
    return std::chrono::seconds{static_cast<std::int64_t>(seconds)};
}

/// `expires_in` as a number or a string of digits (optionally negative), clamped to 0 s – 10 years.
std::optional<std::chrono::seconds> expiresIn(const nlohmann::json& object) {
    const auto it = object.find("expires_in");
    if (it == object.end()) {
        return std::nullopt;
    }
    if (it->is_number_unsigned()) {
        const auto v = it->get<std::uint64_t>();
        return v >= static_cast<std::uint64_t>(kMaxExpiresIn.count())
                   ? kMaxExpiresIn
                   : std::chrono::seconds{static_cast<std::int64_t>(v)};
    }
    if (it->is_number_integer()) {
        const auto v = it->get<std::int64_t>();
        if (v <= 0) {
            return std::chrono::seconds{0};
        }
        return v >= kMaxExpiresIn.count() ? kMaxExpiresIn : std::chrono::seconds{v};
    }
    if (it->is_number_float()) {
        const auto v = it->get<double>();
        if (!std::isfinite(v)) {
            return std::nullopt;
        }
        return clampSeconds(v);
    }
    if (it->is_string()) {
        const auto& text = it->get_ref<const std::string&>();
        const bool negative = !text.empty() && text.front() == '-';
        const std::string_view digits = std::string_view(text).substr(negative ? 1 : 0);
        if (digits.empty() || digits.find_first_not_of("0123456789") != std::string_view::npos) {
            return std::nullopt;
        }
        if (negative) {
            return std::chrono::seconds{0};
        }
        std::int64_t v = 0;
        for (const char d : digits) {
            v = v * 10 + (d - '0');
            if (v >= kMaxExpiresIn.count()) {
                return kMaxExpiresIn;
            }
        }
        return std::chrono::seconds{v};
    }
    return std::nullopt;
}

const char* grantType(TokenGrant grant) {
    switch (grant) {
    case TokenGrant::ClientCredentials:
        return "client_credentials";
    case TokenGrant::AuthorizationCode:
        return "authorization_code";
    case TokenGrant::RefreshToken:
        return "refresh_token";
    }
    return "client_credentials";
}

TokenResult failure(std::string message) {
    TokenResult r;
    r.error = std::move(message);
    return r;
}

} // namespace

std::string pkceVerifier() {
    static constexpr std::string_view kAlphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~";
    // The largest multiple of the alphabet size that fits a byte: bytes above it are rejected so
    // every character is equally likely.
    constexpr auto kAlphabetSize = static_cast<unsigned>(kAlphabet.size());
    constexpr unsigned kLimit = 256U - (256U % kAlphabetSize);
    std::random_device rd;
    std::string out;
    out.reserve(64);
    while (out.size() < 64) {
        const unsigned byte = randomByte(rd);
        if (byte < kLimit) {
            out += kAlphabet[byte % kAlphabetSize];
        }
    }
    return out;
}

std::string pkceChallenge(std::string_view verifier) {
    return base64Url(core::digest(core::Algorithm::Sha256, verifier));
}

std::string oauthState() {
    std::random_device rd;
    std::array<char, 16> bytes{};
    for (char& b : bytes) {
        b = static_cast<char>(randomByte(rd));
    }
    return base64Url(std::string_view(bytes.data(), bytes.size()));
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the plan fixes this signature
std::string authorizationUrl(const core::OAuth2Settings& resolved, std::string_view redirectUri,
                             std::string_view state, std::string_view challenge) {
    std::string_view base = resolved.authUrl;
    base = base.substr(0, base.find('#'));
    std::vector<std::pair<std::string_view, std::string_view>> params = {
        {"response_type", "code"}, {"client_id", resolved.clientId}, {"redirect_uri", redirectUri}};
    if (!resolved.scope.empty()) {
        params.emplace_back("scope", resolved.scope);
    }
    params.emplace_back("state", state);
    params.emplace_back("code_challenge", challenge);
    params.emplace_back("code_challenge_method", "S256");

    std::string url(base);
    if (url.find('?') == std::string::npos) {
        url += '?';
    } else if (url.back() != '?' && url.back() != '&') {
        url += '&';
    }
    url += formEncode(params);
    return url;
}

TokenResult requestToken(const TokenRequest& request, SendOptions options,
                         const CancelToken& cancel) {
    const core::OAuth2Settings& s = request.settings;
    std::vector<std::pair<std::string_view, std::string_view>> fields = {
        {"grant_type", grantType(request.grant)}};
    switch (request.grant) {
    case TokenGrant::ClientCredentials:
        break;
    case TokenGrant::AuthorizationCode:
        fields.emplace_back("code", request.code);
        fields.emplace_back("redirect_uri", request.redirectUri);
        fields.emplace_back("code_verifier", request.codeVerifier);
        break;
    case TokenGrant::RefreshToken:
        fields.emplace_back("refresh_token", request.refreshToken);
        break;
    }
    // The authorization code exchange is bound to the authorization request's scope: no scope.
    if (!s.scope.empty() && request.grant != TokenGrant::AuthorizationCode) {
        fields.emplace_back("scope", s.scope);
    }

    core::Request post;
    post.method = "POST";
    post.url = s.tokenUrl;
    post.headers.push_back({"Content-Type", "application/x-www-form-urlencoded"});
    post.headers.push_back({"Accept", "application/json"});
    const bool basic = s.clientAuth == core::OAuth2ClientAuth::Basic && !s.clientSecret.empty();
    if (basic) {
        post.headers.push_back(
            {"Authorization",
             "Basic " + core::base64Encode(encode(s.clientId) + ':' + encode(s.clientSecret))});
    } else {
        fields.emplace_back("client_id", s.clientId);
        if (!s.clientSecret.empty()) {
            fields.emplace_back("client_secret", s.clientSecret);
        }
    }
    post.body.kind = core::BodyKind::Raw;
    post.body.text = formEncode(fields);

    options.maxResponseBytes = kMaxTokenResponseBytes + 1;
    options.cookies = {};
    SendResult sent = send(post, options, cancel);
    if (!sent.response) {
        return failure(std::move(sent.message));
    }
    if (sent.response->truncated || sent.response->body.size() > kMaxTokenResponseBytes) {
        return failure(std::string(kNoAccessToken));
    }
    return parseTokenResponse(sent.response->status, sent.response->body);
}

TokenResult parseTokenResponse(int status, std::string_view body) {
    const nlohmann::json json = nlohmann::json::parse(body, nullptr, false);
    const bool isObject = json.is_object();
    if (isObject) {
        const std::string error = stringMember(json, "error");
        if (!error.empty()) {
            std::string message =
                "Token request failed: " + cutCodePoints(error, kMaxErrorDescriptionChars);
            const std::string description = stringMember(json, "error_description");
            if (!description.empty()) {
                message += ": " + cutCodePoints(description, kMaxErrorDescriptionChars);
            }
            return failure(std::move(message));
        }
    }
    if (status < 200 || status > 299) {
        return failure("Token request failed: HTTP " + std::to_string(status));
    }
    if (!isObject) {
        return failure(std::string(kNoAccessToken));
    }
    TokenResponse token;
    token.accessToken = stringMember(json, "access_token");
    if (token.accessToken.empty()) {
        return failure(std::string(kNoAccessToken));
    }
    token.refreshToken = stringMember(json, "refresh_token");
    token.scope = stringMember(json, "scope");
    token.expiresIn = expiresIn(json);
    TokenResult r;
    r.token = std::move(token);
    return r;
}

} // namespace mr::http
