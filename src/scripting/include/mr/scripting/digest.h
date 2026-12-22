#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace mr::scripting {

/// A hash algorithm for `digest` and `hmac`.
enum class Algorithm : std::uint8_t { Md5, Sha1, Sha256, Sha512 };

/// The hash of @p data as raw bytes (16, 20, 32 or 64 bytes).
std::string digest(Algorithm algorithm, std::string_view data);

/// HMAC (RFC 2104) of @p data under @p key as raw bytes.
std::string hmac(Algorithm algorithm, std::string_view key, std::string_view data);

/// Lowercase hexadecimal text of @p bytes.
std::string toHex(std::string_view bytes);

/// Standard base64 (RFC 4648, with padding) of @p bytes.
std::string base64Encode(std::string_view bytes);

/// The bytes of standard padded base64 @p text; nullopt when it is not valid base64.
std::optional<std::string> base64Decode(std::string_view text);

} // namespace mr::scripting
