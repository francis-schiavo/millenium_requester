#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace mr::http::detail {

/// @p text cut to its first @p limit UTF-8 code points.
inline std::string cutCodePoints(std::string_view text, std::size_t limit) {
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

} // namespace mr::http::detail
