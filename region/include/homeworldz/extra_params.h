#pragma once

#include "homeworldz/scene.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// A prim's flexible path and its light: the ExtraParams blocks 0x10 and 0x20.
// A prim keeps each as the 16 bytes a viewer reads, which is also how an object
// asset and an archive hold them.
namespace homeworldz::extra_params {

constexpr std::uint16_t flexible_type = 0x10;
constexpr std::uint16_t light_type = 0x20;

struct Flexible {
    int softness{};    // 0 to 3
    double tension{};  // 0 to 10
    double drag{};     // 0 to 10
    double gravity{};  // -10 to 10
    double wind{};     // 0 to 10
    std::array<double, 3> force{};
};

struct Light {
    // Linear red, green and blue, then intensity.
    std::array<std::uint8_t, 4> color{};
    double radius{};   // 0 to 20 m
    double cutoff{};   // 0 to 180; no viewer uses it
    double falloff{};  // 0 to 2
};

// Packing brings values out of range into it. Reading fails on bytes that are not
// the size of a block, or hold something that is not a number.
std::vector<std::byte> pack(const Flexible& value);
std::vector<std::byte> pack(const Light& value);
std::optional<Flexible> read_flexible(std::span<const std::byte> bytes);
std::optional<Light> read_light(std::span<const std::byte> bytes);

// Where a prim keeps a block of this type, or null for one the region does not
// keep. What a viewer or an archive says is kept as it stands, provided it is a
// block at all: whether a prim of that shape can bend is for viewers to decide.
std::vector<std::byte>* place_for(scene::Entity& prim, std::uint16_t type);
bool well_formed(std::uint16_t type, std::span<const std::byte> bytes);

// Makes a prim flexible for a script, or stiff again when given nothing. The
// prim's path is changed with it, as a viewer does for itself. Only a box,
// cylinder or prism can be flexible; anything else is left as it is.
void set_flexible(scene::Entity& prim, const std::optional<Flexible>& value);

} // namespace homeworldz::extra_params
