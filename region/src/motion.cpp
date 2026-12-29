#include "homeworldz/motion.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <sstream>

namespace homeworldz::motion {
namespace {

using scene::Vector3;

// Second Life's own limits, from the vehicle tutorial and parameter pages.
constexpr double least_timescale = 0.1;
constexpr double longest_motor_decay = 120.0;
constexpr double hover_off_from = 300.0;
constexpr double attraction_off_above = 500.0;
constexpr double timescale_off_from = 1000.0;
constexpr double fastest_linear_motor = 30.0;
constexpr double fastest_angular_motor = 4.0 * std::numbers::pi;
constexpr double furthest_move_target = 65.0;

Vector3 operator+(Vector3 a, Vector3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vector3 operator-(Vector3 a, Vector3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vector3 operator*(Vector3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
Vector3& operator+=(Vector3& a, Vector3 b) { return a = a + b; }
double dot(Vector3 a, Vector3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double length(Vector3 a) { return std::sqrt(dot(a, a)); }
Vector3 cross(Vector3 a, Vector3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Rotation multiply(const Rotation& a, const Rotation& b) { // b first, then a
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
            a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
            a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}
Vector3 limit(Vector3 value, double most) {
    const double size = length(value);
    return size > most ? value * (most / size) : value;
}

// A damped spring over one step, solved for the end of the step so that it is
// steady however stiff it is. Returns the new speed toward zero error.
double spring(double error, double speed, double frequency, double damping, double seconds) {
    const double stiffness = frequency * frequency;
    return (speed + seconds * stiffness * error) /
           (1.0 + 2.0 * damping * frequency * seconds + stiffness * seconds * seconds);
}

// The part of a difference closed in one step at a timescale.
double part(double seconds, double timescale) {
    return timescale >= timescale_off_from ? 0.0 : 1.0 - std::exp(-seconds / (std::max)(timescale, least_timescale));
}

Change drive_vehicle(Vehicle& vehicle, const Body& body, const Surroundings& around, double seconds,
                     double& lift) {
    const Rotation facing = multiply(body.rotation, with_w(vehicle.frame));
    const Vector3 local_velocity = unrotate(body.velocity, facing);
    const Vector3 local_spin = unrotate(body.spin, facing);
    const auto has = [&](std::uint32_t which) { return (vehicle.flags & which) != 0; };
    Change change;

    // The linear motor closes on its velocity, and its hold fades from the
    // moment it was set.
    {
        const double grip = part(seconds, vehicle.number(linear_motor_timescale)) *
            std::exp(-vehicle.linear_motor_age / (std::max)(vehicle.number(linear_motor_decay_timescale), least_timescale));
        const Vector3 push = (vehicle.vector(linear_motor_direction) - local_velocity) * grip;
        Vector3 world = rotate(push, facing);
        if (has(flag::limit_motor_up)) world.z = (std::min)(world.z, 0.0);
        change.velocity += world;
        const Vector3 offset = vehicle.vector(linear_motor_offset);
        if (dot(offset, offset) > 0.0) {
            // Pushing off centre turns it as well, by what a box its size
            // resists.
            const double gyration = (std::max)(dot(body.size, body.size) / 12.0, 0.01);
            change.spin += cross(rotate(offset, facing), world) * (1.0 / gyration);
        }
        vehicle.linear_motor_age += seconds;
    }

    // Friction, each axis at its own rate.
    {
        const auto& scales = vehicle.vector(linear_friction_timescale);
        change.velocity += rotate({-local_velocity.x * part(seconds, scales.x),
                                   -local_velocity.y * part(seconds, scales.y),
                                   -local_velocity.z * part(seconds, scales.z)}, facing);
        const auto& turning = vehicle.vector(angular_friction_timescale);
        change.spin += rotate({-local_spin.x * part(seconds, turning.x),
                               -local_spin.y * part(seconds, turning.y),
                               -local_spin.z * part(seconds, turning.z)}, facing);
    }

    // Hovering, and buoyancy, which a hover that only pushes up leaves behind
    // once the vehicle is above its height.
    {
        double support = vehicle.number(buoyancy);
        if (vehicle.number(hover_timescale) < hover_off_from) {
            double base = (std::max)(around.ground, around.water);
            if (has(flag::hover_water_only)) base = around.water;
            if (has(flag::hover_terrain_only)) base = around.ground;
            if (has(flag::hover_global_height)) base = 0.0;
            const double error = base + vehicle.number(hover_height) - body.position.z;
            if (error >= 0.0 || !has(flag::hover_up_only)) {
                const double speed = spring(error, body.velocity.z,
                    1.0 / (std::max)(vehicle.number(hover_timescale), least_timescale),
                    vehicle.number(hover_efficiency), seconds);
                change.velocity.z += speed - body.velocity.z;
                support = 1.0;
            } else {
                support = 0.0;
            }
        }
        lift = support;
    }

    // Linear deflection turns the way it is moving toward the way it faces.
    {
        Vector3 moving = body.velocity;
        if (has(flag::no_deflection_up)) moving.z = 0.0;
        const double share = vehicle.number(linear_deflection_efficiency) *
            part(seconds, vehicle.number(linear_deflection_timescale));
        const double speed = length(moving);
        if (share > 0.0 && speed > 0.01) {
            const double way = local_velocity.x < 0.0 ? -1.0 : 1.0;
            Vector3 turned = (rotate({way * speed, 0.0, 0.0}, facing) - moving) * share;
            if (has(flag::no_deflection_up)) turned.z = 0.0;
            change.velocity += turned;
        }
    }

    // Angular deflection turns the way it faces toward the way it is moving.
    {
        const double timescale = vehicle.number(angular_deflection_timescale);
        const double share = vehicle.number(angular_deflection_efficiency) * part(seconds, timescale);
        const double speed = length(local_velocity);
        if (share > 0.0 && speed > 0.2) {
            // Backing up is not a reason to turn round.
            const double way = local_velocity.x < 0.0 ? -1.0 : 1.0;
            const Vector3 heading = local_velocity * (way / speed);
            const double angle = std::acos(std::clamp(heading.x, -1.0, 1.0));
            const Vector3 axis{0.0, -heading.z, heading.y};
            const double size = length(axis);
            const Vector3 wanted = size > 1e-6
                ? axis * (angle / size / (std::max)(timescale, least_timescale)) : Vector3{};
            change.spin += rotate({0.0, (wanted.y - local_spin.y) * share, (wanted.z - local_spin.z) * share}, facing);
        }
    }

    // The angular motor, which in mouselook steers toward where the driver
    // looks and no faster than it is set.
    {
        Vector3 target = vehicle.vector(angular_motor_direction);
        if (around.mouselook && (has(flag::mouselook_steer) || has(flag::mouselook_bank))) {
            const Vector3 look = unrotate(rotate({1.0, 0.0, 0.0}, *around.mouselook), facing);
            const double yaw = std::clamp(std::atan2(look.y, look.x) * 2.0 / std::numbers::pi, -1.0, 1.0);
            const double pitch = std::clamp(-look.z, -1.0, 1.0);
            if (has(flag::mouselook_bank)) target = {-yaw * std::abs(target.x), target.y, target.z};
            else target = {target.x, pitch * std::abs(target.y), yaw * std::abs(target.z)};
            vehicle.angular_motor_age = 0.0;
        }
        const double grip = part(seconds, vehicle.number(angular_motor_timescale)) *
            std::exp(-vehicle.angular_motor_age / (std::max)(vehicle.number(angular_motor_decay_timescale), least_timescale));
        change.spin += rotate((target - local_spin) * grip, facing);
        vehicle.angular_motor_age += seconds;
    }

    // The vertical attractor stands it up, and banking, which needs the
    // attractor, turns it by how far it leans.
    if (const double timescale = vehicle.number(vertical_attraction_timescale); timescale <= attraction_off_above) {
        const Vector3 up = unrotate({0.0, 0.0, 1.0}, facing);
        const double frequency = 1.0 / (std::max)(timescale, least_timescale);
        const double damping = vehicle.number(vertical_attraction_efficiency);
        Vector3 righting;   // the turn that would stand it up
        if (has(flag::limit_roll_only)) {
            // Roll alone, and less of it as the nose points up or down, where
            // roll stops meaning anything.
            righting.x = -std::atan2(up.y, up.z) * std::hypot(up.y, up.z);
        } else {
            const double lean = std::hypot(up.x, up.y);
            const double angle = std::atan2(lean, up.z);
            if (lean > 1e-6) righting = {-up.y / lean * angle, up.x / lean * angle, 0.0};
            else if (up.z < 0.0) righting.x = std::numbers::pi;
        }
        Vector3 turn;
        turn.x = spring(righting.x, local_spin.x, frequency, damping, seconds) - local_spin.x;
        if (!has(flag::limit_roll_only))
            turn.y = spring(righting.y, local_spin.y, frequency, damping, seconds) - local_spin.y;
        change.spin += rotate(turn, facing);

        const double efficiency = vehicle.number(banking_efficiency);
        if (efficiency != 0.0) {
            const double mix = vehicle.number(banking_mix);
            const double pace = std::clamp(std::abs(local_velocity.x) / 10.0, 0.0, 1.0);
            // Leaning right turns it right when the efficiency is positive.
            const double wanted = -up.y * efficiency * (1.0 - mix + mix * pace) * std::numbers::pi;
            const double share = part(seconds, vehicle.number(banking_timescale));
            change.spin.z += wanted * share;
        }
    }
    return change;
}

} // namespace

Rotation with_w(Vector3 rotation) {
    const double rest = 1.0 - dot(rotation, rotation);
    return {rotation.x, rotation.y, rotation.z, std::sqrt((std::max)(rest, 0.0))};
}

Vector3 rotate(Vector3 value, const Rotation& rotation) {
    const Vector3 axis{rotation[0], rotation[1], rotation[2]};
    const Vector3 twice = cross(axis, value) * 2.0;
    return value + twice * rotation[3] + cross(axis, twice);
}

Vector3 unrotate(Vector3 value, const Rotation& rotation) {
    return rotate(value, {-rotation[0], -rotation[1], -rotation[2], rotation[3]});
}

Vector3 turn_between(const Rotation& from, const Rotation& to) {
    Rotation turn = multiply(to, {-from[0], -from[1], -from[2], from[3]});
    if (turn[3] < 0.0) for (auto& part_of : turn) part_of = -part_of;
    const Vector3 axis{turn[0], turn[1], turn[2]};
    const double size = length(axis);
    if (size < 1e-9) return {};
    return axis * (2.0 * std::atan2(size, turn[3]) / size);
}

Rotation from_axes(Vector3 forward, Vector3 left, Vector3 up) {
    // Whichever part is largest is found first, so nothing is divided by a
    // small number.
    const double trace = forward.x + left.y + up.z;
    Rotation r{};
    if (trace > 0.0) {
        const double s = 2.0 * std::sqrt(trace + 1.0);
        r = {(left.z - up.y) / s, (up.x - forward.z) / s, (forward.y - left.x) / s, 0.25 * s};
    } else if (forward.x > left.y && forward.x > up.z) {
        const double s = 2.0 * std::sqrt((std::max)(1.0 + forward.x - left.y - up.z, 1e-12));
        r = {0.25 * s, (left.x + forward.y) / s, (up.x + forward.z) / s, (left.z - up.y) / s};
    } else if (left.y > up.z) {
        const double s = 2.0 * std::sqrt((std::max)(1.0 + left.y - forward.x - up.z, 1e-12));
        r = {(left.x + forward.y) / s, 0.25 * s, (up.y + left.z) / s, (up.x - forward.z) / s};
    } else {
        const double s = 2.0 * std::sqrt((std::max)(1.0 + up.z - forward.x - left.y, 1e-12));
        r = {(up.x + forward.z) / s, (up.y + left.z) / s, 0.25 * s, (forward.y - left.x) / s};
    }
    const double size = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2] + r[3] * r[3]);
    if (!(size > 1e-9)) return {0.0, 0.0, 0.0, 1.0};
    for (auto& value : r) value /= r[3] < 0.0 ? -size : size;
    return r;
}

Rotation look_along(Vector3 toward, const Rotation& now) {
    const double distance = length(toward);
    if (!(distance > 1e-6)) return now;
    const Vector3 up = toward * (1.0 / distance);
    Vector3 forward = Vector3{0.0, 0.0, -1.0} - up * -up.z;
    if (length(forward) < 1e-3) {
        // Straight up or down has no below the horizon: turn as little as may be.
        const Vector3 ahead = rotate({1.0, 0.0, 0.0}, now);
        forward = ahead - up * dot(ahead, up);
        if (length(forward) < 1e-3) forward = rotate({0.0, 1.0, 0.0}, now);
    }
    forward = forward * (1.0 / length(forward));
    return from_axes(forward, cross(up, forward), up);
}

bool set_type(Vehicle& vehicle, int type) {
    struct Preset {
        Vector3 linear_friction, angular_friction;
        std::array<double, 17> numbers;
        std::uint32_t flags;
    };
    using namespace flag;
    // In parameter order from 24: hover height, efficiency, timescale;
    // buoyancy; linear deflection efficiency, timescale; linear motor
    // timescale, decay; angular deflection efficiency, timescale; angular
    // motor timescale, decay; vertical attraction efficiency, timescale;
    // banking efficiency, mix, timescale.
    static const Preset sled{{30, 1, 1000}, {1000, 1000, 1000},
        {0, 1, 1000, 0, 1, 1, 1000, 120, 0, 10, 1000, 120, 1, 1000, 0, 1, 10},
        no_deflection_up | limit_roll_only | limit_motor_up};
    static const Preset car{{100, 2, 1000}, {1000, 1000, 1000},
        {0, 0, 1000, 0, 1, 2, 1, 60, 0, 10, 1, 0.8, 1, 10, -0.2, 1, 1},
        no_deflection_up | limit_roll_only | hover_up_only | limit_motor_up};
    static const Preset boat{{10, 3, 2}, {10, 10, 10},
        {0, 0.5, 2, 1, 0.5, 3, 5, 60, 0.5, 5, 4, 4, 0.5, 5, -0.3, 0.8, 1},
        no_deflection_up | hover_water_only | hover_up_only | limit_motor_up};
    static const Preset airplane{{200, 10, 5}, {20, 20, 20},
        {0, 0.5, 1000, 0, 0.5, 0.5, 2, 60, 1, 2, 4, 8, 0.9, 2, 1, 0.7, 2},
        limit_roll_only};
    static const Preset balloon{{5, 5, 5}, {10, 10, 10},
        {5, 0.8, 10, 1, 0, 5, 5, 60, 0, 5, 6, 10, 1, 1000, 0, 0.7, 5},
        0};
    const Preset* preset = nullptr;
    switch (type) {
    case 0: vehicle = {}; return true;
    case 1: preset = &sled; break;
    case 2: case 10002: preset = &car; break;       // and InWorldz's motorcycle
    case 3: case 10001: preset = &boat; break;      // and InWorldz's sailboat
    case 4: preset = &airplane; break;
    case 5: preset = &balloon; break;
    default: return false;
    }
    // A type sets every flag it knows; the ones no type mentions stay.
    constexpr std::uint32_t typed = no_deflection_up | limit_roll_only | hover_water_only |
        hover_terrain_only | hover_global_height | hover_up_only | limit_motor_up;
    const auto kept = vehicle.flags & ~typed;
    vehicle = {};
    vehicle.type = type;
    vehicle.flags = kept | preset->flags;
    vehicle.vectors[0] = preset->linear_friction;
    vehicle.vectors[1] = preset->angular_friction;
    vehicle.numbers = preset->numbers;
    return true;
}

bool set_number(Vehicle& vehicle, int which, double value) {
    if (!std::isfinite(value)) return false;
    if (which >= linear_friction_timescale && which <= linear_motor_offset)
        return set_vector(vehicle, which, {value, value, value});
    switch (which) {
    case hover_height: break;
    case hover_efficiency: case linear_deflection_efficiency: case angular_deflection_efficiency:
    case vertical_attraction_efficiency: case banking_mix:
        value = std::clamp(value, 0.0, 1.0);
        break;
    case banking_efficiency: case buoyancy:
        value = std::clamp(value, -1.0, 1.0);
        break;
    case linear_motor_decay_timescale: case angular_motor_decay_timescale:
        value = std::clamp(value, least_timescale, longest_motor_decay);
        break;
    case hover_timescale: case linear_deflection_timescale: case linear_motor_timescale:
    case angular_deflection_timescale: case angular_motor_timescale:
    case vertical_attraction_timescale: case banking_timescale:
        value = (std::max)(value, least_timescale);
        break;
    default: return false;
    }
    vehicle.numbers[static_cast<std::size_t>(which) - 24] = value;
    return true;
}

bool set_vector(Vehicle& vehicle, int which, Vector3 value) {
    if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) return false;
    switch (which) {
    case linear_friction_timescale: case angular_friction_timescale:
        value = {(std::max)(value.x, least_timescale), (std::max)(value.y, least_timescale),
                 (std::max)(value.z, least_timescale)};
        break;
    case linear_motor_direction:
        value = limit(value, fastest_linear_motor);
        vehicle.linear_motor_age = 0.0;
        break;
    case angular_motor_direction:
        value = limit(value, fastest_angular_motor);
        vehicle.angular_motor_age = 0.0;
        break;
    case linear_motor_offset:
        value = limit(value, 100.0);
        break;
    default: return false;
    }
    vehicle.vectors[static_cast<std::size_t>(which) - 16] = value;
    return true;
}

bool set_rotation(Vehicle& vehicle, int which, Vector3 value) {
    if (which != reference_frame || !std::isfinite(dot(value, value))) return false;
    vehicle.frame = value;
    return true;
}

bool Motion::idle() const {
    return vehicle.type == 0 && dot(force, force) == 0.0 && dot(torque, torque) == 0.0 && buoyancy == 0.0 &&
        !hover && !move && !turn;
}

Change drive(Motion& motion, const Body& body, const Surroundings& around, double seconds) {
    Change change;
    double lift = motion.buoyancy;
    if (motion.vehicle.type != 0) {
        double support = 0.0;
        change = drive_vehicle(motion.vehicle, body, around, seconds, support);
        lift += support;
    }
    const double mass = (std::max)(body.mass, 0.001);
    change.velocity += motion.force * (seconds / mass);
    if (dot(motion.torque, motion.torque) > 0.0) {
        const double gyration = (std::max)(dot(body.size, body.size) / 12.0, 0.01);
        change.spin += motion.torque * (seconds / (mass * gyration));
    }
    if (motion.hover) {
        const auto& hover = *motion.hover;
        const double base = hover.water ? (std::max)(around.ground, around.water) : around.ground;
        const double error = base + hover.height - body.position.z;
        // Repelling never pulls down.
        const bool holds = !hover.repel || error >= 0.0;
        if (holds) {
            const double speed = spring(error, body.velocity.z, 2.0 / (std::max)(hover.tau, 2.0 * seconds), 1.0, seconds);
            change.velocity.z += speed - body.velocity.z;
            lift = 1.0;
        }
    }
    if (motion.move) {
        const Vector3 error = motion.move->position - body.position;
        if (length(error) < furthest_move_target) {
            const double frequency = 2.0 / (std::max)(motion.move->tau, 2.0 * seconds);
            change.velocity = Vector3{spring(error.x, body.velocity.x, frequency, 1.0, seconds),
                                      spring(error.y, body.velocity.y, frequency, 1.0, seconds),
                                      spring(error.z, body.velocity.z, frequency, 1.0, seconds)} - body.velocity;
            lift = 1.0;
        }
    }
    if (motion.turn) {
        const Vector3 error = turn_between(body.rotation, motion.turn->rotation);
        const double frequency = 2.0 / (std::max)(motion.turn->tau, 2.0 * seconds);
        change.spin = Vector3{spring(error.x, body.spin.x, frequency, 1.0, seconds),
                              spring(error.y, body.spin.y, frequency, 1.0, seconds),
                              spring(error.z, body.spin.z, frequency, 1.0, seconds)} - body.spin;
    }
    change.velocity.z += lift * gravity * around.gravity_multiplier * seconds;
    return change;
}

std::string encode(const Motion& motion) {
    if (motion.idle()) return {};
    std::ostringstream out;
    out.precision(9);
    const auto vector = [&](Vector3 value) { out << ' ' << value.x << ' ' << value.y << ' ' << value.z; };
    const auto& vehicle = motion.vehicle;
    out << "1 " << vehicle.type << ' ' << vehicle.flags;
    for (const auto& value : vehicle.vectors) vector(value);
    for (const auto value : vehicle.numbers) out << ' ' << value;
    vector(vehicle.frame);
    out << ' ' << vehicle.linear_motor_age << ' ' << vehicle.angular_motor_age;
    vector(motion.force);
    vector(motion.torque);
    out << ' ' << motion.buoyancy << ' ' << motion.hover.has_value() << ' ' << motion.move.has_value() << ' '
        << motion.turn.has_value();
    if (motion.hover)
        out << ' ' << motion.hover->height << ' ' << motion.hover->water << ' ' << motion.hover->tau << ' '
            << motion.hover->repel;
    if (motion.move) {
        vector(motion.move->position);
        out << ' ' << motion.move->tau;
    }
    if (motion.turn) {
        for (const auto value : motion.turn->rotation) out << ' ' << value;
        out << ' ' << motion.turn->tau;
    }
    return out.str();
}

Motion decode(std::string_view text) {
    std::istringstream in{std::string(text)};
    Motion motion;
    const auto vector = [&](Vector3& value) { in >> value.x >> value.y >> value.z; };
    auto& vehicle = motion.vehicle;
    int form = 0;
    in >> form >> vehicle.type >> vehicle.flags;
    if (form != 1) return {};
    for (auto& value : vehicle.vectors) vector(value);
    for (auto& value : vehicle.numbers) in >> value;
    vector(vehicle.frame);
    in >> vehicle.linear_motor_age >> vehicle.angular_motor_age;
    vector(motion.force);
    vector(motion.torque);
    bool hover = false, move = false, turn = false;
    in >> motion.buoyancy >> hover >> move >> turn;
    if (hover) {
        auto& kept = motion.hover.emplace();
        in >> kept.height >> kept.water >> kept.tau >> kept.repel;
    }
    if (move) {
        auto& kept = motion.move.emplace();
        vector(kept.position);
        in >> kept.tau;
    }
    if (turn) {
        auto& kept = motion.turn.emplace();
        for (auto& value : kept.rotation) in >> value;
        in >> kept.tau;
    }
    return in ? motion : Motion{};
}

} // namespace homeworldz::motion
