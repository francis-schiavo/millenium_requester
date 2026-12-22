/// @file
/// Internal: cookie jar glue between `core::Cookie` and libcurl's cookie engine.
#pragma once

#include "mr/core/cookies.h"

#include <curl/curl.h>
#include <string>
#include <vector>

namespace mr::http::detail {

/// The Netscape cookie-file line libcurl accepts for `cookie`, or empty when the cookie cannot
/// be written as one (a tab or line break in a field, empty name or domain).
std::string toNetscapeLine(const core::Cookie& cookie);

/// Parses one Netscape cookie-file line as libcurl reports it (`#HttpOnly_` prefix included);
/// false for lines that are not cookies.
bool fromNetscapeLine(const std::string& line, core::Cookie& out);

/// Turns the cookie engine on and loads `cookies` into it. Returns the first libcurl failure
/// or `CURLE_OK`.
CURLcode loadCookies(CURL* handle, const std::vector<core::Cookie>& cookies);

/// Reads the engine's whole jar back.
std::vector<core::Cookie> readCookies(CURL* handle);

} // namespace mr::http::detail
