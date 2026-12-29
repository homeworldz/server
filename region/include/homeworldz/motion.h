#pragma once

#include "homeworldz/scene.h"

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

// What scripts have a physical object doing: the steady forces, targets and
// hovering of the motion functions, and Second Life's vehicle model.
//
// It is all arithmetic on a body's state, so nothing here knows the physics
// engine: each step the region asks how the body's velocities should change and
// gives the engine the answer.
namespace homeworldz::motion {

inline constexpr double gravity = 9.81;

using Rotation = std::array<double, 4>; // x, y, z, w

namespace flag {
inline constexpr std::uint32_t no_deflection_up = 0x001;
inline constexpr std::uint32_t limit_roll_only = 0x002;
inline constexpr std::uint32_t hover_water_only = 0x004;
inline constexpr std::uint32_t hover_terrain_only = 0x008;
inline constexpr std::uint32_t hover_global_height = 0x010;
inline constexpr std::uint32_t hover_up_only = 0x020;
inline constexpr std::uint32_t limit_motor_up = 0x040;
inline constexpr std::uint32_t mouselook_steer = 0x080;
inline constexpr std::uint32_t mouselook_bank = 0x100;
inline constexpr std::uint32_t camera_decoupled = 0x200;
inline constexpr std::uint32_t block_interference = 0x400;
} // namespace flag

// LSL's own numbers for the parameters, which index the arrays below.
enum Param : int {
    linear_friction_timescale = 16,
    angular_friction_timescale = 17,
    linear_motor_direction = 18,
    angular_motor_direction = 19,
    linear_motor_offset = 20,
    hover_height = 24,
    hover_efficiency = 25,
    hover_timescale = 26,
    buoyancy = 27,
    linear_deflection_efficiency = 28,
    linear_deflection_timescale = 29,
    linear_motor_timescale = 30,
    linear_motor_decay_timescale = 31,
    angular_deflection_efficiency = 32,
    angular_deflection_timescale = 33,
    angular_motor_timescale = 34,
    angular_motor_decay_timescale = 35,
    vertical_attraction_efficiency = 36,
    vertical_attraction_timescale = 37,
    banking_efficiency = 38,
    banking_mix = 39,
    banking_timescale = 40,
    reference_frame = 44,
};

struct Vehicle {
    int type{};   // VEHICLE_TYPE_*; 0 for an object that is not a vehicle
    std::uint32_t flags{};
    std::array<scene::Vector3, 5> vectors{};   // parameters 16 to 20
    std::array<double, 17> numbers{};          // parameters 24 to 40
    scene::Vector3 frame;                      // the reference frame, w implied
    // How long ago each motor was last set, which is how far it has decayed.
    double linear_motor_age{};
    double angular_motor_age{};

    double number(Param which) const { return numbers[static_cast<std::size_t>(which) - 24]; }
    const scene::Vector3& vector(Param which) const { return vectors[static_cast<std::size_t>(which) - 16]; }
};

// Makes it a vehicle of a type with that type's published settings, or no
// vehicle at all for type 0. False for a type there is none of.
bool set_type(Vehicle& vehicle, int type);
// Each is false for a parameter that takes no such value. A number given for a
// vector parameter goes to all three of its parts.
bool set_number(Vehicle& vehicle, int which, double value);
bool set_vector(Vehicle& vehicle, int which, scene::Vector3 value);
bool set_rotation(Vehicle& vehicle, int which, scene::Vector3 value);

struct Hover {
    double height{};
    bool water{};       // above the water too, not the ground alone
    double tau{};
    bool repel{};       // llGroundRepel: pushes up only, and only when near
};

struct MoveTarget {
    scene::Vector3 position;
    double tau{};
};

struct TurnTarget {
    Rotation rotation{0.0, 0.0, 0.0, 1.0};
    double tau{};
};

struct Motion {
    Vehicle vehicle;
    scene::Vector3 force;    // region frame, in llGetMass's units
    scene::Vector3 torque;
    double buoyancy{};
    std::optional<Hover> hover;
    std::optional<MoveTarget> move;
    std::optional<TurnTarget> turn;

    bool idle() const;
};

struct Body {
    scene::Vector3 position;
    scene::Vector3 velocity;
    scene::Vector3 spin;
    Rotation rotation{0.0, 0.0, 0.0, 1.0};
    double mass{1.0};        // as llGetMass gives it
    scene::Vector3 size{1.0, 1.0, 1.0};
};

struct Surroundings {
    double ground{};
    double water{};
    double gravity_multiplier{1.0};
    // Where the driver is looking, while in mouselook.
    std::optional<Rotation> mouselook;
};

struct Change {
    scene::Vector3 velocity;
    scene::Vector3 spin;
};

// How a step of this length should change the body's velocities, apart from
// gravity, which the engine applies. Ages the vehicle's motors.
Change drive(Motion& motion, const Body& body, const Surroundings& around, double seconds);

// Text for keeping it with an object, empty when nothing is going on.
std::string encode(const Motion& motion);
Motion decode(std::string_view text);

scene::Vector3 rotate(scene::Vector3 value, const Rotation& rotation);
scene::Vector3 unrotate(scene::Vector3 value, const Rotation& rotation);
// The angular velocity that would turn `from` into `to` the short way in one
// second: an axis times an angle, in the region frame.
scene::Vector3 turn_between(const Rotation& from, const Rotation& to);
Rotation with_w(scene::Vector3 rotation);
// The rotation that turns the region's axes to these three.
Rotation from_axes(scene::Vector3 forward, scene::Vector3 left, scene::Vector3 up);
// The rotation llLookAt asks for: up toward the target, forward below the
// horizon.
Rotation look_along(scene::Vector3 toward, const Rotation& now);

} // namespace homeworldz::motion
