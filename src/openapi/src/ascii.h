#pragma once

// ASCII text helpers shared by the files of `mr_openapi`. Not part of the public API.

#include <string>

namespace mr::openapi::detail {

/// ASCII lower-case copy of @p s.
inline std::string lowerAscii(std::string s) {
    for (auto& ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return s;
}

} // namespace mr::openapi::detail
