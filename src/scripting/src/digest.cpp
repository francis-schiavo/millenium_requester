#include "mr/scripting/digest.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace mr::scripting {
namespace {

using Bytes = std::string;

std::uint32_t rol(std::uint32_t x, unsigned n) { return std::rotl(x, static_cast<int>(n)); }
std::uint32_t ror(std::uint32_t x, unsigned n) { return std::rotr(x, static_cast<int>(n)); }
std::uint64_t ror(std::uint64_t x, unsigned n) { return std::rotr(x, static_cast<int>(n)); }

std::uint32_t loadBe32(const unsigned char* p) {
    return (std::uint32_t{p[0]} << 24U) | (std::uint32_t{p[1]} << 16U) |
           (std::uint32_t{p[2]} << 8U) | std::uint32_t{p[3]};
}
std::uint32_t loadLe32(const unsigned char* p) {
    return (std::uint32_t{p[3]} << 24U) | (std::uint32_t{p[2]} << 16U) |
           (std::uint32_t{p[1]} << 8U) | std::uint32_t{p[0]};
}
std::uint64_t loadBe64(const unsigned char* p) {
    return (std::uint64_t{loadBe32(p)} << 32U) | loadBe32(p + 4);
}

/// Message padded per MD5/SHA: 0x80, zeros, then the bit length in @p lengthBytes bytes.
Bytes padded(std::string_view data, std::size_t block, std::size_t lengthBytes, bool bigEndian) {
    Bytes m(data);
    m.push_back(static_cast<char>(0x80));
    while ((m.size() + lengthBytes) % block != 0) {
        m.push_back('\0');
    }
    const std::uint64_t bits = std::uint64_t{data.size()} * 8U;
    Bytes len(lengthBytes, '\0');
    for (std::size_t i = 0; i < 8; ++i) {
        const auto byte = static_cast<char>((bits >> (8U * i)) & 0xFFU);
        len[bigEndian ? lengthBytes - 1 - i : i] = byte;
    }
    return m + len;
}

void putBe32(Bytes& out, std::uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) {
        out.push_back(static_cast<char>((v >> static_cast<unsigned>(s)) & 0xFFU));
    }
}
void putLe32(Bytes& out, std::uint32_t v) {
    for (unsigned s = 0; s < 32; s += 8) {
        out.push_back(static_cast<char>((v >> s) & 0xFFU));
    }
}
void putBe64(Bytes& out, std::uint64_t v) {
    putBe32(out, static_cast<std::uint32_t>(v >> 32U));
    putBe32(out, static_cast<std::uint32_t>(v & 0xFFFFFFFFU));
}

Bytes md5(std::string_view data) {
    static constexpr std::array<unsigned, 64> kShift = {
        7,  12, 17, 22, 7,  12, 17, 22, 7,  12, 17, 22, 7,  12, 17, 22, 5,  9,  14, 20, 5,  9,
        14, 20, 5,  9,  14, 20, 5,  9,  14, 20, 4,  11, 16, 23, 4,  11, 16, 23, 4,  11, 16, 23,
        4,  11, 16, 23, 6,  10, 15, 21, 6,  10, 15, 21, 6,  10, 15, 21, 6,  10, 15, 21};
    static constexpr std::array<std::uint32_t, 64> kK = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613,
        0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193,
        0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d,
        0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed,
        0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122,
        0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa,
        0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244,
        0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb,
        0xeb86d391};
    std::array<std::uint32_t, 4> h = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    const Bytes m = padded(data, 64, 8, false);
    for (std::size_t off = 0; off < m.size(); off += 64) {
        std::array<std::uint32_t, 16> w{};
        for (std::size_t i = 0; i < 16; ++i) {
            w.at(i) = loadLe32(reinterpret_cast<const unsigned char*>(m.data()) + off + 4 * i);
        }
        auto [a, b, c, d] = h;
        for (std::size_t i = 0; i < 64; ++i) {
            std::uint32_t f = 0;
            std::size_t g = 0;
            if (i < 16) {
                f = (b & c) | (~b & d);
                g = i;
            } else if (i < 32) {
                f = (d & b) | (~d & c);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = (3 * i + 5) % 16;
            } else {
                f = c ^ (b | ~d);
                g = (7 * i) % 16;
            }
            const std::uint32_t tmp = d;
            d = c;
            c = b;
            b += rol(a + f + kK.at(i) + w.at(g), kShift.at(i));
            a = tmp;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
    }
    Bytes out;
    for (const auto v : h) {
        putLe32(out, v);
    }
    return out;
}

Bytes sha1(std::string_view data) {
    std::array<std::uint32_t, 5> h = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    const Bytes m = padded(data, 64, 8, true);
    for (std::size_t off = 0; off < m.size(); off += 64) {
        std::array<std::uint32_t, 80> w{};
        for (std::size_t i = 0; i < 16; ++i) {
            w.at(i) = loadBe32(reinterpret_cast<const unsigned char*>(m.data()) + off + 4 * i);
        }
        for (std::size_t i = 16; i < 80; ++i) {
            w.at(i) = rol(w.at(i - 3) ^ w.at(i - 8) ^ w.at(i - 14) ^ w.at(i - 16), 1);
        }
        auto [a, b, c, d, e] = h;
        for (std::size_t i = 0; i < 80; ++i) {
            std::uint32_t f = 0;
            std::uint32_t k = 0;
            if (i < 20) {
                f = (b & c) | (~b & d);
                k = 0x5A827999;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDC;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6;
            }
            const std::uint32_t tmp = rol(a, 5) + f + e + k + w.at(i);
            e = d;
            d = c;
            c = rol(b, 30);
            b = a;
            a = tmp;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    }
    Bytes out;
    for (const auto v : h) {
        putBe32(out, v);
    }
    return out;
}

Bytes sha256(std::string_view data) {
    static constexpr std::array<std::uint32_t, 64> kK = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2};
    std::array<std::uint32_t, 8> h = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const Bytes m = padded(data, 64, 8, true);
    for (std::size_t off = 0; off < m.size(); off += 64) {
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16; ++i) {
            w.at(i) = loadBe32(reinterpret_cast<const unsigned char*>(m.data()) + off + 4 * i);
        }
        for (std::size_t i = 16; i < 64; ++i) {
            const std::uint32_t s0 =
                ror(w.at(i - 15), 7) ^ ror(w.at(i - 15), 18) ^ (w.at(i - 15) >> 3U);
            const std::uint32_t s1 =
                ror(w.at(i - 2), 17) ^ ror(w.at(i - 2), 19) ^ (w.at(i - 2) >> 10U);
            w.at(i) = w.at(i - 16) + s0 + w.at(i - 7) + s1;
        }
        auto v = h;
        for (std::size_t i = 0; i < 64; ++i) {
            const std::uint32_t s1 = ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25);
            const std::uint32_t ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
            const std::uint32_t t1 = v[7] + s1 + ch + kK.at(i) + w.at(i);
            const std::uint32_t s0 = ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22);
            const std::uint32_t maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
            const std::uint32_t t2 = s0 + maj;
            v[7] = v[6];
            v[6] = v[5];
            v[5] = v[4];
            v[4] = v[3] + t1;
            v[3] = v[2];
            v[2] = v[1];
            v[1] = v[0];
            v[0] = t1 + t2;
        }
        for (std::size_t i = 0; i < 8; ++i) {
            h.at(i) += v.at(i);
        }
    }
    Bytes out;
    for (const auto x : h) {
        putBe32(out, x);
    }
    return out;
}

Bytes sha512(std::string_view data) {
    static constexpr std::array<std::uint64_t, 80> kK = {
        0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f, 0xe9b5dba58189dbbc,
        0x3956c25bf348b538, 0x59f111f1b605d019, 0x923f82a4af194f9b, 0xab1c5ed5da6d8118,
        0xd807aa98a3030242, 0x12835b0145706fbe, 0x243185be4ee4b28c, 0x550c7dc3d5ffb4e2,
        0x72be5d74f27b896f, 0x80deb1fe3b1696b1, 0x9bdc06a725c71235, 0xc19bf174cf692694,
        0xe49b69c19ef14ad2, 0xefbe4786384f25e3, 0x0fc19dc68b8cd5b5, 0x240ca1cc77ac9c65,
        0x2de92c6f592b0275, 0x4a7484aa6ea6e483, 0x5cb0a9dcbd41fbd4, 0x76f988da831153b5,
        0x983e5152ee66dfab, 0xa831c66d2db43210, 0xb00327c898fb213f, 0xbf597fc7beef0ee4,
        0xc6e00bf33da88fc2, 0xd5a79147930aa725, 0x06ca6351e003826f, 0x142929670a0e6e70,
        0x27b70a8546d22ffc, 0x2e1b21385c26c926, 0x4d2c6dfc5ac42aed, 0x53380d139d95b3df,
        0x650a73548baf63de, 0x766a0abb3c77b2a8, 0x81c2c92e47edaee6, 0x92722c851482353b,
        0xa2bfe8a14cf10364, 0xa81a664bbc423001, 0xc24b8b70d0f89791, 0xc76c51a30654be30,
        0xd192e819d6ef5218, 0xd69906245565a910, 0xf40e35855771202a, 0x106aa07032bbd1b8,
        0x19a4c116b8d2d0c8, 0x1e376c085141ab53, 0x2748774cdf8eeb99, 0x34b0bcb5e19b48a8,
        0x391c0cb3c5c95a63, 0x4ed8aa4ae3418acb, 0x5b9cca4f7763e373, 0x682e6ff3d6b2b8a3,
        0x748f82ee5defb2fc, 0x78a5636f43172f60, 0x84c87814a1f0ab72, 0x8cc702081a6439ec,
        0x90befffa23631e28, 0xa4506cebde82bde9, 0xbef9a3f7b2c67915, 0xc67178f2e372532b,
        0xca273eceea26619c, 0xd186b8c721c0c207, 0xeada7dd6cde0eb1e, 0xf57d4f7fee6ed178,
        0x06f067aa72176fba, 0x0a637dc5a2c898a6, 0x113f9804bef90dae, 0x1b710b35131c471b,
        0x28db77f523047d84, 0x32caab7b40c72493, 0x3c9ebe0a15c9bebc, 0x431d67c49c100d4c,
        0x4cc5d4becb3e42b6, 0x597f299cfc657e2a, 0x5fcb6fab3ad6faec, 0x6c44198c4a475817};
    std::array<std::uint64_t, 8> h = {0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b,
                                      0xa54ff53a5f1d36f1, 0x510e527fade682d1, 0x9b05688c2b3e6c1f,
                                      0x1f83d9abfb41bd6b, 0x5be0cd19137e2179};
    const Bytes m = padded(data, 128, 16, true);
    for (std::size_t off = 0; off < m.size(); off += 128) {
        std::array<std::uint64_t, 80> w{};
        for (std::size_t i = 0; i < 16; ++i) {
            w.at(i) = loadBe64(reinterpret_cast<const unsigned char*>(m.data()) + off + 8 * i);
        }
        for (std::size_t i = 16; i < 80; ++i) {
            const std::uint64_t a = w.at(i - 15);
            const std::uint64_t b = w.at(i - 2);
            const std::uint64_t s0 = ror(a, 1) ^ ror(a, 8) ^ (a >> 7U);
            const std::uint64_t s1 = ror(b, 19) ^ ror(b, 61) ^ (b >> 6U);
            w.at(i) = w.at(i - 16) + s0 + w.at(i - 7) + s1;
        }
        auto v = h;
        for (std::size_t i = 0; i < 80; ++i) {
            const std::uint64_t s1 = ror(v[4], 14) ^ ror(v[4], 18) ^ ror(v[4], 41);
            const std::uint64_t ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
            const std::uint64_t t1 = v[7] + s1 + ch + kK.at(i) + w.at(i);
            const std::uint64_t s0 = ror(v[0], 28) ^ ror(v[0], 34) ^ ror(v[0], 39);
            const std::uint64_t maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
            const std::uint64_t t2 = s0 + maj;
            v[7] = v[6];
            v[6] = v[5];
            v[5] = v[4];
            v[4] = v[3] + t1;
            v[3] = v[2];
            v[2] = v[1];
            v[1] = v[0];
            v[0] = t1 + t2;
        }
        for (std::size_t i = 0; i < 8; ++i) {
            h.at(i) += v.at(i);
        }
    }
    Bytes out;
    for (const auto x : h) {
        putBe64(out, x);
    }
    return out;
}

std::size_t blockSize(Algorithm a) { return a == Algorithm::Sha512 ? 128 : 64; }

constexpr std::string_view kB64 =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int b64Value(char c) {
    const auto pos = kB64.find(c);
    return pos == std::string_view::npos ? -1 : static_cast<int>(pos);
}

} // namespace

std::string digest(Algorithm algorithm, std::string_view data) {
    switch (algorithm) {
    case Algorithm::Md5:
        return md5(data);
    case Algorithm::Sha1:
        return sha1(data);
    case Algorithm::Sha256:
        return sha256(data);
    case Algorithm::Sha512:
        break;
    }
    return sha512(data);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the order (key, data) is RFC 2104
std::string hmac(Algorithm algorithm, std::string_view key, std::string_view data) {
    const std::size_t block = blockSize(algorithm);
    std::string k = key.size() > block ? digest(algorithm, key) : std::string(key);
    k.resize(block, '\0');
    std::string inner(block, '\0');
    std::string outer(block, '\0');
    for (std::size_t i = 0; i < block; ++i) {
        inner[i] = static_cast<char>(k[i] ^ 0x36);
        outer[i] = static_cast<char>(k[i] ^ 0x5c);
    }
    inner.append(data);
    outer += digest(algorithm, inner);
    return digest(algorithm, outer);
}

std::string toHex(std::string_view bytes) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const char c : bytes) {
        const auto b = static_cast<unsigned char>(c);
        out.push_back(digits[b >> 4U]);
        out.push_back(digits[b & 0x0FU]);
    }
    return out;
}

std::string base64Encode(std::string_view bytes) {
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::size_t n = std::min<std::size_t>(3, bytes.size() - i);
        std::uint32_t v = 0;
        for (std::size_t k = 0; k < 3; ++k) {
            v = (v << 8U) | (k < n ? static_cast<unsigned char>(bytes[i + k]) : 0U);
        }
        for (std::size_t k = 0; k < 4; ++k) {
            out.push_back(k <= n ? kB64[(v >> (18U - 6U * k)) & 0x3FU] : '=');
        }
    }
    return out;
}

std::optional<std::string> base64Decode(std::string_view text) {
    if (text.size() % 4 != 0) {
        return std::nullopt;
    }
    std::string out;
    out.reserve(text.size() / 4 * 3);
    for (std::size_t i = 0; i < text.size(); i += 4) {
        const bool last = i + 4 == text.size();
        std::uint32_t v = 0;
        std::size_t pad = 0;
        for (std::size_t k = 0; k < 4; ++k) {
            const char c = text[i + k];
            int d = 0;
            if (c == '=') {
                if (!last || k < 2) {
                    return std::nullopt;
                }
                ++pad;
            } else {
                d = b64Value(c);
                if (pad > 0 || d < 0) {
                    return std::nullopt; // data after padding, or not a base64 character
                }
            }
            v = (v << 6U) | static_cast<std::uint32_t>(d);
        }
        out.push_back(static_cast<char>((v >> 16U) & 0xFFU));
        if (pad < 2) {
            out.push_back(static_cast<char>((v >> 8U) & 0xFFU));
        }
        if (pad < 1) {
            out.push_back(static_cast<char>(v & 0xFFU));
        }
    }
    return out;
}

} // namespace mr::scripting
