#include "digest.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace homeworldz::script::digest {
namespace {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

u32 rotl(u32 v, int n) { return (v << n) | (v >> (32 - n)); }
u32 rotr(u32 v, int n) { return (v >> n) | (v << (32 - n)); }
u64 rotr(u64 v, int n) { return (v >> n) | (v << (64 - n)); }

// The message with its padding: a 0x80 byte, zeros, and the length in bits in
// the last `length_bytes` of a block, most significant byte first or last.
std::string padded(std::string_view message, std::size_t block, std::size_t length_bytes, bool big_endian) {
    std::string out(message);
    out.push_back(static_cast<char>(0x80));
    while (out.size() % block != block - length_bytes) out.push_back('\0');
    const u64 bits = static_cast<u64>(message.size()) * 8;
    for (std::size_t i = 0; i < length_bytes; ++i) {
        const std::size_t place = big_endian ? length_bytes - 1 - i : i;
        out.push_back(place < 8 ? static_cast<char>((bits >> (8 * place)) & 0xFF) : '\0');
    }
    return out;
}

std::string md5(std::string_view message) {
    static const int shifts[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                   5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                   4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                   6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    static const std::array<u32, 64> k = [] {
        std::array<u32, 64> table{};
        for (int i = 0; i < 64; ++i) {
            table[static_cast<std::size_t>(i)] =
                static_cast<u32>(std::floor(std::fabs(std::sin(static_cast<double>(i + 1))) * 4294967296.0));
        }
        return table;
    }();
    u32 h[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
    const std::string data = padded(message, 64, 8, false);
    for (std::size_t at = 0; at < data.size(); at += 64) {
        u32 m[16];
        for (std::size_t i = 0; i < 16; ++i) {
            const auto* p = reinterpret_cast<const u8*>(data.data() + at + i * 4);
            m[i] = static_cast<u32>(p[0]) | (static_cast<u32>(p[1]) << 8) | (static_cast<u32>(p[2]) << 16) |
                   (static_cast<u32>(p[3]) << 24);
        }
        u32 a = h[0], b = h[1], c = h[2], d = h[3];
        for (u32 i = 0; i < 64; ++i) {
            u32 f = 0;
            u32 g = 0;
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
            f = f + a + k[i] + m[g];
            a = d;
            d = c;
            c = b;
            b = b + rotl(f, shifts[i]);
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
    }
    std::string out;
    for (const u32 word : h) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((word >> (8 * i)) & 0xFF));
    }
    return out;
}

u32 be32(const char* p) {
    const auto* b = reinterpret_cast<const u8*>(p);
    return (static_cast<u32>(b[0]) << 24) | (static_cast<u32>(b[1]) << 16) | (static_cast<u32>(b[2]) << 8) |
           static_cast<u32>(b[3]);
}

template <typename Word>
std::string big_endian_bytes(const Word* words, std::size_t count) {
    std::string out;
    for (std::size_t w = 0; w < count; ++w) {
        for (int i = static_cast<int>(sizeof(Word)) - 1; i >= 0; --i) {
            out.push_back(static_cast<char>((words[w] >> (8 * i)) & 0xFF));
        }
    }
    return out;
}

std::string sha1(std::string_view message) {
    u32 h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    const std::string data = padded(message, 64, 8, true);
    for (std::size_t at = 0; at < data.size(); at += 64) {
        u32 w[80];
        for (std::size_t i = 0; i < 16; ++i) w[i] = be32(data.data() + at + i * 4);
        for (std::size_t i = 16; i < 80; ++i) w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (std::size_t i = 0; i < 80; ++i) {
            u32 f = 0;
            u32 k = 0;
            if (i < 20) {
                f = (b & c) | (~b & d);
                k = 0x5A827999u;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            const u32 t = rotl(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotl(b, 30);
            b = a;
            a = t;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    }
    return big_endian_bytes(h, 5);
}

constexpr u32 k256[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

std::string sha256(std::string_view message, bool is224) {
    u32 h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    if (is224) {
        const u32 start[8] = {0xc1059ed8u, 0x367cd507u, 0x3070dd17u, 0xf70e5939u,
                              0xffc00b31u, 0x68581511u, 0x64f98fa7u, 0xbefa4fa4u};
        std::memcpy(h, start, sizeof h);
    }
    const std::string data = padded(message, 64, 8, true);
    for (std::size_t at = 0; at < data.size(); at += 64) {
        u32 w[64];
        for (std::size_t i = 0; i < 16; ++i) w[i] = be32(data.data() + at + i * 4);
        for (std::size_t i = 16; i < 64; ++i) {
            const u32 s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const u32 s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        u32 v[8];
        std::memcpy(v, h, sizeof v);
        for (std::size_t i = 0; i < 64; ++i) {
            const u32 s1 = rotr(v[4], 6) ^ rotr(v[4], 11) ^ rotr(v[4], 25);
            const u32 ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
            const u32 t1 = v[7] + s1 + ch + k256[i] + w[i];
            const u32 s0 = rotr(v[0], 2) ^ rotr(v[0], 13) ^ rotr(v[0], 22);
            const u32 maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
            const u32 t2 = s0 + maj;
            v[7] = v[6];
            v[6] = v[5];
            v[5] = v[4];
            v[4] = v[3] + t1;
            v[3] = v[2];
            v[2] = v[1];
            v[1] = v[0];
            v[0] = t1 + t2;
        }
        for (std::size_t i = 0; i < 8; ++i) h[i] += v[i];
    }
    return big_endian_bytes(h, is224 ? 7 : 8);
}

constexpr u64 k512[80] = {
    0x428a2f98d728ae22ull, 0x7137449123ef65cdull, 0xb5c0fbcfec4d3b2full, 0xe9b5dba58189dbbcull, 0x3956c25bf348b538ull,
    0x59f111f1b605d019ull, 0x923f82a4af194f9bull, 0xab1c5ed5da6d8118ull, 0xd807aa98a3030242ull, 0x12835b0145706fbeull,
    0x243185be4ee4b28cull, 0x550c7dc3d5ffb4e2ull, 0x72be5d74f27b896full, 0x80deb1fe3b1696b1ull, 0x9bdc06a725c71235ull,
    0xc19bf174cf692694ull, 0xe49b69c19ef14ad2ull, 0xefbe4786384f25e3ull, 0x0fc19dc68b8cd5b5ull, 0x240ca1cc77ac9c65ull,
    0x2de92c6f592b0275ull, 0x4a7484aa6ea6e483ull, 0x5cb0a9dcbd41fbd4ull, 0x76f988da831153b5ull, 0x983e5152ee66dfabull,
    0xa831c66d2db43210ull, 0xb00327c898fb213full, 0xbf597fc7beef0ee4ull, 0xc6e00bf33da88fc2ull, 0xd5a79147930aa725ull,
    0x06ca6351e003826full, 0x142929670a0e6e70ull, 0x27b70a8546d22ffcull, 0x2e1b21385c26c926ull, 0x4d2c6dfc5ac42aedull,
    0x53380d139d95b3dfull, 0x650a73548baf63deull, 0x766a0abb3c77b2a8ull, 0x81c2c92e47edaee6ull, 0x92722c851482353bull,
    0xa2bfe8a14cf10364ull, 0xa81a664bbc423001ull, 0xc24b8b70d0f89791ull, 0xc76c51a30654be30ull, 0xd192e819d6ef5218ull,
    0xd69906245565a910ull, 0xf40e35855771202aull, 0x106aa07032bbd1b8ull, 0x19a4c116b8d2d0c8ull, 0x1e376c085141ab53ull,
    0x2748774cdf8eeb99ull, 0x34b0bcb5e19b48a8ull, 0x391c0cb3c5c95a63ull, 0x4ed8aa4ae3418acbull, 0x5b9cca4f7763e373ull,
    0x682e6ff3d6b2b8a3ull, 0x748f82ee5defb2fcull, 0x78a5636f43172f60ull, 0x84c87814a1f0ab72ull, 0x8cc702081a6439ecull,
    0x90befffa23631e28ull, 0xa4506cebde82bde9ull, 0xbef9a3f7b2c67915ull, 0xc67178f2e372532bull, 0xca273eceea26619cull,
    0xd186b8c721c0c207ull, 0xeada7dd6cde0eb1eull, 0xf57d4f7fee6ed178ull, 0x06f067aa72176fbaull, 0x0a637dc5a2c898a6ull,
    0x113f9804bef90daeull, 0x1b710b35131c471bull, 0x28db77f523047d84ull, 0x32caab7b40c72493ull, 0x3c9ebe0a15c9bebcull,
    0x431d67c49c100d4cull, 0x4cc5d4becb3e42b6ull, 0x597f299cfc657e2aull, 0x5fcb6fab3ad6faecull, 0x6c44198c4a475817ull};

std::string sha512(std::string_view message, bool is384) {
    u64 h[8] = {0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull, 0xa54ff53a5f1d36f1ull,
                0x510e527fade682d1ull, 0x9b05688c2b3e6c1full, 0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull};
    if (is384) {
        const u64 start[8] = {0xcbbb9d5dc1059ed8ull, 0x629a292a367cd507ull, 0x9159015a3070dd17ull, 0x152fecd8f70e5939ull,
                              0x67332667ffc00b31ull, 0x8eb44a8768581511ull, 0xdb0c2e0d64f98fa7ull, 0x47b5481dbefa4fa4ull};
        std::memcpy(h, start, sizeof h);
    }
    const std::string data = padded(message, 128, 16, true);
    for (std::size_t at = 0; at < data.size(); at += 128) {
        u64 w[80];
        for (std::size_t i = 0; i < 16; ++i) {
            w[i] = (static_cast<u64>(be32(data.data() + at + i * 8)) << 32) | be32(data.data() + at + i * 8 + 4);
        }
        for (std::size_t i = 16; i < 80; ++i) {
            const u64 s0 = rotr(w[i - 15], 1) ^ rotr(w[i - 15], 8) ^ (w[i - 15] >> 7);
            const u64 s1 = rotr(w[i - 2], 19) ^ rotr(w[i - 2], 61) ^ (w[i - 2] >> 6);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        u64 v[8];
        std::memcpy(v, h, sizeof v);
        for (std::size_t i = 0; i < 80; ++i) {
            const u64 s1 = rotr(v[4], 14) ^ rotr(v[4], 18) ^ rotr(v[4], 41);
            const u64 ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
            const u64 t1 = v[7] + s1 + ch + k512[i] + w[i];
            const u64 s0 = rotr(v[0], 28) ^ rotr(v[0], 34) ^ rotr(v[0], 39);
            const u64 maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
            const u64 t2 = s0 + maj;
            v[7] = v[6];
            v[6] = v[5];
            v[5] = v[4];
            v[4] = v[3] + t1;
            v[3] = v[2];
            v[2] = v[1];
            v[1] = v[0];
            v[0] = t1 + t2;
        }
        for (std::size_t i = 0; i < 8; ++i) h[i] += v[i];
    }
    return big_endian_bytes(h, is384 ? 6 : 8);
}

std::size_t block_size(Kind kind) { return kind == Kind::SHA384 || kind == Kind::SHA512 ? 128 : 64; }

constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int base64_value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

} // namespace

std::optional<Kind> kind_named(std::string_view name) {
    std::string lowered;
    for (const char c : name) lowered.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c + 0x20) : c);
    if (lowered == "md5") return Kind::MD5;
    if (lowered == "sha1") return Kind::SHA1;
    if (lowered == "sha224") return Kind::SHA224;
    if (lowered == "sha256") return Kind::SHA256;
    if (lowered == "sha384") return Kind::SHA384;
    if (lowered == "sha512") return Kind::SHA512;
    return std::nullopt;
}

std::string hash(Kind kind, std::string_view message) {
    switch (kind) {
    case Kind::MD5:
        return md5(message);
    case Kind::SHA1:
        return sha1(message);
    case Kind::SHA224:
        return sha256(message, true);
    case Kind::SHA256:
        return sha256(message, false);
    case Kind::SHA384:
        return sha512(message, true);
    case Kind::SHA512:
        return sha512(message, false);
    }
    return {};
}

std::string hmac(Kind kind, std::string_view key, std::string_view message) {
    const std::size_t block = block_size(kind);
    std::string k(key);
    if (k.size() > block) k = hash(kind, k);
    k.resize(block, '\0');
    std::string inner(block, '\0');
    std::string outer(block, '\0');
    for (std::size_t i = 0; i < block; ++i) {
        inner[i] = static_cast<char>(k[i] ^ 0x36);
        outer[i] = static_cast<char>(k[i] ^ 0x5c);
    }
    inner.append(message);
    outer.append(hash(kind, inner));
    return hash(kind, outer);
}

std::string hex(std::string_view bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const char c : bytes) {
        const auto b = static_cast<u8>(c);
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 0x0F]);
    }
    return out;
}

std::string base64_encode(std::string_view bytes) {
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::size_t have = bytes.size() - i < 3 ? bytes.size() - i : 3;
        u32 group = 0;
        for (std::size_t k = 0; k < 3; ++k) {
            group = (group << 8) | (k < have ? static_cast<u8>(bytes[i + k]) : 0u);
        }
        out.push_back(alphabet[(group >> 18) & 0x3F]);
        out.push_back(alphabet[(group >> 12) & 0x3F]);
        out.push_back(have > 1 ? alphabet[(group >> 6) & 0x3F] : '=');
        out.push_back(have > 2 ? alphabet[group & 0x3F] : '=');
    }
    return out;
}

std::string base64_decode(std::string_view text) {
    std::string out;
    u32 group = 0;
    int bits = 0;
    for (const char c : text) {
        const int value = base64_value(c);
        if (value < 0) break;
        group = (group << 6) | static_cast<u32>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((group >> bits) & 0xFF));
        }
    }
    return out;
}

} // namespace homeworldz::script::digest
