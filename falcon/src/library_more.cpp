// The second part of the built-in library: strings, encodings, digests, list
// sorting and statistics, and the maths functions. library.cpp holds the
// first part and the table both are reached through.

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <iterator>
#include <limits>
#include <random>
#include <regex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "digest.h"
#include "json.h"
#include "homeworldz/script/library.h"
#include "library_more.h"
#include "text.h"

namespace homeworldz::script {
namespace {

using Args = const std::vector<Value>&;

Value integer(std::int64_t v) { return Value::make_integer(static_cast<std::int32_t>(v)); }
Value real(double v) { return Value::make_float(v); }
Value string(std::string v) { return Value::make_string(std::move(v)); }
Value strings(std::vector<std::string> items) {
    std::vector<Value> values;
    values.reserve(items.size());
    for (auto& item : items) values.push_back(Value::make_string(std::move(item)));
    return Value::make_list(std::move(values));
}

// ---------------------------------------------------------------------------
// Strings. An index counts code points, and a negative one counts from the
// end, as Linden Lab defines them.

std::string slice(const std::string& s, const std::vector<std::size_t>& offs, long from, long to) {
    if (from >= to) return {};
    return s.substr(offs[static_cast<std::size_t>(from)],
                    offs[static_cast<std::size_t>(to)] - offs[static_cast<std::size_t>(from)]);
}

Value llStringLength(Args args) { return integer(static_cast<std::int64_t>(text::length(args[0].str))); }

Value llGetSubString(Args args) {
    const std::string& src = args[0].str;
    long start = args[1].integer;
    long end = args[2].integer;
    const auto offs = text::offsets(src);
    const long n = static_cast<long>(offs.size()) - 1;
    if (start < 0) start += n;
    if (end < 0) end += n;
    if (start <= end) {
        if (end < 0 || start >= n) return string({});
        if (end >= n) end = n - 1;
        if (start < 0) start = 0;
        return string(slice(src, offs, start, end + 1));
    }
    // An inverted range is everything outside it.
    if (start < 0 || end >= n) return string(src);
    if (end < 0) return string(start < n ? slice(src, offs, start, n) : std::string());
    if (start < n) return string(slice(src, offs, 0, end + 1) + slice(src, offs, start, n));
    return string(slice(src, offs, 0, end + 1));
}

Value llDeleteSubString(Args args) {
    const std::string& src = args[0].str;
    long start = args[1].integer;
    long end = args[2].integer;
    const auto offs = text::offsets(src);
    const long n = static_cast<long>(offs.size()) - 1;
    if (start < 0) start += n;
    if (end < 0) end += n;
    if (start <= end) {
        if (end < 0 || start >= n) return string(src);
        if (start < 0) start = 0;
        if (end >= n) end = n - 1;
        return string(slice(src, offs, 0, start) + slice(src, offs, end + 1, n));
    }
    // Inverted: the start of the string to `end` and `start` to its end go.
    if (start < 0 || end >= n) return string({});
    return string(slice(src, offs, std::max(end + 1, 0L), std::min(start, n)));
}

Value llInsertString(Args args) {
    const std::string& dest = args[0].str;
    long index = args[1].integer;
    const std::string& src = args[2].str;
    const auto offs = text::offsets(dest);
    const long n = static_cast<long>(offs.size()) - 1;
    if (index < 0) {
        index += n;
        if (index < 0) return string(src + dest);
    }
    if (index >= n) return string(dest + src);
    return string(slice(dest, offs, 0, index) + src + slice(dest, offs, index, n));
}

Value llSubStringIndex(Args args) {
    const std::string& src = args[0].str;
    const std::size_t hit = src.find(args[1].str);
    if (hit == std::string::npos) return integer(-1);
    return integer(static_cast<std::int64_t>(text::length(std::string_view(src).substr(0, hit))));
}

Value llToUpper(Args args) { return string(text::upper(args[0].str)); }
Value llToLower(Args args) { return string(text::lower(args[0].str)); }

// STRING_TRIM_HEAD is 1, STRING_TRIM_TAIL 2, STRING_TRIM both.
Value llStringTrim(Args args) {
    const std::int32_t type = args[1].integer;
    return string(text::trim(args[0].str, (type & 1) != 0, (type & 2) != 0));
}

// A count of 0 replaces every match; a positive one counts from the left and
// a negative one from the right.
Value llReplaceSubString(Args args) {
    const std::string& src = args[0].str;
    const std::string& pattern = args[1].str;
    const std::string& replacement = args[2].str;
    const long count = args[3].integer;
    if (pattern.empty()) return string(src);
    std::vector<std::size_t> hits;
    if (count >= 0) {
        std::size_t pos = 0;
        while (count == 0 || static_cast<long>(hits.size()) < count) {
            const std::size_t hit = src.find(pattern, pos);
            if (hit == std::string::npos) break;
            hits.push_back(hit);
            pos = hit + pattern.size();
        }
    } else {
        std::size_t end = src.size();
        while (static_cast<long>(hits.size()) < -count && end >= pattern.size()) {
            const std::size_t hit = src.rfind(pattern, end - pattern.size());
            if (hit == std::string::npos) break;
            hits.push_back(hit);
            end = hit;
        }
        std::reverse(hits.begin(), hits.end());
    }
    std::string out;
    std::size_t pos = 0;
    for (const std::size_t hit : hits) {
        out.append(src, pos, hit - pos);
        out.append(replacement);
        pos = hit + pattern.size();
    }
    out.append(src, pos, std::string::npos);
    return string(std::move(out));
}

Value llChar(Args args) {
    std::string out;
    if (args[0].integer > 0) text::append(out, static_cast<char32_t>(args[0].integer));
    return string(std::move(out));
}

Value llOrd(Args args) {
    const std::u32string points = text::decode(args[0].str);
    long index = args[1].integer;
    const long n = static_cast<long>(points.size());
    if (index < 0) index += n;
    if (index < 0 || index >= n) return integer(0);
    return integer(static_cast<std::int64_t>(points[static_cast<std::size_t>(index)]));
}

std::vector<std::string> texts_of(const Value& list) {
    std::vector<std::string> out;
    for (const Value& item : list.items()) out.push_back(element_string(item));
    return out;
}

// The first eight separators and the first eight spacers are used, and an
// empty one never matches. Where two match at one place the earlier entry
// wins, separators before spacers.
Value parse_string(Args args, bool keep_nulls) {
    const std::string& src = args[0].str;
    struct Delimiter {
        std::string text;
        bool spacer;
        std::size_t next;
    };
    std::vector<Delimiter> delimiters;
    for (int which = 0; which < 2; ++which) {
        auto entries = texts_of(args[static_cast<std::size_t>(which) + 1]);
        if (entries.size() > 8) entries.resize(8);
        for (auto& entry : entries) {
            if (!entry.empty()) delimiters.push_back({std::move(entry), which == 1, 0});
        }
    }
    for (auto& delimiter : delimiters) delimiter.next = src.find(delimiter.text);
    std::vector<std::string> out;
    std::size_t pos = 0;
    for (;;) {
        std::size_t best = std::string::npos;
        std::size_t best_index = 0;
        for (std::size_t k = 0; k < delimiters.size(); ++k) {
            Delimiter& d = delimiters[k];
            if (d.next != std::string::npos && d.next < pos) d.next = src.find(d.text, pos);
            if (d.next != std::string::npos && d.next < best) {
                best = d.next;
                best_index = k;
            }
        }
        if (best == std::string::npos) break;
        std::string token = src.substr(pos, best - pos);
        if (keep_nulls || !token.empty()) out.push_back(std::move(token));
        if (delimiters[best_index].spacer) out.push_back(delimiters[best_index].text);
        pos = best + delimiters[best_index].text.size();
    }
    std::string rest = src.substr(pos);
    if (keep_nulls || !rest.empty()) out.push_back(std::move(rest));
    return strings(std::move(out));
}

Value llParseString2List(Args args) { return parse_string(args, false); }
Value llParseStringKeepNulls(Args args) { return parse_string(args, true); }

// A comma inside <...> does not split, and each item loses the spaces round it.
Value llCSV2List(Args args) {
    const std::string& src = args[0].str;
    std::vector<std::string> items;
    int depth = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i < src.size(); ++i) {
        const char c = src[i];
        if (c == '<') {
            ++depth;
        } else if (c == '>') {
            if (depth > 0) --depth;
        } else if (c == ',' && depth == 0) {
            items.push_back(text::trim(std::string_view(src).substr(start, i - start), true, true));
            start = i + 1;
        }
    }
    items.push_back(text::trim(std::string_view(src).substr(start), true, true));
    return strings(std::move(items));
}

// Vectors and rotations are written with six decimals here, as floats are.
Value llList2CSV(Args args) {
    std::string out;
    bool first = true;
    for (const Value& item : args[0].items()) {
        if (!first) out += ", ";
        first = false;
        if (item.type == Type::Vector || item.type == Type::Rotation) {
            const std::size_t count = item.type == Type::Vector ? 3 : 4;
            out += '<';
            for (std::size_t i = 0; i < count; ++i) {
                if (i != 0) out += ", ";
                out += float_to_string(static_cast<float>(item.components[i]));
            }
            out += '>';
        } else {
            out += element_string(item);
        }
    }
    return string(std::move(out));
}

bool is_alnum(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

// Every byte that is not a letter or a digit becomes %XX.
Value llEscapeURL(Args args) {
    static const char digits[] = "0123456789ABCDEF";
    std::string out;
    for (const char c : args[0].str) {
        if (is_alnum(c)) {
            out.push_back(c);
        } else {
            const auto byte = static_cast<unsigned char>(c);
            out.push_back('%');
            out.push_back(digits[byte >> 4]);
            out.push_back(digits[byte & 0x0F]);
        }
    }
    return string(std::move(out));
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

Value llUnescapeURL(Args args) {
    const std::string& src = args[0].str;
    std::string out;
    for (std::size_t i = 0; i < src.size(); ++i) {
        if (src[i] == '%' && i + 2 < src.size() && hex_value(src[i + 1]) >= 0 && hex_value(src[i + 2]) >= 0) {
            out.push_back(static_cast<char>(hex_value(src[i + 1]) * 16 + hex_value(src[i + 2])));
            i += 2;
        } else {
            out.push_back(src[i]);
        }
    }
    return string(text::sanitize(out));
}

// ---------------------------------------------------------------------------
// Base64 and digests.

Value llStringToBase64(Args args) { return string(digest::base64_encode(args[0].str)); }
Value llBase64ToString(Args args) { return string(text::sanitize(digest::base64_decode(args[0].str))); }

Value llIntegerToBase64(Args args) {
    const auto v = static_cast<std::uint32_t>(args[0].integer);
    const char bytes[4] = {static_cast<char>(v >> 24), static_cast<char>(v >> 16), static_cast<char>(v >> 8),
                           static_cast<char>(v)};
    return string(digest::base64_encode(std::string_view(bytes, 4)));
}

// The first four bytes the text decodes to, most significant first, with
// zeros for any that are missing. More than eight characters, or one that is
// not Base64, gives 0.
Value llBase64ToInteger(Args args) {
    const std::string& src = args[0].str;
    if (src.size() > 8) return integer(0);
    for (const char c : src) {
        if (!is_alnum(c) && c != '+' && c != '/' && c != '=') return integer(0);
    }
    std::string bytes = digest::base64_decode(src);
    bytes.resize(4, '\0');
    std::uint32_t number = 0;
    for (const char c : bytes) number = (number << 8) | static_cast<unsigned char>(c);
    return Value::make_integer(static_cast<std::int32_t>(number));
}

std::string xored(std::string a, const std::string& b) {
    for (std::size_t i = 0; i < a.size(); ++i) a[i] = static_cast<char>(a[i] ^ b[i % b.size()]);
    return a;
}

Value llXorBase64(Args args) {
    const std::string key = digest::base64_decode(args[1].str);
    if (key.empty()) return string(args[0].str);
    return string(digest::base64_encode(xored(digest::base64_decode(args[0].str), key)));
}

// The older function works on strings, so a NUL ends each input and the result.
Value llXorBase64StringsCorrect(Args args) {
    if (args[0].str.empty() || args[1].str.empty()) return string(args[0].str);
    const auto cut = [](std::string s) {
        const std::size_t nul = s.find('\0');
        if (nul != std::string::npos) s.resize(nul);
        return s;
    };
    const std::string a = cut(digest::base64_decode(args[0].str));
    const std::string b = cut(digest::base64_decode(args[1].str));
    if (b.empty()) return string(args[0].str);
    return string(digest::base64_encode(cut(xored(a, b))));
}

Value llMD5String(Args args) {
    return string(digest::hex(digest::hash(digest::Kind::MD5, args[0].str + ":" + std::to_string(args[1].integer))));
}
Value llSHA1String(Args args) { return string(digest::hex(digest::hash(digest::Kind::SHA1, args[0].str))); }
Value llSHA256String(Args args) { return string(digest::hex(digest::hash(digest::Kind::SHA256, args[0].str))); }

// An algorithm that is not known gives the empty string.
Value llComputeHash(Args args) {
    const auto kind = digest::kind_named(args[1].str);
    return string(kind ? digest::hex(digest::hash(*kind, args[0].str)) : std::string());
}

Value llHMAC(Args args) {
    const auto kind = digest::kind_named(args[2].str);
    return string(kind ? digest::base64_encode(digest::hmac(*kind, args[0].str, args[1].str)) : std::string());
}

// ---------------------------------------------------------------------------
// Lists.

const Value* element_at(Args args) {
    const auto& items = args[0].items();
    std::int64_t index = args[1].integer;
    if (index < 0) index += static_cast<std::int64_t>(items.size());
    if (index < 0 || index >= static_cast<std::int64_t>(items.size())) return nullptr;
    return &items[static_cast<std::size_t>(index)];
}

// A string element is read as a vector or rotation, as InWorldz reads it.
Value llList2Vector(Args args) {
    const Value* item = element_at(args);
    if (item != nullptr && item->type == Type::Vector) return *item;
    if (item != nullptr && item->type == Type::String) return string_to_vector(item->str);
    return Value::make_vector(0.0, 0.0, 0.0);
}

Value llList2Rot(Args args) {
    const Value* item = element_at(args);
    if (item != nullptr && item->type == Type::Rotation) return *item;
    if (item != nullptr && item->type == Type::String) return string_to_rotation(item->str);
    return Value::make_rotation(0.0, 0.0, 0.0, 1.0);
}

// llListSort's order: only two values of one type are ordered. Vectors go by
// length, and rotations not at all.
bool element_less(const Value& a, const Value& b) {
    if (a.type != b.type) return false;
    switch (a.type) {
    case Type::Integer:
        return a.integer < b.integer;
    case Type::Float:
        return a.number() < b.number();
    case Type::String:
    case Type::Key:
        return a.str < b.str;
    case Type::Vector: {
        const auto square = [](const Value& v) {
            return v.components[0] * v.components[0] + v.components[1] * v.components[1] +
                   v.components[2] * v.components[2];
        };
        return square(a) < square(b);
    }
    default:
        return false;
    }
}

// A merge sort that keeps equal blocks in order. Written out because the
// order above is not one std::stable_sort may be given: values of different
// types are simply left where they are relative to each other.
template <typename Less>
void merge_sort(std::vector<std::size_t>& items, Less less) {
    std::vector<std::size_t> other(items.size());
    for (std::size_t width = 1; width < items.size(); width *= 2) {
        for (std::size_t low = 0; low < items.size(); low += 2 * width) {
            const std::size_t mid = std::min(low + width, items.size());
            const std::size_t high = std::min(low + 2 * width, items.size());
            std::size_t a = low, b = mid, k = low;
            while (a < mid && b < high) other[k++] = less(items[b], items[a]) ? items[b++] : items[a++];
            while (a < mid) other[k++] = items[a++];
            while (b < high) other[k++] = items[b++];
        }
        items.swap(other);
    }
}

Value sorted_blocks(const Value& list, std::int64_t stride, std::int64_t key, bool ascending) {
    const auto& items = list.items();
    if (stride < 1) stride = 1;
    const auto size = static_cast<std::int64_t>(items.size());
    if (size == 0 || size % stride != 0 || key < 0 || key >= stride) return list;
    std::vector<std::size_t> blocks(static_cast<std::size_t>(size / stride));
    for (std::size_t b = 0; b < blocks.size(); ++b) blocks[b] = b * static_cast<std::size_t>(stride);
    const auto offset = static_cast<std::size_t>(key);
    merge_sort(blocks, [&](std::size_t x, std::size_t y) {
        return ascending ? element_less(items[x + offset], items[y + offset])
                         : element_less(items[y + offset], items[x + offset]);
    });
    std::vector<Value> out;
    out.reserve(items.size());
    for (const std::size_t first : blocks) {
        out.insert(out.end(), items.begin() + static_cast<std::ptrdiff_t>(first),
                   items.begin() + static_cast<std::ptrdiff_t>(first + static_cast<std::size_t>(stride)));
    }
    return Value::make_list(std::move(out));
}

Value llListSort(Args args) { return sorted_blocks(args[0], args[1].integer, 0, args[2].integer != 0); }

Value llListSortStrided(Args args) {
    std::int64_t stride = args[1].integer < 1 ? 1 : args[1].integer;
    std::int64_t key = args[2].integer;
    if (key < 0) key += stride;
    return sorted_blocks(args[0], stride, key, args[3].integer != 0);
}

std::mt19937_64& generator() {
    thread_local std::mt19937_64 engine{std::random_device{}()};
    return engine;
}

// Blocks of `stride` are shuffled when the length is a whole number of them;
// otherwise the list comes back as it was.
Value llListRandomize(Args args) {
    const auto& items = args[0].items();
    const std::size_t stride = args[1].integer < 1 ? 1 : static_cast<std::size_t>(args[1].integer);
    if (items.empty() || items.size() == stride || items.size() % stride != 0) return args[0];
    std::vector<std::size_t> order(items.size() / stride);
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::shuffle(order.begin(), order.end(), generator());
    std::vector<Value> out;
    out.reserve(items.size());
    for (const std::size_t block : order) {
        const auto first = items.begin() + static_cast<std::ptrdiff_t>(block * stride);
        out.insert(out.end(), first, first + static_cast<std::ptrdiff_t>(stride));
    }
    return Value::make_list(std::move(out));
}

// The integers and floats of the list; anything else in it is passed over.
Value llListStatistics(Args args) {
    std::vector<double> numbers;
    for (const Value& item : args[1].items()) {
        if (item.type == Type::Integer) numbers.push_back(static_cast<double>(item.integer));
        if (item.type == Type::Float) numbers.push_back(item.number());
    }
    const std::int32_t operation = args[0].integer;
    const auto count = static_cast<double>(numbers.size());
    if (operation == 8) return real(count);
    if (numbers.empty()) return real(0.0);
    double sum = 0.0, squares = 0.0;
    double low = numbers[0], high = numbers[0];
    for (const double v : numbers) {
        sum += v;
        squares += v * v;
        low = std::min(low, v);
        high = std::max(high, v);
    }
    switch (operation) {
    case 0:
        return real(high - low);
    case 1:
        return real(low);
    case 2:
        return real(high);
    case 3:
        return real(sum / count);
    case 4: {
        std::sort(numbers.begin(), numbers.end());
        const std::size_t half = numbers.size() / 2;
        return real(numbers.size() % 2 == 1 ? numbers[half] : (numbers[half - 1] + numbers[half]) / 2);
    }
    case 5: {
        if (numbers.size() < 2) return real(0.0);
        const double variance = (squares - sum * sum / count) / (count - 1);
        return real(variance < 0 ? 0.0 : std::sqrt(variance));
    }
    case 6:
        return real(sum);
    case 7:
        return real(squares);
    case 9: {
        double logs = 0.0;
        for (const double v : numbers) {
            if (v <= 0) return real(0.0);
            logs += std::log(v);
        }
        return real(std::exp(logs / count));
    }
    case 100: {
        double inverse = 0.0;
        for (const double v : numbers) {
            if (v == 0) return real(0.0);
            inverse += 1 / v;
        }
        return real(count / inverse);
    }
    default:
        return real(0.0);
    }
}

bool same_value(const Value& a, const Value& b) {
    if (a.type != b.type) return false;
    switch (a.type) {
    case Type::Integer:
        return a.integer == b.integer;
    case Type::Float:
        return a.number() == b.number();
    case Type::String:
    case Type::Key:
        return a.str == b.str;
    default:
        return a.components == b.components;
    }
}

bool matches_at(const std::vector<Value>& items, const std::vector<Value>& test, std::size_t at) {
    if (at + test.size() > items.size()) return false;
    for (std::size_t i = 0; i < test.size(); ++i) {
        if (!same_value(items[at + i], test[i])) return false;
    }
    return true;
}

// The place of the `instance`th match, counting from 0, or from the last
// match backward when it is negative.
Value llListFindListNext(Args args) {
    const auto& items = args[0].items();
    const auto& test = args[1].items();
    std::vector<std::size_t> found;
    for (std::size_t at = 0; at + test.size() <= items.size(); ++at) {
        if (matches_at(items, test, at)) found.push_back(at);
    }
    std::int64_t instance = args[2].integer;
    if (instance < 0) instance += static_cast<std::int64_t>(found.size());
    if (instance < 0 || instance >= static_cast<std::int64_t>(found.size())) return integer(-1);
    return integer(static_cast<std::int64_t>(found[static_cast<std::size_t>(instance)]));
}

// A match is looked for only at every `stride`th place from `start` to `end`.
Value llListFindStrided(Args args) {
    const auto& items = args[0].items();
    const auto& test = args[1].items();
    const auto size = static_cast<std::int64_t>(items.size());
    std::int64_t start = args[2].integer;
    std::int64_t end = args[3].integer;
    const std::int64_t stride = args[4].integer < 1 ? 1 : args[4].integer;
    if (start < 0) start += size;
    if (end < 0) end += size;
    if (start < 0) start = 0;
    if (end >= size) end = size - 1;
    for (std::int64_t at = start; at <= end; at += stride) {
        if (matches_at(items, test, static_cast<std::size_t>(at))) return integer(at);
    }
    return integer(-1);
}

// ---------------------------------------------------------------------------
// Maths.

Value llAbs(Args args) {
    const std::int32_t v = args[0].integer;
    return Value::make_integer(v == std::numeric_limits<std::int32_t>::min() || v >= 0 ? v : -v);
}
Value llFabs(Args args) { return real(std::fabs(args[0].number())); }

// A whole number as an integer, and INT_MIN for one an integer cannot hold.
Value whole(double v) {
    if (v >= -2147483648.0 && v <= 2147483647.0) return Value::make_integer(static_cast<std::int32_t>(v));
    return Value::make_integer(std::numeric_limits<std::int32_t>::min());
}
Value llFloor(Args args) { return whole(std::floor(args[0].number())); }
Value llCeil(Args args) { return whole(std::ceil(args[0].number())); }
// A half goes up, toward positive infinity.
Value llRound(Args args) { return whole(std::floor(args[0].number() + 0.5)); }

Value llSin(Args args) { return real(std::sin(args[0].number())); }
Value llCos(Args args) { return real(std::cos(args[0].number())); }
Value llTan(Args args) { return real(std::tan(args[0].number())); }
Value llAsin(Args args) { return real(std::asin(args[0].number())); }
Value llAcos(Args args) { return real(std::acos(args[0].number())); }
Value llAtan2(Args args) { return real(std::atan2(args[0].number(), args[1].number())); }
// The root of a negative number is NaN, and its logarithm 0.
Value llSqrt(Args args) { return real(std::sqrt(args[0].number())); }
Value llPow(Args args) { return real(std::pow(args[0].number(), args[1].number())); }
Value llLog(Args args) { return real(args[0].number() < 0 ? 0.0 : std::log(args[0].number())); }
Value llLog10(Args args) { return real(args[0].number() < 0 ? 0.0 : std::log10(args[0].number())); }

// The three numbers are read as unsigned and the answer as signed.
Value llModPow(Args args) {
    const auto base = static_cast<std::uint64_t>(static_cast<std::uint32_t>(args[0].integer));
    auto exponent = static_cast<std::uint32_t>(args[1].integer);
    const auto modulus = static_cast<std::uint64_t>(static_cast<std::uint32_t>(args[2].integer));
    if (modulus == 0) return integer(0);
    std::uint64_t result = 1 % modulus;
    std::uint64_t b = base % modulus;
    while (exponent != 0) {
        if ((exponent & 1u) != 0) result = (result * b) % modulus;
        b = (b * b) % modulus;
        exponent >>= 1;
    }
    return Value::make_integer(static_cast<std::int32_t>(static_cast<std::uint32_t>(result)));
}

// From 0 up to, and not including, the magnitude; down to it when negative.
Value llFrand(Args args) {
    const double magnitude = args[0].number();
    const double r = std::uniform_real_distribution<double>(0.0, 1.0)(generator()) * magnitude;
    const Value result = real(r);
    if (result.number() == magnitude && magnitude != 0.0) return real(0.0);
    return result;
}

// ---------------------------------------------------------------------------
// JSON (json.cpp).

Value llList2Json(Args args) { return string(json::from_list(args[0].str, args[1].items())); }
Value llJson2List(Args args) { return Value::make_list(json::to_list(args[0].str)); }
Value llJsonGetValue(Args args) { return string(json::get_value(args[0].str, args[1].items())); }
Value llJsonValueType(Args args) { return string(json::value_type(args[0].str, args[1].items())); }
Value llJsonSetValue(Args args) { return string(json::set_value(args[0].str, args[1].items(), args[2].str)); }

// ---------------------------------------------------------------------------
// InWorldz's extensions, as Halcyon's LSLSystemAPI defines them.

template <typename Number>
Number clamped(Number value, Number low, Number high) {
    if (low == high) return low;
    if (high < low) std::swap(low, high);
    return std::min(high, std::max(value, low));
}
Value iwClampInt(Args args) { return Value::make_integer(clamped(args[0].integer, args[1].integer, args[2].integer)); }
Value iwClampFloat(Args args) { return real(clamped(args[0].number(), args[1].number(), args[2].number())); }

double unit_random() { return std::uniform_real_distribution<double>(0.0, 1.0)(generator()); }
// A whole number from low to high, both included.
std::int64_t random_whole(std::int64_t low, std::int64_t high) {
    return std::uniform_int_distribution<std::int64_t>(low, high)(generator());
}

Value iwFrandRange(Args args) {
    const double a = args[0].number(), b = args[1].number();
    if (a == b) return real(a);
    return real(unit_random() * (std::max(a, b) - std::min(a, b)) + std::min(a, b));
}
Value iwIntRand(Args args) {
    const std::int64_t max = args[0].integer;
    return integer(max < 0 ? -random_whole(0, -max) : random_whole(0, max));
}
Value iwIntRandRange(Args args) {
    const std::int64_t a = args[0].integer, b = args[1].integer;
    return integer(random_whole(std::min(a, b), std::max(a, b)));
}

// The blocks of `stride` in the opposite order; the empty list when the
// list is not a whole number of them.
Value iwReverseList(Args args) {
    const auto& items = args[0].items();
    if (items.size() <= 1) return args[0];
    const std::size_t stride = args[1].integer < 1 ? 1 : static_cast<std::size_t>(args[1].integer);
    if (items.size() % stride != 0) return Value::make_list({});
    std::vector<Value> out;
    out.reserve(items.size());
    for (std::size_t last = items.size(); last > 0; last -= stride) {
        out.insert(out.end(), items.begin() + static_cast<std::ptrdiff_t>(last - stride),
                   items.begin() + static_cast<std::ptrdiff_t>(last));
    }
    return Value::make_list(std::move(out));
}

bool holds(const std::vector<Value>& items, const Value& wanted) {
    return std::any_of(items.begin(), items.end(), [&](const Value& item) { return same_value(item, wanted); });
}

Value iwListRemoveDuplicates(Args args) {
    std::vector<Value> out;
    for (const Value& item : args[0].items()) {
        if (!holds(out, item)) out.push_back(item);
    }
    return Value::make_list(std::move(out));
}

// Mode 0 takes out whole runs equal to `elements`, `count` of them at most
// (0 for all). Any other mode keeps at most `count` of the elements that are
// not among `elements`.
Value iwListRemoveElements(Args args) {
    const auto& items = args[0].items();
    const auto& elements = args[1].items();
    if (items.empty() || elements.empty()) return args[0];
    const std::int64_t count = args[2].integer == 0 ? -1 : args[2].integer;
    std::int64_t counted = 0;
    std::vector<Value> out;
    if (args[3].integer == 0) {
        for (std::size_t i = 0; i < items.size();) {
            if ((count == -1 || counted < count) && matches_at(items, elements, i)) {
                ++counted;
                i += elements.size();
            } else {
                out.push_back(items[i++]);
            }
        }
    } else {
        for (const Value& item : items) {
            if (holds(elements, item) || (count != -1 && counted >= count)) continue;
            out.push_back(item);
            ++counted;
        }
    }
    return Value::make_list(std::move(out));
}

// Whether the list has every one of the elements, or with `any`, one of them.
Value iwListIncludesElements(Args args) {
    const auto& items = args[0].items();
    const auto& elements = args[1].items();
    if (items.empty() || elements.empty()) return integer(0);
    const bool any = args[2].integer == 1;
    for (const Value& wanted : elements) {
        if (holds(items, wanted) == any) return integer(any ? 1 : 0);
    }
    return integer(any ? 0 : 1);
}

// IW_MATCH_EQUAL is -1, IW_MATCH_HEAD 0 and IW_MATCH_TAIL 1. InWorldz never
// gave lists the other kinds of match.
Value iwMatchList(Args args) {
    const auto& a = args[0].items();
    const auto& b = args[1].items();
    const std::int32_t kind = args[2].integer;
    if (kind < -1 || kind > 1) return integer(0);
    if (a.empty() || b.empty()) return integer(a.empty() && b.empty() ? 1 : 0);
    if (kind == -1) return integer(a.size() == b.size() && matches_at(a, b, 0) ? 1 : 0);
    if (a.size() < b.size()) return integer(0);
    return integer(matches_at(a, b, kind == 0 ? 0 : a.size() - b.size()) ? 1 : 0);
}

std::string replaced_all(const std::string& s, const std::string& pattern, const std::string& replacement) {
    if (pattern.empty()) return s;
    std::string out;
    std::size_t pos = 0;
    for (std::size_t hit = s.find(pattern); hit != std::string::npos; hit = s.find(pattern, pos)) {
        out.append(s, pos, hit - pos);
        out.append(replacement);
        pos = hit + pattern.size();
    }
    out.append(s, pos, std::string::npos);
    return out;
}

// "{0}", "{1}" and so on become the list's elements, until one is not there.
Value iwFormatString(Args args) {
    std::string out = args[0].str;
    const auto& values = args[1].items();
    for (std::size_t i = 0; i < values.size() && !out.empty(); ++i) {
        const std::string pattern = "{" + std::to_string(i) + "}";
        if (out.find(pattern) == std::string::npos) break;
        std::string value = element_string(values[i]);
        if (const auto offs = text::offsets(value); offs.size() - 1 > 1024) value.resize(offs[1023]);
        if (!value.empty()) out = replaced_all(out, pattern, value);
        if (text::length(out) > 32768) return string({});
    }
    return string(std::move(out));
}

Value iwSubStringIndex(Args args) {
    std::u32string source = text::decode(args[0].str);
    std::u32string pattern = text::decode(args[1].str);
    const std::int64_t offset = args[2].integer;
    if (offset < 0 || offset > static_cast<std::int64_t>(source.size())) return integer(-1);
    if (args[3].integer == 0) {
        source = text::decode(text::upper(args[0].str));
        pattern = text::decode(text::upper(args[1].str));
    }
    const std::size_t hit = source.find(pattern, static_cast<std::size_t>(offset));
    return integer(hit == std::u32string::npos ? -1 : static_cast<std::int64_t>(hit));
}

// ---------------------------------------------------------------------------
// InWorldz colours and times.

// Hue, saturation and a third part, each 0 to 1, as Halcyon reckons them.
double hue_part(double v1, double v2, double h) {
    if (h < 0) h += 1;
    if (h > 1) h -= 1;
    if (6 * h < 1) return v1 + (v2 - v1) * 6 * h;
    if (2 * h < 1) return v2;
    if (3 * h < 2) return v1 + (v2 - v1) * (2.0 / 3.0 - h) * 6;
    return v1;
}

void rgb_from(std::array<double, 3>& c, int space) {
    const double h = c[0], s = c[1], third = c[2];
    if (s == 0) {
        c = {third, third, third};
        return;
    }
    if (space == 1) {
        const double v2 = third < 0.5 ? third * (1 + s) : (third + s) - s * third;
        const double v1 = 2 * third - v2;
        c = {hue_part(v1, v2, h + 1.0 / 3.0), hue_part(v1, v2, h), hue_part(v1, v2, h - 1.0 / 3.0)};
        return;
    }
    double sixth = h * 6;
    if (sixth == 6) sixth = 0;
    const int i = static_cast<int>(sixth);
    const double v1 = third * (1 - s), v2 = third * (1 - s * (sixth - i)),
                 v3 = third * (1 - s * (1 - (sixth - i)));
    switch (i) {
    case 0: c = {third, v3, v1}; break;
    case 1: c = {v2, third, v1}; break;
    case 2: c = {v1, third, v3}; break;
    case 3: c = {v1, v2, third}; break;
    case 4: c = {v3, v1, third}; break;
    default: c = {third, v1, v2}; break;
    }
}

void rgb_to(std::array<double, 3>& c, int space) {
    const double r = c[0], g = c[1], b = c[2];
    const double low = (std::min)({r, g, b}), high = (std::max)({r, g, b}), spread = high - low;
    double h = 0, s = 0;
    const double third = space == 1 ? (high + low) / 2 : high;
    if (spread != 0) {
        s = space == 2 ? spread / high
            : third < 0.5 ? spread / (high + low) : spread / (2 - high - low);
        const double vr = ((high - r) / 6 + high / 2) / spread, vg = ((high - g) / 6 + high / 2) / spread,
                     vb = ((high - b) / 6 + high / 2) / spread;
        if (r == high) h = vb - vg;
        else if (g == high) h = 1.0 / 3.0 + vr - vb;
        else h = 2.0 / 3.0 + vg - vr;
        if (h < 0) h += 1;
        if (h > 1) h -= 1;
    }
    c = {h, s, third};
}

// IW_COLOR_RGB 0, HSL 1, HSV 2.
Value iwColorConvert(Args args) {
    std::array<double, 3> c{args[0].components[0], args[0].components[1], args[0].components[2]};
    const auto from = args[1].integer, to = args[2].integer;
    if (from != to) {
        if (from == 1 || from == 2) rgb_from(c, from);
        if (to == 1 || to == 2) rgb_to(c, to);
    }
    return Value::make_vector(c[0], c[1], c[2]);
}

// The colours a web page knows by name. Anything else is black.
Value iwNameToColor(Args args) {
    static const std::unordered_map<std::string_view, std::uint32_t> named{
    {"aliceblue", 0xf0f8ff},
    {"antiquewhite", 0xfaebd7},
    {"aqua", 0x00ffff},
    {"aquamarine", 0x7fffd4},
    {"azure", 0xf0ffff},
    {"beige", 0xf5f5dc},
    {"bisque", 0xffe4c4},
    {"black", 0x000000},
    {"blanchedalmond", 0xffebcd},
    {"blue", 0x0000ff},
    {"blueviolet", 0x8a2be2},
    {"brown", 0xa52a2a},
    {"burlywood", 0xdeb887},
    {"cadetblue", 0x5f9ea0},
    {"chartreuse", 0x7fff00},
    {"chocolate", 0xd2691e},
    {"coral", 0xff7f50},
    {"cornflowerblue", 0x6495ed},
    {"cornsilk", 0xfff8dc},
    {"crimson", 0xdc143c},
    {"cyan", 0x00ffff},
    {"darkblue", 0x00008b},
    {"darkcyan", 0x008b8b},
    {"darkgoldenrod", 0xb8860b},
    {"darkgray", 0xa9a9a9},
    {"darkgreen", 0x006400},
    {"darkkhaki", 0xbdb76b},
    {"darkmagenta", 0x8b008b},
    {"darkolivegreen", 0x556b2f},
    {"darkorange", 0xff8c00},
    {"darkorchid", 0x9932cc},
    {"darkred", 0x8b0000},
    {"darksalmon", 0xe9967a},
    {"darkseagreen", 0x8fbc8f},
    {"darkslateblue", 0x483d8b},
    {"darkslategray", 0x2f4f4f},
    {"darkturquoise", 0x00ced1},
    {"darkviolet", 0x9400d3},
    {"deeppink", 0xff1493},
    {"deepskyblue", 0x00bfff},
    {"dimgray", 0x696969},
    {"dodgerblue", 0x1e90ff},
    {"firebrick", 0xb22222},
    {"floralwhite", 0xfffaf0},
    {"forestgreen", 0x228b22},
    {"fuchsia", 0xff00ff},
    {"gainsboro", 0xdcdcdc},
    {"ghostwhite", 0xf8f8ff},
    {"gold", 0xffd700},
    {"goldenrod", 0xdaa520},
    {"gray", 0x808080},
    {"green", 0x008000},
    {"greenyellow", 0xadff2f},
    {"honeydew", 0xf0fff0},
    {"hotpink", 0xff69b4},
    {"indianred", 0xcd5c5c},
    {"indigo", 0x4b0082},
    {"ivory", 0xfffff0},
    {"khaki", 0xf0e68c},
    {"lavender", 0xe6e6fa},
    {"lavenderblush", 0xfff0f5},
    {"lawngreen", 0x7cfc00},
    {"lemonchiffon", 0xfffacd},
    {"lightblue", 0xadd8e6},
    {"lightcoral", 0xf08080},
    {"lightcyan", 0xe0ffff},
    {"lightgoldenrodyellow", 0xfafad2},
    {"lightgray", 0xd3d3d3},
    {"lightgreen", 0x90ee90},
    {"lightpink", 0xffb6c1},
    {"lightsalmon", 0xffa07a},
    {"lightseagreen", 0x20b2aa},
    {"lightskyblue", 0x87cefa},
    {"lightslategray", 0x778899},
    {"lightsteelblue", 0xb0c4de},
    {"lightyellow", 0xffffe0},
    {"lime", 0x00ff00},
    {"limegreen", 0x32cd32},
    {"linen", 0xfaf0e6},
    {"magenta", 0xff00ff},
    {"maroon", 0x800000},
    {"mediumaquamarine", 0x66cdaa},
    {"mediumblue", 0x0000cd},
    {"mediumorchid", 0xba55d3},
    {"mediumpurple", 0x9370db},
    {"mediumseagreen", 0x3cb371},
    {"mediumslateblue", 0x7b68ee},
    {"mediumspringgreen", 0x00fa9a},
    {"mediumturquoise", 0x48d1cc},
    {"mediumvioletred", 0xc71585},
    {"midnightblue", 0x191970},
    {"mintcream", 0xf5fffa},
    {"mistyrose", 0xffe4e1},
    {"moccasin", 0xffe4b5},
    {"navajowhite", 0xffdead},
    {"navy", 0x000080},
    {"oldlace", 0xfdf5e6},
    {"olive", 0x808000},
    {"olivedrab", 0x6b8e23},
    {"orange", 0xffa500},
    {"orangered", 0xff4500},
    {"orchid", 0xda70d6},
    {"palegoldenrod", 0xeee8aa},
    {"palegreen", 0x98fb98},
    {"paleturquoise", 0xafeeee},
    {"palevioletred", 0xdb7093},
    {"papayawhip", 0xffefd5},
    {"peachpuff", 0xffdab9},
    {"peru", 0xcd853f},
    {"pink", 0xffc0cb},
    {"plum", 0xdda0dd},
    {"powderblue", 0xb0e0e6},
    {"purple", 0x800080},
    {"red", 0xff0000},
    {"rosybrown", 0xbc8f8f},
    {"royalblue", 0x4169e1},
    {"saddlebrown", 0x8b4513},
    {"salmon", 0xfa8072},
    {"sandybrown", 0xf4a460},
    {"seagreen", 0x2e8b57},
    {"seashell", 0xfff5ee},
    {"sienna", 0xa0522d},
    {"silver", 0xc0c0c0},
    {"skyblue", 0x87ceeb},
    {"slateblue", 0x6a5acd},
    {"slategray", 0x708090},
    {"snow", 0xfffafa},
    {"springgreen", 0x00ff7f},
    {"steelblue", 0x4682b4},
    {"tan", 0xd2b48c},
    {"teal", 0x008080},
    {"thistle", 0xd8bfd8},
    {"tomato", 0xff6347},
    {"turquoise", 0x40e0d0},
    {"violet", 0xee82ee},
    {"wheat", 0xf5deb3},
    {"white", 0xffffff},
    {"whitesmoke", 0xf5f5f5},
    {"yellow", 0xffff00},
    {"yellowgreen", 0x9acd32},
    };
    std::string wanted;
    for (const char character : args[0].str)
        if (character != ' ')
            wanted += static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    const auto found = named.find(wanted);
    const std::uint32_t rgb = found == named.end() ? 0 : found->second;
    return Value::make_vector(((rgb >> 16) & 0xFF) / 255.0, ((rgb >> 8) & 0xFF) / 255.0, (rgb & 0xFF) / 255.0);
}

std::tm broken_down(std::time_t when, bool local) {
    std::tm parts{};
#ifdef _WIN32
    if (local) localtime_s(&parts, &when);
    else gmtime_s(&parts, &when);
#else
    if (local) localtime_r(&when, &parts);
    else gmtime_r(&when, &parts);
#endif
    return parts;
}

// How far the clock of the machine the region runs on is from UTC, in
// seconds, at a given moment.
std::int64_t local_offset(std::time_t when) {
    const std::tm local = broken_down(when, true), utc = broken_down(when, false);
    const auto days = [](const std::tm& t) { return static_cast<std::int64_t>(t.tm_year) * 366 + t.tm_yday; };
    const std::int64_t day = days(local) == days(utc) ? 0 : days(local) > days(utc) ? 1 : -1;
    return day * 86400 + (local.tm_hour - utc.tm_hour) * 3600 + (local.tm_min - utc.tm_min) * 60 +
           (local.tm_sec - utc.tm_sec);
}

Value iwGetLocalTimeOffset(Args) { return integer(local_offset(std::time(nullptr))); }
Value iwGetLocalTime(Args) {
    const std::time_t now = std::time(nullptr);
    return integer(static_cast<std::int64_t>(now) + local_offset(now));
}

// A time written out by a .NET custom format: runs of y, M, d, H, h, m, s
// and t stand for parts of the date, quotes and a backslash keep text as it
// is, and everything else is copied.
Value iwFormatTime(Args args) {
    static const char* const months[] = {"January", "February", "March", "April", "May", "June", "July",
        "August", "September", "October", "November", "December"};
    static const char* const weekdays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday",
        "Saturday"};
    const std::tm t = broken_down(static_cast<std::time_t>(args[0].integer), args[1].integer == 0);
    const std::string format = args[2].str.empty() ? "yyyy'-'MM'-'dd' 'HH':'mm':'ss" : args[2].str;
    const auto padded = [](int value, std::size_t width) {
        std::string digits = std::to_string(value);
        if (digits.size() < width) digits.insert(0, width - digits.size(), '0');
        return digits;
    };
    std::string written;
    for (std::size_t i = 0; i < format.size();) {
        const char c = format[i];
        if (c == '\\') {
            if (i + 1 < format.size()) written += format[i + 1];
            i += 2;
            continue;
        }
        if (c == '\'' || c == '"') {
            const auto close = format.find(c, i + 1);
            written += format.substr(i + 1, close == std::string::npos ? std::string::npos : close - i - 1);
            i = close == std::string::npos ? format.size() : close + 1;
            continue;
        }
        std::size_t run = 1;
        while (i + run < format.size() && format[i + run] == c) ++run;
        const int hour12 = t.tm_hour % 12 == 0 ? 12 : t.tm_hour % 12;
        switch (c) {
        case 'y':
            written += run <= 2 ? padded((t.tm_year + 1900) % 100, run) : padded(t.tm_year + 1900, run);
            break;
        case 'M':
            written += run >= 4 ? months[t.tm_mon] : run == 3 ? std::string(months[t.tm_mon]).substr(0, 3)
                                                              : padded(t.tm_mon + 1, run);
            break;
        case 'd':
            written += run >= 4 ? weekdays[t.tm_wday] : run == 3 ? std::string(weekdays[t.tm_wday]).substr(0, 3)
                                                                 : padded(t.tm_mday, run);
            break;
        case 'H': written += padded(t.tm_hour, (std::min<std::size_t>)(run, 2)); break;
        case 'h': written += padded(hour12, (std::min<std::size_t>)(run, 2)); break;
        case 'm': written += padded(t.tm_min, (std::min<std::size_t>)(run, 2)); break;
        case 's': written += padded(t.tm_sec, (std::min<std::size_t>)(run, 2)); break;
        case 't': written += run == 1 ? (t.tm_hour < 12 ? "A" : "P") : (t.tm_hour < 12 ? "AM" : "PM"); break;
        default: written.append(run, c); break;
        }
        i += run;
    }
    return string(std::move(written));
}

Value iwReverseString(Args args) {
    std::u32string points = text::decode(args[0].str);
    std::reverse(points.begin(), points.end());
    return string(text::encode(points));
}

Value iwReplaceString(Args args) {
    const std::string& s = args[0].str;
    if (s.empty() || args[1].str.empty() || text::length(args[1].str) > 1024 || text::length(args[2].str) > 1024) {
        return string(s);
    }
    return string(replaced_all(s, args[1].str, args[2].str));
}

Value iwChar2Int(Args args) { return llOrd(args); }

// One UTF-16 unit, as InWorldz made it; half of a surrogate pair is nothing.
Value iwInt2Char(Args args) {
    const std::int32_t code = args[0].integer;
    std::string out;
    if (code > 0 && code <= 0xFFFF && !(code >= 0xD800 && code <= 0xDFFF)) text::append(out, static_cast<char32_t>(code));
    return string(std::move(out));
}

bool is_net_space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
std::string_view net_trimmed(std::string_view s) {
    while (!s.empty() && is_net_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && is_net_space(s.back())) s.remove_suffix(1);
    return s;
}

// .NET's int.TryParse: spaces round it, a sign, and digits that fit.
bool reads_as_integer(std::string_view s) {
    s = net_trimmed(s);
    bool negative = false;
    if (!s.empty() && (s.front() == '+' || s.front() == '-')) {
        negative = s.front() == '-';
        s.remove_prefix(1);
    }
    if (s.empty()) return false;
    std::int64_t value = 0;
    for (const char c : s) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
        if (value > 2147483648LL) return false;
    }
    return negative || value <= 2147483647LL;
}

// .NET's float.TryParse: digits with thousands commas, a fraction, an
// exponent, or the words it writes for the values that are not numbers.
bool reads_as_float(std::string_view s) {
    s = net_trimmed(s);
    bool negative = false;
    if (!s.empty() && (s.front() == '+' || s.front() == '-')) {
        negative = s.front() == '-';
        s.remove_prefix(1);
    }
    if (s == "Infinity" || (s == "NaN" && !negative)) return true;
    std::size_t k = 0;
    bool any = false;
    const auto digit = [&] { return k < s.size() && s[k] >= '0' && s[k] <= '9'; };
    while (digit() || (k < s.size() && s[k] == ',')) {
        any = any || s[k] != ',';
        ++k;
    }
    if (k < s.size() && s[k] == '.') {
        ++k;
        while (digit()) {
            any = true;
            ++k;
        }
    }
    if (!any) return false;
    if (k < s.size() && (s[k] == 'e' || s[k] == 'E')) {
        ++k;
        if (k < s.size() && (s[k] == '+' || s[k] == '-')) ++k;
        if (!digit()) return false;
        while (digit()) ++k;
    }
    return k == s.size();
}

// A UUID as 32 hex digits, with dashes, or with dashes in braces or brackets.
bool reads_as_key(std::string_view s) {
    if (s.size() == 38 && ((s.front() == '{' && s.back() == '}') || (s.front() == '(' && s.back() == ')'))) {
        s = s.substr(1, 36);
    }
    if (s.size() == 32) return std::all_of(s.begin(), s.end(), [](char c) { return hex_value(c) >= 0; });
    if (s.size() != 36) return false;
    for (std::size_t i = 0; i < 36; ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? s[i] != '-' : hex_value(s[i]) < 0) return false;
    }
    return true;
}

// `count` numbers with commas between, the angle brackets passed over.
bool reads_as_components(const std::string& s, std::ptrdiff_t count) {
    if (std::count(s.begin(), s.end(), ',') != count - 1) return false;
    std::string bare;
    for (const char c : s) {
        if (c != '<' && c != '>') bare.push_back(c);
    }
    std::size_t start = 0;
    for (std::size_t i = 0; i <= bare.size(); ++i) {
        if (i != bare.size() && bare[i] != ',') continue;
        if (!reads_as_float(std::string_view(bare).substr(start, i - start))) return false;
        start = i + 1;
    }
    return true;
}

// Whether a string reads as a type (TYPE_INTEGER 1 to TYPE_ROTATION 6), or
// with 0, the first type it reads as, a string being the last resort.
std::int32_t verified_type(const std::string& s, std::int32_t type) {
    switch (type) {
    case 0:
        for (const std::int32_t candidate : {1, 2, 4, 5, 6}) {
            if (verified_type(s, candidate) == 1) return candidate;
        }
        return 3;
    case 1: return reads_as_integer(s) ? 1 : 0;
    case 2: return reads_as_float(s) ? 1 : 0;
    case 3: return 1;
    case 4: return reads_as_key(s) ? 1 : 0;
    case 5: return reads_as_components(s, 3) ? 1 : 0;
    case 6: return reads_as_components(s, 4) ? 1 : 0;
    default: return -1;
    }
}
Value iwVerifyType(Args args) { return integer(verified_type(args[0].str, args[1].integer)); }

// IW_MATCH_INCLUDE is -2, EQUAL -1, HEAD 0, TAIL 1, REGEX 2, COUNT 3 and
// COUNT_REGEX 4. The expressions are ECMAScript's, where InWorldz had
// .NET's; the two agree on ordinary patterns. One that is not well formed
// matches nothing.
Value iwMatchString(Args args) {
    const std::string& s = args[0].str;
    const std::string& pattern = args[1].str;
    const std::int32_t kind = args[2].integer;
    if (s.empty() || pattern.empty()) return integer(kind <= 1 && s.empty() && pattern.empty() ? 1 : 0);
    switch (kind) {
    case -2: return integer(s.find(pattern) != std::string::npos ? 1 : 0);
    case -1: return integer(s == pattern ? 1 : 0);
    case 0: return integer(s.compare(0, pattern.size(), pattern) == 0 ? 1 : 0);
    case 1:
        return integer(s.size() >= pattern.size() &&
                               s.compare(s.size() - pattern.size(), pattern.size(), pattern) == 0
                           ? 1
                           : 0);
    case 3: {
        std::int64_t count = 0;
        for (std::size_t at = s.find(pattern); at != std::string::npos; at = s.find(pattern, at + pattern.size())) ++count;
        return integer(count);
    }
    case 2:
    case 4:
        try {
            const std::regex expression(pattern, std::regex::ECMAScript);
            if (kind == 2) return integer(std::regex_match(s, expression) ? 1 : 0);
            return integer(std::distance(std::sregex_iterator(s.begin(), s.end(), expression), std::sregex_iterator()));
        } catch (const std::regex_error&) {
            return integer(0);
        }
    default: return integer(0);
    }
}

// A key nothing else has: a random UUID, version 4.
Value llGenerateKey(Args) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (int index = 0; index < 32; ++index) {
        auto nibble = static_cast<unsigned>(random_whole(0, 15));
        if (index == 12) nibble = 4;
        if (index == 16) nibble = 8 | (nibble & 3);
        if (index == 8 || index == 12 || index == 16 || index == 20) out.push_back('-');
        out.push_back(digits[nibble]);
    }
    return Value::make_key(std::move(out));
}

// Second Life's llHash: the SDBM hash of the string's characters.
Value llHash(Args args) {
    std::uint32_t hash = 0;
    for (const char32_t point : text::decode(args[0].str))
        hash = static_cast<std::uint32_t>(point) + (hash << 6) + (hash << 16) - hash;
    return Value::make_integer(static_cast<std::int32_t>(hash));
}

// One element out of every `stride` between start and end: the one at
// slice_index within each. The strides are counted from start.
Value llList2ListSlice(Args args) {
    const auto& items = args[0].items();
    const auto size = static_cast<std::int64_t>(items.size());
    std::int64_t start = args[1].integer, end = args[2].integer;
    const std::int64_t stride = args[3].integer < 1 ? 1 : args[3].integer;
    std::int64_t slice = args[4].integer;
    if (start < 0) start += size;
    if (end < 0) end += size;
    if (slice < 0) slice += stride;
    std::vector<Value> out;
    if (start < 0) start = 0;
    if (end >= size) end = size - 1;
    if (slice < 0 || slice >= stride) return Value::make_list({});
    for (std::int64_t at = start; at + slice <= end; at += stride)
        out.push_back(items[static_cast<std::size_t>(at + slice)]);
    return Value::make_list(std::move(out));
}

} // namespace

// ---------------------------------------------------------------------------
// Clocks. The calendar arithmetic is Howard Hinnant's days_from_civil and
// civil_from_days.

namespace {

struct Date {
    std::int64_t year;
    int month;
    int day;
};

Date civil_from_days(std::int64_t days) {
    days += 719468;
    const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const std::int64_t doe = days - era * 146097;
    const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const std::int64_t mp = (5 * doy + 2) / 153;
    const int day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    const int month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    return {yoe + era * 400 + (month <= 2 ? 1 : 0), month, day};
}

std::int64_t days_from_civil(std::int64_t year, int month, int day) {
    year -= month <= 2 ? 1 : 0;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const std::int64_t yoe = year - era * 400;
    const std::int64_t doy = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

std::int64_t floor_div(std::int64_t a, std::int64_t b) { return a / b - ((a % b != 0 && (a < 0) != (b < 0)) ? 1 : 0); }

// The nth Sunday of a month, as days since 1970.
std::int64_t nth_sunday(std::int64_t year, int month, int n) {
    const std::int64_t first = days_from_civil(year, month, 1);
    const std::int64_t weekday = ((first % 7) + 11) % 7; // 0 is Sunday: 1970-01-01 was a Thursday
    return first + (7 - weekday) % 7 + 7 * (n - 1);
}

// Pacific time's offset from UTC: daylight time runs from 02:00 standard on
// the second Sunday of March to 02:00 daylight on the first Sunday of November.
std::int64_t pacific_offset(std::int64_t unix_seconds) {
    const std::int64_t year = civil_from_days(floor_div(unix_seconds, 86400)).year;
    const std::int64_t begins = nth_sunday(year, 3, 2) * 86400 + 10 * 3600;
    const std::int64_t ends = nth_sunday(year, 11, 1) * 86400 + 9 * 3600;
    return unix_seconds >= begins && unix_seconds < ends ? -7 * 3600 : -8 * 3600;
}

std::string padded_number(std::int64_t value, int width) {
    std::string digits = std::to_string(value);
    while (static_cast<int>(digits.size()) < width) digits.insert(digits.begin(), '0');
    return digits;
}

} // namespace

std::string date_text(double unix_time) {
    const Date date = civil_from_days(floor_div(static_cast<std::int64_t>(std::floor(unix_time)), 86400));
    return padded_number(date.year, 4) + "-" + padded_number(date.month, 2) + "-" + padded_number(date.day, 2);
}

std::string timestamp_text(double unix_time) {
    const auto whole = static_cast<std::int64_t>(std::floor(unix_time));
    auto micros = static_cast<std::int64_t>((unix_time - static_cast<double>(whole)) * 1e6);
    micros = std::clamp<std::int64_t>(micros, 0, 999999);
    const std::int64_t seconds = whole - floor_div(whole, 86400) * 86400;
    return date_text(unix_time) + "T" + padded_number(seconds / 3600, 2) + ":" + padded_number((seconds / 60) % 60, 2) +
           ":" + padded_number(seconds % 60, 2) + "." + padded_number(micros, 6) + "Z";
}

double gmt_clock(double unix_time) {
    const auto whole = static_cast<std::int64_t>(std::floor(unix_time));
    return static_cast<double>(whole - floor_div(whole, 86400) * 86400);
}

double wall_clock(double unix_time) {
    const auto whole = static_cast<std::int64_t>(std::floor(unix_time));
    const std::int64_t local = whole + pacific_offset(whole);
    return static_cast<double>(local - floor_div(local, 86400) * 86400);
}

// iwParseString2List: llParseString2List with options, given as pairs of a
// name and a number: "keepnulls" 1 keeps empty pieces, "trimstrings" trims
// each piece (1 its head, 2 its tail, 3 both), "maxsplits" stops after that
// many pieces and gives the rest whole, "capitalize" 1 raises and 2 lowers
// each piece, and "autocast" gives a piece the type it reads as (1 numbers,
// 2 keys, vectors and rotations as well). A spacer that is also a separator
// is a separator.
Value iwParseString2List(Args args) {
    const std::string& src = args[0].str;
    bool keep_nulls = false;
    std::int32_t trim = 0, max_splits = 0, capitalize = 0, autocast = 0;
    const std::vector<Value>& options = args[3].items();
    for (std::size_t i = 0; i + 1 < options.size(); i += 2) {
        if (options[i].type != Type::String) continue;
        const std::string name = text::lower(options[i].str);
        const Value& given = options[i + 1];
        const std::int32_t n = given.type == Type::Integer  ? given.integer
                               : given.type == Type::Float  ? float_to_integer(static_cast<float>(given.number()))
                               : given.type == Type::String ? string_to_integer(given.str)
                                                            : 0;
        if (name == "keepnulls") keep_nulls = n == 1;
        else if (name == "trimstrings") trim = n >= 1 && n <= 3 ? n : 0;
        else if (name == "maxsplits") max_splits = n > 0 ? n : 0;
        else if (name == "capitalize") capitalize = n == 1 || n == 2 ? n : 0;
        else if (name == "autocast") autocast = n == 1 || n == 2 ? n : 0;
    }
    const std::vector<std::string> separators = texts_of(args[1]);
    struct Delimiter {
        std::string text;
        bool spacer;
    };
    std::vector<Delimiter> delimiters;
    for (const std::string& entry : separators) {
        if (!entry.empty()) delimiters.push_back({entry, false});
    }
    for (const std::string& entry : texts_of(args[2])) {
        if (!entry.empty() && std::find(separators.begin(), separators.end(), entry) == separators.end()) {
            delimiters.push_back({entry, true});
        }
    }
    std::vector<Value> out;
    const auto shaped = [&](std::string piece) {
        if (trim != 0) piece = text::trim(piece, (trim & 1) != 0, (trim & 2) != 0);
        if (capitalize == 1) piece = text::upper(piece);
        if (capitalize == 2) piece = text::lower(piece);
        return piece;
    };
    const auto typed = [&](std::string piece) {
        if (autocast != 0 && reads_as_integer(piece)) return integer(string_to_integer(piece));
        if (autocast != 0 && reads_as_float(piece)) return real(string_to_float(piece));
        if (autocast == 2 && reads_as_key(piece)) return Value::make_key(std::move(piece));
        if (autocast == 2 && piece.size() > 1 && piece.front() == '<' && piece.back() == '>') {
            if (reads_as_components(piece, 3)) return string_to_vector(piece);
            if (reads_as_components(piece, 4)) return string_to_rotation(piece);
        }
        return string(std::move(piece));
    };
    std::int32_t pieces = 0;
    std::size_t pos = 0;
    while (max_splits == 0 || pieces < max_splits) {
        std::size_t best = std::string::npos;
        const Delimiter* found = nullptr;
        for (const Delimiter& delimiter : delimiters) {
            const std::size_t at = src.find(delimiter.text, pos);
            if (at != std::string::npos && at < best) {
                best = at;
                found = &delimiter;
            }
        }
        if (!found) break;
        std::string piece = shaped(src.substr(pos, best - pos));
        if (keep_nulls || !piece.empty()) {
            out.push_back(typed(std::move(piece)));
            ++pieces;
        }
        if (found->spacer) out.push_back(string(found->text));
        pos = best + found->text.size();
    }
    std::string rest = pos < src.size() ? src.substr(pos) : std::string{};
    if (max_splits == 0 || pieces < max_splits) rest = shaped(std::move(rest));
    if (keep_nulls || !rest.empty()) out.push_back(typed(std::move(rest)));
    return Value::make_list(std::move(out));
}

// Colour between the linear scale and the sRGB one screens use, a component
// at a time (IEC 61966-2-1).
Value llLinear2sRGB(Args args) {
    const auto curve = [](double c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055; };
    return Value::make_vector(curve(args[0].components[0]), curve(args[0].components[1]),
                              curve(args[0].components[2]));
}
Value llsRGB2Linear(Args args) {
    const auto curve = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
    return Value::make_vector(curve(args[0].components[0]), curve(args[0].components[1]),
                              curve(args[0].components[2]));
}

// Add at the end: compiled bytecode holds these indexes, after library.cpp's.
const Builtin more_builtins[] = {
    {"llStringLength", llStringLength},
    {"llGetSubString", llGetSubString},
    {"llDeleteSubString", llDeleteSubString},
    {"llInsertString", llInsertString},
    {"llSubStringIndex", llSubStringIndex},
    {"llToUpper", llToUpper},
    {"llToLower", llToLower},
    {"llStringTrim", llStringTrim},
    {"llReplaceSubString", llReplaceSubString},
    {"llChar", llChar},
    {"llOrd", llOrd},
    {"llParseString2List", llParseString2List},
    {"llParseStringKeepNulls", llParseStringKeepNulls},
    {"llCSV2List", llCSV2List},
    {"llList2CSV", llList2CSV},
    {"llEscapeURL", llEscapeURL},
    {"llUnescapeURL", llUnescapeURL},
    {"llStringToBase64", llStringToBase64},
    {"llBase64ToString", llBase64ToString},
    {"llIntegerToBase64", llIntegerToBase64},
    {"llBase64ToInteger", llBase64ToInteger},
    {"llXorBase64", llXorBase64},
    {"llXorBase64StringsCorrect", llXorBase64StringsCorrect},
    {"llMD5String", llMD5String},
    {"llSHA1String", llSHA1String},
    {"llSHA256String", llSHA256String},
    {"llComputeHash", llComputeHash},
    {"llHMAC", llHMAC},
    {"llList2Vector", llList2Vector},
    {"llList2Rot", llList2Rot},
    {"llListSort", llListSort},
    {"llListSortStrided", llListSortStrided},
    {"llListRandomize", llListRandomize},
    {"llListStatistics", llListStatistics},
    {"llListFindListNext", llListFindListNext},
    {"llListFindStrided", llListFindStrided},
    {"llAbs", llAbs},
    {"llFabs", llFabs},
    {"llFloor", llFloor},
    {"llCeil", llCeil},
    {"llRound", llRound},
    {"llSin", llSin},
    {"llCos", llCos},
    {"llTan", llTan},
    {"llAsin", llAsin},
    {"llAcos", llAcos},
    {"llAtan2", llAtan2},
    {"llSqrt", llSqrt},
    {"llPow", llPow},
    {"llLog", llLog},
    {"llLog10", llLog10},
    {"llModPow", llModPow},
    {"llFrand", llFrand},
    {"llList2Json", llList2Json},
    {"llJson2List", llJson2List},
    {"llJsonGetValue", llJsonGetValue},
    {"llJsonValueType", llJsonValueType},
    {"llJsonSetValue", llJsonSetValue},
    {"iwClampInt", iwClampInt},
    {"iwClampFloat", iwClampFloat},
    {"iwFrandRange", iwFrandRange},
    {"iwIntRand", iwIntRand},
    {"iwIntRandRange", iwIntRandRange},
    {"iwReverseList", iwReverseList},
    {"iwListRemoveDuplicates", iwListRemoveDuplicates},
    {"iwListRemoveElements", iwListRemoveElements},
    {"iwListIncludesElements", iwListIncludesElements},
    {"iwMatchList", iwMatchList},
    {"iwFormatString", iwFormatString},
    {"iwSubStringIndex", iwSubStringIndex},
    {"iwReverseString", iwReverseString},
    {"iwColorConvert", iwColorConvert},
    {"iwNameToColor", iwNameToColor},
    {"iwFormatTime", iwFormatTime},
    {"iwGetLocalTime", iwGetLocalTime},
    {"iwGetLocalTimeOffset", iwGetLocalTimeOffset},
    {"iwReplaceString", iwReplaceString},
    {"iwChar2Int", iwChar2Int},
    {"iwInt2Char", iwInt2Char},
    {"iwVerifyType", iwVerifyType},
    {"iwMatchString", iwMatchString},
    {"iwSHA256String", llSHA256String},
    {"llGenerateKey", llGenerateKey},
    {"llHash", llHash},
    {"llList2ListSlice", llList2ListSlice},
    // The old name's own faults are not reproduced: it answers as the
    // corrected function does.
    {"llXorBase64Strings", llXorBase64StringsCorrect},
    {"iwParseString2List", iwParseString2List},
    {"llLinear2sRGB", llLinear2sRGB},
    {"llsRGB2Linear", llsRGB2Linear},
};

const std::size_t more_builtin_count = sizeof(more_builtins) / sizeof(more_builtins[0]);

} // namespace homeworldz::script
