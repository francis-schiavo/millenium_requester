#include "format_internal.h"
#include "mr/core/oauth2.h"
#include "mr/storage/store.h"
#include "store_internal.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <mr/storage/tokens.h>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yaml-cpp/yaml.h>

namespace mr::storage {
namespace {

namespace fs = std::filesystem;
using detail::emitKey;
using detail::FormatError;
using detail::problem;
using detail::readText;

/// `tokens:` entry `index` as text for error messages.
std::string where(std::size_t index) { return "tokens[" + std::to_string(index) + "]"; }

/// Reads `count` decimal digits of `text` starting at `pos` into `out`; false if any is not one.
bool readDigits(std::string_view text, std::size_t pos, std::size_t count, int& out) {
    out = 0;
    for (std::size_t i = pos; i < pos + count; ++i) {
        const char c = text[i];
        if (c < '0' || c > '9') {
            return false;
        }
        out = out * 10 + (c - '0');
    }
    return true;
}

/// Parses a UTC time written as `YYYY-MM-DDTHH:MM:SSZ`; nullopt for anything else.
std::optional<std::chrono::system_clock::time_point> parseUtc(std::string_view text) {
    using namespace std::chrono;
    if (text.size() != 20 || text[4] != '-' || text[7] != '-' || text[10] != 'T' ||
        text[13] != ':' || text[16] != ':' || text[19] != 'Z') {
        return std::nullopt;
    }
    int y = 0;
    int mo = 0;
    int d = 0;
    int h = 0;
    int mi = 0;
    int s = 0;
    if (!readDigits(text, 0, 4, y) || !readDigits(text, 5, 2, mo) || !readDigits(text, 8, 2, d) ||
        !readDigits(text, 11, 2, h) || !readDigits(text, 14, 2, mi) ||
        !readDigits(text, 17, 2, s)) {
        return std::nullopt;
    }
    const year_month_day date{year{y}, month{static_cast<unsigned>(mo)},
                              day{static_cast<unsigned>(d)}};
    if (!date.ok() || h > 23 || mi > 59 || s > 59) {
        return std::nullopt;
    }
    return time_point_cast<system_clock::duration>(sys_days{date} + hours{h} + minutes{mi} +
                                                   seconds{s});
}

/// `t` in UTC as `YYYY-MM-DDTHH:MM:SSZ`, to the second (rounded down).
std::string formatUtc(std::chrono::system_clock::time_point t) {
    using namespace std::chrono;
    const auto secs = floor<seconds>(t);
    const auto midnight = floor<days>(secs);
    const year_month_day date{midnight};
    const hh_mm_ss hms{secs - midnight};
    std::array<char, 32> buf{};
    std::snprintf(buf.data(), buf.size(), "%04d-%02u-%02uT%02d:%02d:%02dZ",
                  static_cast<int>(date.year()), static_cast<unsigned>(date.month()),
                  static_cast<unsigned>(date.day()), static_cast<int>(hms.hours().count()),
                  static_cast<int>(hms.minutes().count()), static_cast<int>(hms.seconds().count()));
    return buf.data();
}

/// Reads one `tokens:` entry.
core::OAuth2Token readToken(const YAML::Node& n, std::size_t index) {
    const std::string at = where(index);
    if (!n.IsMap()) {
        throw FormatError(problem(at, "expected a map", n));
    }
    const std::string parent = at + ".";
    core::OAuth2Token t;
    t.owner = readText(n, "owner", "", parent);
    t.environment = readText(n, "environment", "", parent);
    const auto grant = detail::grantFromName(readText(n, "grant", "client_credentials", parent));
    if (!grant) {
        throw FormatError(problem(parent + "grant",
                                  "expected client_credentials or authorization_code", n["grant"]));
    }
    t.grant = *grant;
    t.tokenUrl = readText(n, "tokenUrl", "", parent);
    t.authUrl = readText(n, "authUrl", "", parent);
    t.clientId = readText(n, "clientId", "", parent);
    t.scope = readText(n, "scope", "", parent);
    t.accessToken = readText(n, "accessToken", "", parent);
    t.refreshToken = readText(n, "refreshToken", "", parent);
    const YAML::Node expires = n["expiresAt"];
    if (expires.IsDefined() && !expires.IsNull()) {
        const auto when = expires.IsScalar() ? parseUtc(expires.Scalar()) : std::nullopt;
        if (!when) {
            throw FormatError(problem(parent + "expiresAt",
                                      "expected a UTC time like 2026-12-23T18:04:00Z", expires));
        }
        t.expiresAt = when;
    }
    return t;
}

/// Parses the text of a token file; `error` is the reason without the file name.
struct Parsed {
    std::optional<std::vector<core::OAuth2Token>> tokens;
    std::string error;
};

Parsed parseTokens(const std::string& text) {
    Parsed result;
    try {
        const YAML::Node root = YAML::Load(text);
        std::vector<core::OAuth2Token> tokens;
        if (!root.IsNull()) {
            if (!root.IsMap()) {
                throw FormatError("expected a map at the top level");
            }
            const YAML::Node list = detail::readContainer(root, "tokens", YAML::NodeType::Sequence);
            if (list.IsDefined()) {
                for (std::size_t i = 0; i < list.size(); ++i) {
                    tokens.push_back(readToken(list[i], i));
                }
            }
        }
        result.tokens = std::move(tokens);
    } catch (const YAML::Exception& e) {
        result.error =
            e.mark.is_null() ? e.msg : "line " + std::to_string(e.mark.line + 1) + ": " + e.msg;
    } catch (const FormatError& e) {
        result.error = e.what();
    }
    return result;
}

/// The file's text for `tokens`: keys at their default (`authUrl`, `refreshToken`, `expiresAt`)
/// are left out; `owner` and `environment` are always written.
std::string writeTokens(const std::vector<core::OAuth2Token>& tokens) {
    if (tokens.empty()) {
        return "tokens: []\n";
    }
    std::string out = "tokens:\n";
    for (const auto& t : tokens) {
        // The first key carries the list dash in place of its indentation.
        const std::size_t start = out.size();
        emitKey(out, 4, "owner", t.owner);
        out.replace(start, 4, "  - ");
        emitKey(out, 4, "environment", t.environment);
        emitKey(out, 4, "grant", detail::grantName(t.grant));
        emitKey(out, 4, "tokenUrl", t.tokenUrl);
        if (!t.authUrl.empty()) {
            emitKey(out, 4, "authUrl", t.authUrl);
        }
        emitKey(out, 4, "clientId", t.clientId);
        emitKey(out, 4, "scope", t.scope);
        emitKey(out, 4, "accessToken", t.accessToken);
        if (!t.refreshToken.empty()) {
            emitKey(out, 4, "refreshToken", t.refreshToken);
        }
        if (t.expiresAt) {
            emitKey(out, 4, "expiresAt", formatUtc(*t.expiresAt));
        }
    }
    return out;
}

/// The error text for a token file that cannot be used.
std::string fileError(const std::string& reason) {
    return std::string(kTokensFile) + ": " + reason;
}

/// Re-reads the token file, lets `change` edit the entries and writes the result if its meaning
/// changed. A missing file is created only when `createIfMissing`.
template <class Change>
SaveResult updateTokens(const fs::path& dir, bool createIfMissing, Change change) {
    SaveResult result;
    detail::SaveCtx ctx{.result = result, .root = dir};
    const fs::path file = dir / std::string(kTokensFile);
    const bool exists = detail::pathExists(file);
    if (!exists && !createIfMissing) {
        return result;
    }
    auto loaded = loadTokens(dir);
    if (!loaded.error.empty()) {
        detail::markSkipped(ctx, file);
        detail::fail(result, loaded.error);
        return result;
    }
    change(loaded.tokens);
    if (!exists && !detail::ensureLocalIgnored(ctx, file)) {
        return result;
    }
    detail::writeIfChanged(ctx, file, writeTokens(loaded.tokens),
                           [](const std::string& text) -> std::optional<std::string> {
                               auto parsed = parseTokens(text);
                               if (!parsed.tokens) {
                                   return std::nullopt;
                               }
                               return writeTokens(*parsed.tokens);
                           });
    if (result.ok && !result.skipped.empty()) {
        // The file stopped parsing between the read above and the write (a hand edit).
        detail::fail(result,
                     "Not saved: " + std::string(kTokensFile) + " could not be read on disk");
    }
    return result;
}

/// True when `t` belongs to `owner` and `environment`.
bool sameSlot(const core::OAuth2Token& t, std::string_view owner, std::string_view environment) {
    return t.owner == owner && t.environment == environment;
}

} // namespace

TokensLoad loadTokens(const fs::path& dir) {
    TokensLoad result;
    const fs::path file = dir / std::string(kTokensFile);
    if (!detail::pathExists(file)) {
        return result;
    }
    std::string text;
    if (!detail::isRegularFile(file) || !detail::readFile(file, text)) {
        result.error = fileError("cannot be read");
        return result;
    }
    auto parsed = parseTokens(text);
    if (!parsed.tokens) {
        result.error = fileError(parsed.error);
        return result;
    }
    result.tokens = std::move(*parsed.tokens);
    return result;
}

SaveResult saveToken(const fs::path& dir, const core::OAuth2Token& token) {
    return updateTokens(dir, true, [&](std::vector<core::OAuth2Token>& tokens) {
        const auto first = std::ranges::find_if(tokens, [&](const core::OAuth2Token& t) {
            return sameSlot(t, token.owner, token.environment);
        });
        if (first == tokens.end()) {
            tokens.push_back(token);
            return;
        }
        *first = token;
        // A hand-made duplicate of the same slot would shadow nothing but confuse readers.
        const auto keep = static_cast<std::ptrdiff_t>(first - tokens.begin()) + 1;
        const auto rest = std::ranges::remove_if(
            tokens.begin() + keep, tokens.end(), [&](const core::OAuth2Token& t) {
                return sameSlot(t, token.owner, token.environment);
            });
        tokens.erase(rest.begin(), rest.end());
    });
}

SaveResult removeToken(const fs::path& dir, std::string_view owner, std::string_view environment) {
    return updateTokens(dir, false, [&](std::vector<core::OAuth2Token>& tokens) {
        std::erase_if(tokens,
                      [&](const core::OAuth2Token& t) { return sameSlot(t, owner, environment); });
    });
}

} // namespace mr::storage
