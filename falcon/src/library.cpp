#include "homeworldz/script/library.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iterator>
#include <limits>
#include <utility>

#include "library_more.h"

namespace homeworldz::script {
namespace {

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }
bool is_digit(char c) { return c >= '0' && c <= '9'; }
char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string fixed(double value, int decimals) {
    if (std::isnan(value)) return "NaN";
    if (std::isinf(value)) return value < 0 ? "-Infinity" : "Infinity";
    char buffer[64]; // the largest float has 39 digits before the point
    const auto end =
        std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::fixed, decimals);
    return std::string(buffer, end.ptr);
}

// ---------------------------------------------------------------------------
// Lists. The functions follow Second Life's rules for indexes: a negative
// index counts from the end, and a range whose start is past its end means
// everything except what lies strictly between the two.

using List = std::vector<Value>;

std::int64_t from_end(std::int32_t index, std::size_t size) {
    return index < 0 ? static_cast<std::int64_t>(index) + static_cast<std::int64_t>(size) : index;
}

// Elements first..last of a list, inclusive, both already inside it.
void append_range(List& out, const List& from, std::int64_t first, std::int64_t last) {
    if (first > last) return;
    out.insert(out.end(), from.begin() + first, from.begin() + last + 1);
}

// The element at an index, or null when the index is outside the list.
const Value* element(const std::vector<Value>& args) {
    const List& list = args[0].items();
    const std::int64_t index = from_end(args[1].integer, list.size());
    if (index < 0 || index >= static_cast<std::int64_t>(list.size())) return nullptr;
    return &list[static_cast<std::size_t>(index)];
}

// Whether two elements are the same value of the same type. An integer is
// not the float beside it, nor a string the key with its text.
bool same_element(const Value& a, const Value& b) {
    if (a.type != b.type) return false;
    switch (a.type) {
    case Type::Integer: return a.integer == b.integer;
    case Type::Float: return a.real() == b.real();
    case Type::String:
    case Type::Key: return a.str == b.str;
    default: return a.components == b.components;
    }
}

Value llGetListLength(const std::vector<Value>& args) {
    return Value::make_integer(static_cast<std::int32_t>(args[0].items().size()));
}

Value llList2Integer(const std::vector<Value>& args) {
    const Value* found = element(args);
    if (found == nullptr) return Value::make_integer(0);
    switch (found->type) {
    case Type::Integer: return *found;
    case Type::Float: return Value::make_integer(float_to_integer(found->real()));
    case Type::String: return Value::make_integer(string_to_integer(found->str));
    default: return Value::make_integer(0);
    }
}

Value llList2Float(const std::vector<Value>& args) {
    const Value* found = element(args);
    if (found == nullptr) return Value::make_float(0.0);
    switch (found->type) {
    case Type::Float: return *found;
    case Type::Integer: return Value::make_float(static_cast<double>(found->integer));
    case Type::String: return Value::make_float(string_to_float(found->str));
    default: return Value::make_float(0.0);
    }
}

Value llList2String(const std::vector<Value>& args) {
    const Value* found = element(args);
    return Value::make_string(found == nullptr ? std::string() : element_string(*found));
}

Value llList2Key(const std::vector<Value>& args) {
    const Value* found = element(args);
    return Value::make_key(found != nullptr && found->is_text() ? found->str : std::string());
}

// TYPE_INTEGER to TYPE_ROTATION, and TYPE_INVALID outside the list.
Value llGetListEntryType(const std::vector<Value>& args) {
    const Value* found = element(args);
    if (found == nullptr) return Value::make_integer(0);
    switch (found->type) {
    case Type::Integer: return Value::make_integer(1);
    case Type::Float: return Value::make_integer(2);
    case Type::String: return Value::make_integer(3);
    case Type::Key: return Value::make_integer(4);
    case Type::Vector: return Value::make_integer(5);
    case Type::Rotation: return Value::make_integer(6);
    default: return Value::make_integer(0);
    }
}

Value llList2List(const std::vector<Value>& args) {
    const List& list = args[0].items();
    const auto size = static_cast<std::int64_t>(list.size());
    std::int64_t first = from_end(args[1].integer, list.size());
    std::int64_t last = from_end(args[2].integer, list.size());
    List out;
    if (first <= last) {
        if (last < 0 || first >= size) return Value::make_list({});
        append_range(out, list, (std::max<std::int64_t>)(first, 0), (std::min)(last, size - 1));
    } else if (first < 0 || last >= size) {
        return args[0];
    } else {
        append_range(out, list, 0, last);
        append_range(out, list, first, size - 1);
    }
    return Value::make_list(std::move(out));
}

Value llDeleteSubList(const std::vector<Value>& args) {
    const List& list = args[0].items();
    const auto size = static_cast<std::int64_t>(list.size());
    const std::int64_t first = from_end(args[1].integer, list.size());
    const std::int64_t last = from_end(args[2].integer, list.size());
    List out;
    if (first <= last) {
        if (last < 0 || first >= size) return args[0];
        append_range(out, list, 0, (std::max<std::int64_t>)(first, 0) - 1);
        append_range(out, list, (std::min)(last, size - 1) + 1, size - 1);
    } else if (first < 0 || last >= size) {
        return Value::make_list({});
    } else {
        // Only what lies strictly between the two is kept.
        append_range(out, list, (std::max<std::int64_t>)(last + 1, 0), (std::min)(first - 1, size - 1));
    }
    return Value::make_list(std::move(out));
}

Value llListInsertList(const std::vector<Value>& args) {
    const List& list = args[0].items();
    const List& added = args[1].items();
    const auto size = static_cast<std::int64_t>(list.size());
    const std::int64_t at =
        std::clamp<std::int64_t>(from_end(args[2].integer, list.size()), 0, size);
    List out;
    append_range(out, list, 0, at - 1);
    out.insert(out.end(), added.begin(), added.end());
    append_range(out, list, at, size - 1);
    return Value::make_list(std::move(out));
}

Value llListReplaceList(const std::vector<Value>& args) {
    const List& list = args[0].items();
    const List& added = args[1].items();
    const auto size = static_cast<std::int64_t>(list.size());
    const std::int64_t first = from_end(args[2].integer, list.size());
    const std::int64_t last = from_end(args[3].integer, list.size());
    List out;
    if (first <= last) {
        append_range(out, list, 0, std::clamp<std::int64_t>(first, 0, size) - 1);
        out.insert(out.end(), added.begin(), added.end());
        append_range(out, list, std::clamp<std::int64_t>(last + 1, 0, size), size - 1);
    } else {
        // The two ends are removed and the new elements follow what is left.
        append_range(out, list, (std::max<std::int64_t>)(last + 1, 0), (std::min)(first - 1, size - 1));
        out.insert(out.end(), added.begin(), added.end());
    }
    return Value::make_list(std::move(out));
}

// Every stride-th element of the range, counted from the start of the list.
Value llList2ListStrided(const std::vector<Value>& args) {
    const List& list = args[0].items();
    const auto size = static_cast<std::int64_t>(list.size());
    const std::int64_t first = from_end(args[1].integer, list.size());
    const std::int64_t last = from_end(args[2].integer, list.size());
    const std::int64_t stride = (std::max<std::int64_t>)(args[3].integer, 1);
    List out;
    const auto take = [&](std::int64_t from, std::int64_t to) {
        from = (std::max<std::int64_t>)(from, 0);
        to = (std::min)(to, size - 1);
        if (from % stride != 0) from += stride - from % stride;
        for (std::int64_t i = from; i <= to; i += stride) out.push_back(list[static_cast<std::size_t>(i)]);
    };
    if (first <= last) {
        take(first, last);
    } else {
        take(0, last);
        take(first, size - 1);
    }
    return Value::make_list(std::move(out));
}

// Where the second list first appears in the first, or -1. An empty list is
// found at 0, which is Second Life's documented behaviour.
Value llListFindList(const std::vector<Value>& args) {
    const List& list = args[0].items();
    const List& wanted = args[1].items();
    if (wanted.empty()) return Value::make_integer(0);
    for (std::size_t at = 0; at + wanted.size() <= list.size(); ++at) {
        bool match = true;
        for (std::size_t k = 0; match && k < wanted.size(); ++k) {
            match = same_element(list[at + k], wanted[k]);
        }
        if (match) return Value::make_integer(static_cast<std::int32_t>(at));
    }
    return Value::make_integer(-1);
}

Value llDumpList2String(const std::vector<Value>& args) {
    std::string out;
    bool first = true;
    for (const Value& item : args[0].items()) {
        if (!first) out += args[1].str;
        first = false;
        out += element_string(item);
    }
    return Value::make_string(std::move(out));
}

// ---------------------------------------------------------------------------
// Vectors and rotations. The arithmetic is done in doubles and each result is
// rounded to the float a script holds, as every other float is.

struct V3 {
    double x, y, z;
};
V3 v3(const Value& value) { return {value.components[0], value.components[1], value.components[2]}; }
Value vec(const V3& v) { return Value::make_vector(v.x, v.y, v.z); }
double dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double mag(const V3& v) { return std::sqrt(dot(v, v)); }
V3 unit(const V3& v) {
    const double m = mag(v);
    return m == 0.0 ? V3{0.0, 0.0, 0.0} : V3{v.x / m, v.y / m, v.z / m};
}
Value number(double v) { return Value::make_float(v); }

Value llVecMag(const std::vector<Value>& args) { return number(mag(v3(args[0]))); }
Value llVecNorm(const std::vector<Value>& args) { return vec(unit(v3(args[0]))); }
Value llVecDist(const std::vector<Value>& args) {
    const V3 a = v3(args[0]), b = v3(args[1]);
    return number(mag({a.x - b.x, a.y - b.y, a.z - b.z}));
}

Value normalized(double x, double y, double z, double s) {
    const double m = std::sqrt(x * x + y * y + z * z + s * s);
    if (m == 0.0) return Value::make_rotation(0.0, 0.0, 0.0, 1.0);
    return Value::make_rotation(x / m, y / m, z / m, s / m);
}

// The angles are applied about Z, then Y, then X.
Value llEuler2Rot(const std::vector<Value>& args) {
    const V3 v = v3(args[0]);
    const double c1 = std::cos(v.x / 2), c2 = std::cos(v.y / 2), c3 = std::cos(v.z / 2);
    const double s1 = std::sin(v.x / 2), s2 = std::sin(v.y / 2), s3 = std::sin(v.z / 2);
    return normalized(s1 * c2 * c3 + c1 * s2 * s3, c1 * s2 * c3 - s1 * c2 * s3, s1 * s2 * c3 + c1 * c2 * s3,
                      c1 * c2 * c3 - s1 * s2 * s3);
}

// llmath's LLQuaternion::getEulerAngles, on the normalized rotation.
Value llRot2Euler(const std::vector<Value>& args) {
    const auto& q = args[0].components;
    const double m = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (m == 0.0) return Value::make_vector(0.0, 0.0, 0.0);
    const double x = q[0] / m, y = q[1] / m, z = q[2] / m, w = q[3] / m;
    const double sx = 2 * (x * w - y * z);
    const double sy = 2 * (y * w + x * z);
    const double ys = w * w - y * y;
    const double xz = x * x - z * z;
    const double cx = ys - xz;
    const double cy = std::sqrt(sx * sx + cx * cx);
    constexpr double half_pi = 1.57079632679489661923;
    if (cy > 0.000436) {
        return Value::make_vector(std::atan2(sx, cx), std::atan2(sy, cy), std::atan2(2 * (z * w - x * y), ys + xz));
    }
    if (sy > 0) return Value::make_vector(0.0, half_pi, 2 * std::atan2(z + x, w + y));
    return Value::make_vector(0.0, -half_pi, 2 * std::atan2(z - x, w - y));
}

// llmath's LLQuaternion(const LLMatrix3&).
Value llAxes2Rot(const std::vector<Value>& args) {
    const V3 fwd = v3(args[0]), left = v3(args[1]), up = v3(args[2]);
    const double tr = fwd.x + left.y + up.z + 1.0;
    if (tr >= 1.0) {
        const double s = 0.5 / std::sqrt(tr);
        return Value::make_rotation((left.z - up.y) * s, (up.x - fwd.z) * s, (fwd.y - left.x) * s, 0.25 / s);
    }
    const double max = left.y > up.z ? left.y : up.z;
    if (max < fwd.x) {
        double s = std::sqrt(fwd.x - (left.y + up.z) + 1.0);
        const double x = s * 0.5;
        s = 0.5 / s;
        return Value::make_rotation(x, (fwd.y + left.x) * s, (up.x + fwd.z) * s, (left.z - up.y) * s);
    }
    if (max == left.y) {
        double s = std::sqrt(left.y - (up.z + fwd.x) + 1.0);
        const double y = s * 0.5;
        s = 0.5 / s;
        return Value::make_rotation((fwd.y + left.x) * s, y, (left.z + up.y) * s, (up.x - fwd.z) * s);
    }
    double s = std::sqrt(up.z - (fwd.x + left.y) + 1.0);
    const double z = s * 0.5;
    s = 0.5 / s;
    return Value::make_rotation((up.x + fwd.z) * s, (left.z + up.y) * s, z, (fwd.y - left.x) * s);
}

Value turned_axis(const std::vector<Value>& args, double x, double y, double z) {
    return vec(unit(v3(rotate_vector(Value::make_vector(x, y, z), args[0]))));
}
Value llRot2Fwd(const std::vector<Value>& args) { return turned_axis(args, 1.0, 0.0, 0.0); }
Value llRot2Left(const std::vector<Value>& args) { return turned_axis(args, 0.0, 1.0, 0.0); }
Value llRot2Up(const std::vector<Value>& args) { return turned_axis(args, 0.0, 0.0, 1.0); }

// The Second Life wiki's reference, which handles parallel and opposite vectors.
Value llRotBetween(const std::vector<Value>& args) {
    const V3 a = v3(args[0]), b = v3(args[1]);
    const double aabb = std::sqrt(dot(a, a) * dot(b, b));
    if (aabb == 0.0) return Value::make_rotation(0.0, 0.0, 0.0, 1.0);
    const double ab = dot(a, b) / aabb;
    const double cx = (a.y * b.z - a.z * b.y) / aabb;
    const double cy = (a.z * b.x - a.x * b.z) / aabb;
    const double cz = (a.x * b.y - a.y * b.x) / aabb;
    const double cc = cx * cx + cy * cy + cz * cz;
    if (cc != 0.0) {
        const double s = ab > -0.707107 ? 1 + ab : cc / (1 + std::sqrt(1 - cc));
        const double m = std::sqrt(cc + s * s);
        return Value::make_rotation(cx / m, cy / m, cz / m, s / m);
    }
    if (ab > 0) return Value::make_rotation(0.0, 0.0, 0.0, 1.0);
    const double m = std::sqrt(a.x * a.x + a.y * a.y);
    if (m != 0.0) return Value::make_rotation(a.y / m, -a.x / m, 0.0, 0.0);
    return Value::make_rotation(1.0, 0.0, 0.0, 0.0);
}

Value llAxisAngle2Rot(const std::vector<Value>& args) {
    const V3 axis = v3(args[0]);
    const double m = mag(axis);
    if (m <= 0.0000001) return Value::make_rotation(0.0, 0.0, 0.0, 1.0);
    const double half = args[1].number() * 0.5;
    const double s = std::sin(half) / m;
    return Value::make_rotation(axis.x * s, axis.y * s, axis.z * s, std::cos(half));
}

// llmath's LLQuaternion::getAngleAxis.
void angle_axis(const Value& q, double& angle, V3& axis) {
    const double v = mag(v3(q));
    if (v <= 0.0000001) {
        angle = 0.0;
        axis = {0.0, 0.0, 1.0};
        return;
    }
    double oomag = 1 / v;
    double w = q.components[3];
    if (w < 0) {
        w = -w;
        oomag = -oomag;
    }
    angle = 2 * std::atan2(v, w);
    axis = {q.components[0] * oomag, q.components[1] * oomag, q.components[2] * oomag};
}
Value llRot2Axis(const std::vector<Value>& args) {
    double angle = 0.0;
    V3 axis{};
    angle_axis(args[0], angle, axis);
    return vec(axis);
}
Value llRot2Angle(const std::vector<Value>& args) {
    double angle = 0.0;
    V3 axis{};
    angle_axis(args[0], angle, axis);
    return number(angle);
}

// The Second Life wiki's reference.
Value llAngleBetween(const std::vector<Value>& args) {
    const Value r = multiply_rotations(args[1], conjugate(args[0]));
    const double s2 = r.components[3] * r.components[3];
    const double v2 = dot(v3(r), v3(r));
    if (s2 < v2) return number(2 * std::acos(std::sqrt(s2 / (s2 + v2))));
    if (v2 != 0.0) return number(2 * std::asin(std::sqrt(v2 / (s2 + v2))));
    return number(0.0);
}

// Closed: compiled bytecode holds these indexes, and library_more.cpp's
// table follows this one. New built-ins go at the end of that table.
constexpr Builtin builtins[] = {
    {"llGetListLength", llGetListLength},
    {"llList2Integer", llList2Integer},
    {"llList2Float", llList2Float},
    {"llList2String", llList2String},
    {"llList2Key", llList2Key},
    {"llGetListEntryType", llGetListEntryType},
    {"llList2List", llList2List},
    {"llDeleteSubList", llDeleteSubList},
    {"llListInsertList", llListInsertList},
    {"llListReplaceList", llListReplaceList},
    {"llList2ListStrided", llList2ListStrided},
    {"llListFindList", llListFindList},
    {"llDumpList2String", llDumpList2String},
    {"llVecMag", llVecMag},
    {"llVecNorm", llVecNorm},
    {"llVecDist", llVecDist},
    {"llEuler2Rot", llEuler2Rot},
    {"llRot2Euler", llRot2Euler},
    {"llAxes2Rot", llAxes2Rot},
    {"llRot2Fwd", llRot2Fwd},
    {"llRot2Left", llRot2Left},
    {"llRot2Up", llRot2Up},
    {"llRotBetween", llRotBetween},
    {"llAxisAngle2Rot", llAxisAngle2Rot},
    {"llRot2Axis", llRot2Axis},
    {"llRot2Angle", llRot2Angle},
    {"llAngleBetween", llAngleBetween},
};

} // namespace

int find_builtin(std::string_view name) {
    for (std::size_t i = 0; i < std::size(builtins); ++i) {
        if (name == builtins[i].name) return static_cast<int>(i);
    }
    for (std::size_t i = 0; i < more_builtin_count; ++i) {
        if (name == more_builtins[i].name) return static_cast<int>(std::size(builtins) + i);
    }
    return -1;
}

const Builtin* builtin_at(std::int32_t index) {
    if (index < 0) return nullptr;
    const auto at = static_cast<std::size_t>(index);
    if (at < std::size(builtins)) return &builtins[at];
    if (at - std::size(builtins) < more_builtin_count) return &more_builtins[at - std::size(builtins)];
    return nullptr;
}

std::string float_to_string(float value) { return fixed(static_cast<double>(value), 6); }

std::int32_t float_to_integer(float value) {
    if (!(value >= -2147483648.0f && value < 2147483648.0f)) return INT32_MIN; // NaN too
    return static_cast<std::int32_t>(value);
}

std::int32_t string_to_integer(const std::string& text) {
    std::size_t i = 0;
    while (i < text.size() && is_space(text[i])) ++i;
    bool negative = false;
    if (i < text.size() && (text[i] == '-' || text[i] == '+')) negative = text[i++] == '-';
    std::uint64_t value = 0;
    const auto add = [&value](std::uint64_t base, std::uint64_t digit) {
        value = value * base + digit;
        if (value > 0xffffffffULL) value = 0xffffffffULL;
    };
    if (i + 1 < text.size() && text[i] == '0' && lower(text[i + 1]) == 'x') {
        for (i += 2; i < text.size(); ++i) {
            const char c = lower(text[i]);
            if (is_digit(c)) add(16, static_cast<std::uint64_t>(c - '0'));
            else if (c >= 'a' && c <= 'f') add(16, static_cast<std::uint64_t>(c - 'a' + 10));
            else break;
        }
    } else {
        for (; i < text.size() && is_digit(text[i]); ++i) add(10, static_cast<std::uint64_t>(text[i] - '0'));
    }
    const auto bits = static_cast<std::uint32_t>(value);
    return static_cast<std::int32_t>(negative ? 0u - bits : bits);
}

namespace {
// The float a string has at `i`, after any spaces; `i` moves past it. `found`
// is false when no number is there.
float float_at(const std::string& text, std::size_t& i, bool& found);
} // namespace

float string_to_float(const std::string& text) {
    std::size_t i = 0;
    bool found = false;
    return float_at(text, i, found);
}

namespace {

// "<a, b, c>" or "<a, b, c, d>" into `out`; false when it is not that.
bool components_of(const std::string& text, double* out, int count) {
    std::size_t i = 0;
    while (i < text.size() && is_space(text[i])) ++i;
    if (i >= text.size() || text[i] != '<') return false;
    ++i;
    for (int k = 0; k < count; ++k) {
        bool found = false;
        out[k] = static_cast<double>(float_at(text, i, found));
        if (!found) return false;
        if (k + 1 < count) {
            while (i < text.size() && is_space(text[i])) ++i;
            if (i >= text.size() || text[i] != ',') return false;
            ++i;
        }
    }
    return true;
}

float float_at(const std::string& text, std::size_t& i, bool& found) {
    while (i < text.size() && is_space(text[i])) ++i;
    bool negative = false;
    if (i < text.size() && (text[i] == '-' || text[i] == '+')) negative = text[i++] == '-';
    const auto starts = [&text, i](const char* word) {
        for (std::size_t k = 0; word[k] != '\0'; ++k) {
            if (i + k >= text.size() || lower(text[i + k]) != word[k]) return false;
        }
        return true;
    };
    float value = 0.0f;
    found = true;
    if (starts("inf")) {
        value = std::numeric_limits<float>::infinity();
        i += 3;
    } else if (starts("nan")) {
        value = std::numeric_limits<float>::quiet_NaN();
        i += 3;
    } else {
        std::size_t end = i;
        while (end < text.size() && is_digit(text[end])) ++end;
        if (end < text.size() && text[end] == '.') {
            ++end;
            while (end < text.size() && is_digit(text[end])) ++end;
        }
        if (end < text.size() && lower(text[end]) == 'e') {
            std::size_t exponent = end + 1;
            if (exponent < text.size() && (text[exponent] == '-' || text[exponent] == '+')) ++exponent;
            if (exponent < text.size() && is_digit(text[exponent])) {
                end = exponent;
                while (end < text.size() && is_digit(text[end])) ++end;
            }
        }
        double parsed = 0.0;
        // from_chars reads no further than a number goes, and reads nothing
        // from a lone "." — which leaves the 0.0 that is wanted.
        found = std::from_chars(text.data() + i, text.data() + end, parsed).ptr != text.data() + i;
        value = static_cast<float>(parsed);
        i = end;
    }
    return negative ? -value : value;
}

} // namespace

Value string_to_vector(const std::string& text) {
    double c[3] = {};
    if (!components_of(text, c, 3)) return Value::make_vector(0.0, 0.0, 0.0);
    return Value::make_vector(c[0], c[1], c[2]);
}

Value string_to_rotation(const std::string& text) {
    double c[4] = {};
    if (!components_of(text, c, 4)) return Value::make_rotation(0.0, 0.0, 0.0, 1.0);
    return Value::make_rotation(c[0], c[1], c[2], c[3]);
}

// llmath's operator*(LLVector3, LLQuaternion).
Value rotate_vector(const Value& vector, const Value& rotation) {
    const double vx = vector.components[0], vy = vector.components[1], vz = vector.components[2];
    const double qx = rotation.components[0], qy = rotation.components[1], qz = rotation.components[2],
                 qs = rotation.components[3];
    const double rw = -qx * vx - qy * vy - qz * vz;
    const double rx = qs * vx + qy * vz - qz * vy;
    const double ry = qs * vy + qz * vx - qx * vz;
    const double rz = qs * vz + qx * vy - qy * vx;
    return Value::make_vector(-rw * qx + rx * qs - ry * qz + rz * qy,
                              -rw * qy + ry * qs - rz * qx + rx * qz,
                              -rw * qz + rz * qs - rx * qy + ry * qx);
}

// llmath's operator*(LLQuaternion, LLQuaternion): a, then b.
Value multiply_rotations(const Value& a, const Value& b) {
    const double ax = a.components[0], ay = a.components[1], az = a.components[2], as = a.components[3];
    const double bx = b.components[0], by = b.components[1], bz = b.components[2], bs = b.components[3];
    return Value::make_rotation(bs * ax + bx * as + by * az - bz * ay,
                                bs * ay + by * as + bz * ax - bx * az,
                                bs * az + bz * as + bx * ay - by * ax,
                                bs * as - bx * ax - by * ay - bz * az);
}

Value conjugate(const Value& rotation) {
    return Value::make_rotation(-rotation.components[0], -rotation.components[1], -rotation.components[2],
                                rotation.components[3]);
}

std::string element_string(const Value& value) {
    switch (value.type) {
    case Type::Integer: return std::to_string(value.integer);
    case Type::Float: return float_to_string(value.real());
    case Type::Vector:
    case Type::Rotation: {
        std::string out = "<";
        const std::size_t count = value.type == Type::Vector ? 3 : 4;
        for (std::size_t i = 0; i < count; ++i) {
            if (i != 0) out += ", ";
            out += fixed(static_cast<double>(static_cast<float>(value.components[i])), 5);
        }
        return out + ">";
    }
    default: return value.str;
    }
}

} // namespace homeworldz::script
