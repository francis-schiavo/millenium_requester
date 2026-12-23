#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace mr::core {

/// One query parameter; disabled parameters are not part of a URL.
struct QueryParam {
    std::string name;
    std::string value;
    bool enabled = true;
    bool operator==(const QueryParam&) const = default;
};

/// Percent-encodes every byte outside `A-Za-z0-9-._~`, except `{{...}}` variable
/// placeholders, which stay verbatim.
std::string percentEncode(std::string_view text);

/// Decodes `%XX` sequences (malformed ones stay literal); `{{...}}` placeholders stay verbatim.
std::string percentDecode(std::string_view text);

/// Parses the query of `url` (between `?` and `#`) into enabled parameters. `%XX` and `+`
/// (space) are decoded in names and values; `{{...}}` placeholders stay verbatim.
std::vector<QueryParam> splitQuery(std::string_view url);

/// Replaces the query of `url` by the enabled `params` (percent-encoded, `{{...}}` kept
/// verbatim) and keeps the fragment. No enabled parameter removes the query.
std::string withQuery(std::string_view url, const std::vector<QueryParam>& params);

/// Whether @p url starts with `http://` or `https://` (the scheme in any case; nothing before it).
bool isHttpUrl(std::string_view url);

} // namespace mr::core
