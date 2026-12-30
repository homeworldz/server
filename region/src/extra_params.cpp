#include "homeworldz/extra_params.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace homeworldz::extra_params {
namespace {

double within(double value, double low, double high) {
    return std::isfinite(value) ? std::clamp(value, low, high) : low;
}

std::byte tenths(double value) { return static_cast<std::byte>(std::lround(value * 10.0)); }

void put_float(std::vector<std::byte>& out, double value) {
    const auto bits = std::bit_cast<std::uint32_t>(static_cast<float>(value));
    for (int shift = 0; shift < 32; shift += 8) out.push_back(static_cast<std::byte>(bits >> shift));
}

float get_float(std::span<const std::byte> bytes, std::size_t at) {
    std::uint32_t bits = 0;
    for (std::size_t index = 0; index < 4; ++index)
        bits |= std::to_integer<std::uint32_t>(bytes[at + index]) << (8 * index);
    return std::bit_cast<float>(bits);
}

} // namespace

std::vector<std::byte> pack(const Flexible& value) {
    // The two bits of the softness are the top bits of the tension and drag.
    const auto softness = std::clamp(value.softness, 0, 3);
    std::vector<std::byte> out{
        tenths(within(value.tension, 0, 10)) | static_cast<std::byte>((softness & 2) << 6),
        tenths(within(value.drag, 0, 10)) | static_cast<std::byte>((softness & 1) << 7),
        tenths(within(value.gravity, -10, 10) + 10.0),
        tenths(within(value.wind, 0, 10))};
    for (const auto axis : value.force) put_float(out, std::isfinite(axis) ? std::clamp(axis, -10.0, 10.0) : 0.0);
    return out;
}

std::vector<std::byte> pack(const Light& value) {
    std::vector<std::byte> out;
    for (const auto part : value.color) out.push_back(static_cast<std::byte>(part));
    put_float(out, within(value.radius, 0, 20));
    put_float(out, within(value.cutoff, 0, 180));
    put_float(out, within(value.falloff, 0, 2));
    return out;
}

std::optional<Flexible> read_flexible(std::span<const std::byte> bytes) {
    // The oldest form ends before the force.
    if (bytes.size() != 4 && bytes.size() != 16) return std::nullopt;
    const auto at = [&](std::size_t index) { return std::to_integer<int>(bytes[index]); };
    Flexible value;
    value.softness = ((at(0) >> 6) & 2) | (at(1) >> 7);
    value.tension = (at(0) & 0x7F) / 10.0;
    value.drag = (at(1) & 0x7F) / 10.0;
    value.gravity = at(2) / 10.0 - 10.0;
    value.wind = at(3) / 10.0;
    if (bytes.size() == 16)
        for (std::size_t axis = 0; axis < 3; ++axis) {
            value.force[axis] = get_float(bytes, 4 + axis * 4);
            if (!std::isfinite(value.force[axis])) return std::nullopt;
        }
    return value;
}

std::optional<Light> read_light(std::span<const std::byte> bytes) {
    if (bytes.size() != 16) return std::nullopt;
    Light value;
    for (std::size_t part = 0; part < 4; ++part) value.color[part] = std::to_integer<std::uint8_t>(bytes[part]);
    value.radius = get_float(bytes, 4);
    value.cutoff = get_float(bytes, 8);
    value.falloff = get_float(bytes, 12);
    if (!std::isfinite(value.radius) || !std::isfinite(value.cutoff) || !std::isfinite(value.falloff))
        return std::nullopt;
    return value;
}

std::vector<std::byte>* place_for(scene::Entity& prim, std::uint16_t type) {
    return type == flexible_type ? &prim.flexible : type == light_type ? &prim.light : nullptr;
}

bool well_formed(std::uint16_t type, std::span<const std::byte> bytes) {
    return type == flexible_type ? read_flexible(bytes).has_value() :
        type == light_type && read_light(bytes).has_value();
}

void set_flexible(scene::Entity& prim, const std::optional<Flexible>& value) {
    if (!value) {
        prim.flexible.clear();
        if (prim.path_curve == scene::path_flexible) prim.path_curve = scene::path_line;
        return;
    }
    if (prim.path_curve != scene::path_line && prim.path_curve != scene::path_flexible) return;
    if (prim.plant != 0 || prim.sculpt_type != 0 || !prim.sculpt_id.empty()) return;
    prim.path_curve = scene::path_flexible;
    prim.flexible = pack(*value);
}

} // namespace homeworldz::extra_params
