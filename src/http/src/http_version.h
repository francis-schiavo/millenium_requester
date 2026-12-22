#pragma once

/// @file
/// Private: maps `HttpVersion` to the libcurl setting, given HTTP/2 support.

#include "mr/http/client.h"

#include <curl/curl.h>
#include <optional>
#include <string>

namespace mr::http::detail {

/// What to do with `CURLOPT_HTTP_VERSION`.
struct VersionChoice {
    /// Value to set, or empty to leave libcurl's default.
    std::optional<long> curlValue;
    /// Non-empty when the request must fail with this message.
    std::string error;
};

/// Chooses the libcurl HTTP version for `version` on a build with or without HTTP/2.
inline VersionChoice chooseHttpVersion(HttpVersion version, bool http2Available) {
    switch (version) {
    case HttpVersion::Auto:
        if (http2Available) {
            return {static_cast<long>(CURL_HTTP_VERSION_2TLS), {}};
        }
        return {std::nullopt, {}};
    case HttpVersion::Http1_1:
        return {static_cast<long>(CURL_HTTP_VERSION_1_1), {}};
    case HttpVersion::Http2:
        if (http2Available) {
            return {static_cast<long>(CURL_HTTP_VERSION_2_0), {}};
        }
        return {std::nullopt, "HTTP/2 is not available in this build of libcurl"};
    }
    return {std::nullopt, {}};
}

} // namespace mr::http::detail
