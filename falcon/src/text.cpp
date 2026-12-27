#include "text.h"

#include <algorithm>
#include <iterator>

namespace homeworldz::script::text {
namespace {

struct CasePair {
    char32_t from;
    char32_t to;
};

#include "unicode_case.inc"

template <std::size_t N>
char32_t mapped(const CasePair (&table)[N], char32_t c) {
    const auto found = std::lower_bound(std::begin(table), std::end(table), c,
                                        [](const CasePair& pair, char32_t value) { return pair.from < value; });
    return found != std::end(table) && found->from == c ? found->to : c;
}

char32_t to_upper(char32_t c) {
    if (c < 0x80) return c >= U'a' && c <= U'z' ? c - 0x20 : c;
    return mapped(to_upper_pairs, c);
}

char32_t to_lower(char32_t c) {
    if (c < 0x80) return c >= U'A' && c <= U'Z' ? c + 0x20 : c;
    return mapped(to_lower_pairs, c);
}

// Reads the code point at `i` and gives how many bytes it took: 0 when the
// bytes there are not a well-formed sequence.
std::size_t decode_one(std::string_view s, std::size_t i, char32_t& out) {
    const auto lead = static_cast<unsigned char>(s[i]);
    if (lead < 0x80) {
        out = lead;
        return 1;
    }
    std::size_t need = 0;
    char32_t value = 0;
    char32_t least = 0;
    if (lead >= 0xC2 && lead <= 0xDF) {
        need = 1;
        value = lead & 0x1Fu;
        least = 0x80;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        need = 2;
        value = lead & 0x0Fu;
        least = 0x800;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        need = 3;
        value = lead & 0x07u;
        least = 0x10000;
    } else {
        return 0;
    }
    if (i + need >= s.size()) return 0;
    for (std::size_t k = 1; k <= need; ++k) {
        const auto next = static_cast<unsigned char>(s[i + k]);
        if ((next & 0xC0u) != 0x80u) return 0;
        value = (value << 6) | (next & 0x3Fu);
    }
    if (value < least || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) return 0;
    out = value;
    return need + 1;
}

template <typename Convert>
std::string converted(std::string_view utf8, Convert convert) {
    std::string out;
    out.reserve(utf8.size());
    for (const char32_t c : decode(utf8)) append(out, convert(c));
    return out;
}

} // namespace

std::u32string decode(std::string_view utf8) {
    std::u32string out;
    out.reserve(utf8.size());
    std::size_t i = 0;
    while (i < utf8.size()) {
        char32_t c = 0;
        const std::size_t took = decode_one(utf8, i, c);
        if (took == 0) {
            out.push_back(0xFFFD);
            ++i;
        } else {
            out.push_back(c);
            i += took;
        }
    }
    return out;
}

void append(std::string& out, char32_t c) {
    if (c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) c = 0xFFFD;
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (c >> 18)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
}

std::string encode(std::u32string_view code_points) {
    std::string out;
    out.reserve(code_points.size());
    for (const char32_t c : code_points) append(out, c);
    return out;
}

std::vector<std::size_t> offsets(std::string_view utf8) {
    std::vector<std::size_t> out;
    out.reserve(utf8.size() + 1);
    std::size_t i = 0;
    while (i < utf8.size()) {
        out.push_back(i);
        char32_t c = 0;
        const std::size_t took = decode_one(utf8, i, c);
        i += took == 0 ? 1 : took;
    }
    out.push_back(utf8.size());
    return out;
}

std::size_t length(std::string_view utf8) { return offsets(utf8).size() - 1; }

std::string upper(std::string_view utf8) { return converted(utf8, to_upper); }
std::string lower(std::string_view utf8) { return converted(utf8, to_lower); }

bool is_whitespace(char32_t c) {
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

std::string trim(std::string_view utf8, bool head, bool tail) {
    const std::u32string points = decode(utf8);
    const auto starts = offsets(utf8);
    std::size_t first = 0;
    std::size_t last = points.size();
    if (head) {
        while (first < last && is_whitespace(points[first])) ++first;
    }
    if (tail) {
        while (last > first && is_whitespace(points[last - 1])) --last;
    }
    return std::string(utf8.substr(starts[first], starts[last] - starts[first]));
}

std::string sanitize(std::string_view bytes) {
    std::string out;
    out.reserve(bytes.size());
    std::size_t i = 0;
    while (i < bytes.size() && bytes[i] != '\0') {
        char32_t c = 0;
        const std::size_t took = decode_one(bytes, i, c);
        if (took == 0) {
            out.push_back('?');
            ++i;
        } else {
            out.append(bytes.substr(i, took));
            i += took;
        }
    }
    return out;
}

} // namespace homeworldz::script::text
