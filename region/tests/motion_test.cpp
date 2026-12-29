#include "homeworldz/motion.h"
#include "homeworldz/script_controls.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <numbers>

using namespace homeworldz;
using motion::Param;

namespace {

int failures = 0;
void check(bool passed, const char* what, double saw = 0.0) {
    if (passed) return;
    ++failures;
    std::cerr << "FAIL " << what << " (saw " << saw << ")\n";
}

constexpr double step = 1.0 / 45.0;

// Moves a body as an engine would, with nothing for it to touch unless it has
// a floor.
struct Run {
    motion::Motion motion;
    motion::Body body;
    motion::Surroundings around;
    bool floor{};

    void go(double seconds) {
        for (int i = 0; i < static_cast<int>(std::lround(seconds / step)); ++i) {
            const auto change = motion::drive(motion, body, around, step);
            body.velocity.x += change.velocity.x;
            body.velocity.y += change.velocity.y;
            body.velocity.z += change.velocity.z - motion::gravity * step;
            body.spin.x += change.spin.x;
            body.spin.y += change.spin.y;
            body.spin.z += change.spin.z;
            body.position.x += body.velocity.x * step;
            body.position.y += body.velocity.y * step;
            body.position.z += body.velocity.z * step;
            if (floor && body.position.z < around.ground) {
                body.position.z = around.ground;
                body.velocity.z = (std::max)(body.velocity.z, 0.0);
            }
            const double speed = std::sqrt(body.spin.x * body.spin.x + body.spin.y * body.spin.y +
                                           body.spin.z * body.spin.z);
            if (speed > 1e-9) {
                const double half = speed * step / 2.0, s = std::sin(half) / speed;
                const motion::Rotation turn{body.spin.x * s, body.spin.y * s, body.spin.z * s, std::cos(half)};
                const auto& r = body.rotation;
                body.rotation = {turn[3] * r[0] + turn[0] * r[3] + turn[1] * r[2] - turn[2] * r[1],
                                 turn[3] * r[1] - turn[0] * r[2] + turn[1] * r[3] + turn[2] * r[0],
                                 turn[3] * r[2] + turn[0] * r[1] - turn[1] * r[0] + turn[2] * r[3],
                                 turn[3] * r[3] - turn[0] * r[0] - turn[1] * r[1] - turn[2] * r[2]};
            }
        }
    }
    scene::Vector3 nose() const { return motion::rotate({1, 0, 0}, body.rotation); }
    scene::Vector3 up() const { return motion::rotate({0, 0, 1}, body.rotation); }
};

motion::Rotation about_x(double angle) { return {std::sin(angle / 2), 0, 0, std::cos(angle / 2)}; }
motion::Rotation about_y(double angle) { return {0, std::sin(angle / 2), 0, std::cos(angle / 2)}; }
motion::Rotation about_z(double angle) { return {0, 0, std::sin(angle / 2), std::cos(angle / 2)}; }

} // namespace

int main() {
    // A car takes its published settings, and drives, turns and coasts.
    {
        Run car;
        car.floor = true;
        auto& vehicle = car.motion.vehicle;
        check(motion::set_type(vehicle, 2), "there are cars");
        check(vehicle.number(Param::angular_motor_decay_timescale) == 0.8 && vehicle.flags == 0x63 &&
              vehicle.vector(Param::linear_friction_timescale).y == 2.0, "a car's settings");
        check(!motion::set_type(vehicle, 77), "and no type 77");
        motion::set_vector(vehicle, Param::linear_motor_direction, {20, 0, 0});
        car.go(4.0);
        check(car.body.velocity.x > 15.0 && car.body.velocity.x < 20.0, "the motor drives it", car.body.velocity.x);
        check(std::abs(car.body.position.z) < 0.01, "along the ground", car.body.position.z);
        motion::set_vector(vehicle, Param::angular_motor_direction, {0, 0, 1});
        car.go(1.0);
        check(car.nose().y > 0.2, "a turn to the left goes left", car.nose().y);
        car.go(2.0);
        const auto along = car.nose();
        const double sideways = car.body.velocity.x * along.y - car.body.velocity.y * along.x;
        const double forward = car.body.velocity.x * along.x + car.body.velocity.y * along.y;
        check(forward > 2.0 * std::abs(sideways), "and it follows its nose", sideways);
        motion::set_vector(vehicle, Param::linear_motor_direction, {});
        car.go(6.0);
        check(std::hypot(car.body.velocity.x, car.body.velocity.y) < 0.5, "a motor set to nothing stops it",
              car.body.velocity.x);
    }
    // LIMIT_MOTOR_UP keeps a car's motor from lifting it.
    {
        Run car;
        motion::set_type(car.motion.vehicle, 2);
        motion::set_vector(car.motion.vehicle, Param::linear_motor_direction, {0, 0, 20});
        car.go(1.0);
        check(car.body.velocity.z < -8.0, "a car does not fly", car.body.velocity.z);
    }
    // The motor's hold fades, a motor's speed is limited, and values are kept
    // in range.
    {
        motion::Vehicle vehicle;
        motion::set_type(vehicle, 4);
        motion::set_vector(vehicle, Param::linear_motor_direction, {300, 0, 0});
        check(vehicle.vector(Param::linear_motor_direction).x == 30.0, "30 metres a second at most");
        motion::set_number(vehicle, Param::linear_motor_decay_timescale, 1000);
        check(vehicle.number(Param::linear_motor_decay_timescale) == 120.0, "120 seconds of decay at most");
        motion::set_number(vehicle, Param::banking_efficiency, -3);
        check(vehicle.number(Param::banking_efficiency) == -1.0, "banking from -1");
        check(motion::set_number(vehicle, Param::linear_friction_timescale, 7) &&
              vehicle.vector(Param::linear_friction_timescale).z == 7.0, "one number for all three axes");
        check(!motion::set_number(vehicle, 21, 1) && !motion::set_vector(vehicle, 27, {}) &&
              !motion::set_rotation(vehicle, 27, {}), "no such parameters");

        Run kart;
        motion::set_type(kart.motion.vehicle, 5);
        motion::set_number(kart.motion.vehicle, Param::linear_friction_timescale, 1000);
        motion::set_number(kart.motion.vehicle, Param::linear_motor_decay_timescale, 0.5);
        motion::set_vector(kart.motion.vehicle, Param::linear_motor_direction, {10, 0, 0});
        kart.go(3.0);
        const double reached = kart.body.velocity.x;
        kart.go(3.0);
        check(reached > 0.5 && reached < 3.0 && std::abs(kart.body.velocity.x - reached) < 0.1,
              "a motor whose hold fades first never gets there", reached);
    }
    // A boat floats at the water, falls back to it, and rights itself.
    {
        Run boat;
        boat.around.water = 20.0;
        boat.body.position.z = 18.0;
        boat.body.rotation = about_x(0.8);
        motion::set_type(boat.motion.vehicle, 3);
        boat.go(30.0);
        check(std::abs(boat.body.position.z - 20.0) < 0.3, "a boat floats", boat.body.position.z);
        check(boat.up().z > 0.99, "the right way up", boat.up().z);
        boat.body.position.z = 25.0;
        boat.go(0.5);
        check(boat.body.velocity.z < -2.0, "and drops back when thrown above the water", boat.body.velocity.z);
        boat.body.rotation = about_y(0.8);
        boat.go(30.0);
        check(boat.up().z > 0.99, "a boat levels its nose too", boat.up().z);
    }
    // An aeroplane that leans turns the way it leans, keeps its nose where it
    // is pointed, and noses toward where it is going.
    {
        Run plane;
        auto& vehicle = plane.motion.vehicle;
        motion::set_type(vehicle, 4);
        motion::set_number(vehicle, Param::buoyancy, 1.0);
        motion::set_vector(vehicle, Param::linear_motor_direction, {20, 0, 0});
        plane.body.rotation = about_x(0.6);
        plane.go(1.0);
        check(plane.nose().y < -0.05, "leaning right turns right", plane.nose().y);
        plane.go(40.0);
        const double roll = motion::rotate({0, 1, 0}, plane.body.rotation).z;
        check(std::abs(roll) < 0.1, "and its wings level out", roll);

        Run pitched;
        motion::set_type(pitched.motion.vehicle, 4);
        motion::set_number(pitched.motion.vehicle, Param::buoyancy, 1.0);
        pitched.body.rotation = about_y(-0.6);
        pitched.go(3.0);
        check(pitched.nose().z > 0.5, "roll alone is righted, not a climb", pitched.nose().z);

        Run sliding;
        motion::set_type(sliding.motion.vehicle, 4);
        motion::set_number(sliding.motion.vehicle, Param::buoyancy, 1.0);
        motion::set_number(sliding.motion.vehicle, Param::linear_deflection_efficiency, 0.0);
        motion::set_vector(sliding.motion.vehicle, Param::linear_friction_timescale, {1000, 1000, 1000});
        motion::set_number(sliding.motion.vehicle, Param::linear_motor_timescale, 1000);
        sliding.body.velocity = {7, 7, 0};
        sliding.go(12.0);
        check(sliding.nose().y > 0.6, "it noses toward where it is going", sliding.nose().y);
    }
    // In mouselook it steers toward where the driver looks, and only with the
    // flag for it.
    {
        for (const bool steered : {true, false}) {
            Run car;
            car.floor = true;
            motion::set_type(car.motion.vehicle, 2);
            if (steered) car.motion.vehicle.flags |= motion::flag::mouselook_steer;
            motion::set_vector(car.motion.vehicle, Param::angular_motor_direction, {0, 0, 3});
            car.motion.vehicle.angular_motor_age = 100.0;
            car.around.mouselook = about_z(-1.2);
            car.go(8.0);
            check(steered ? car.nose().y < -0.8 : std::abs(car.nose().y) < 0.01, "steering by looking", car.nose().y);
        }
    }
    // A vehicle whose forward is not its root prim's.
    {
        Run odd;
        odd.floor = true;
        motion::set_type(odd.motion.vehicle, 2);
        const auto frame = about_z(std::numbers::pi / 2);
        check(motion::set_rotation(odd.motion.vehicle, Param::reference_frame, {frame[0], frame[1], frame[2]}),
              "a reference frame");
        motion::set_vector(odd.motion.vehicle, Param::linear_motor_direction, {10, 0, 0});
        odd.go(3.0);
        check(odd.body.velocity.y > 7.0 && std::abs(odd.body.velocity.x) < 0.1, "drives along its own forward",
              odd.body.velocity.y);
    }
    // The motion functions.
    {
        Run pushed;
        pushed.body.mass = 5.0;
        pushed.motion.force = {10, 0, 0};
        pushed.go(2.0);
        check(std::abs(pushed.body.velocity.x - 4.0) < 0.1, "force over mass", pushed.body.velocity.x);
        check(pushed.body.velocity.z < -19.0, "and it still falls", pushed.body.velocity.z);

        Run floating;
        floating.motion.buoyancy = 1.0;
        floating.go(2.0);
        check(std::abs(floating.body.velocity.z) < 1e-6, "buoyancy 1 floats", floating.body.velocity.z);

        Run fetched;
        fetched.motion.move = motion::MoveTarget{{10, 5, 3}, 0.5};
        fetched.go(4.0);
        check(std::abs(fetched.body.position.x - 10) < 0.05 && std::abs(fetched.body.position.z - 3) < 0.05,
              "it goes to its target", fetched.body.position.x);
        fetched.motion.move->position = {90, 5, 3};
        fetched.go(1.0);
        check(fetched.body.position.x < 11.0, "but not one 65 metres off", fetched.body.position.x);

        Run stiff;
        stiff.motion.move = motion::MoveTarget{{10, 0, 0}, 0.0444};
        stiff.go(2.0);
        check(std::abs(stiff.body.position.x - 10) < 0.05, "the shortest tau is steady", stiff.body.position.x);

        Run hovering;
        hovering.around.ground = 21.0;
        hovering.around.water = 25.0;
        hovering.body.position.z = 21.0;
        hovering.motion.hover = motion::Hover{3.0, false, 0.5, false};
        hovering.go(5.0);
        check(std::abs(hovering.body.position.z - 24.0) < 0.05, "hovers above the ground", hovering.body.position.z);
        hovering.motion.hover->water = true;
        hovering.go(5.0);
        check(std::abs(hovering.body.position.z - 28.0) < 0.05, "or the water", hovering.body.position.z);
        hovering.motion.hover->repel = true;
        hovering.body.position.z = 40.0;
        hovering.go(1.0);
        check(hovering.body.velocity.z < -9.0, "repelling pulls nothing down", hovering.body.velocity.z);

        Run turning;
        turning.motion.turn = motion::TurnTarget{about_z(3.0), 0.3};
        turning.go(3.0);
        check(turning.nose().x < -0.98, "it turns to face", turning.nose().x);
        turning.motion.turn->rotation = about_z(-3.0);
        turning.go(0.2);
        check(turning.nose().x < -0.97, "the short way round", turning.nose().x);
    }
    // Axes to a rotation and back, whichever way round, and llLookAt's way of
    // facing.
    {
        for (const auto& r : {about_x(3.0), about_y(3.0), about_z(3.0), about_z(-2.0), about_x(0.0)}) {
            const auto back = motion::from_axes(motion::rotate({1, 0, 0}, r), motion::rotate({0, 1, 0}, r),
                                                motion::rotate({0, 0, 1}, r));
            const double same = r[0] * back[0] + r[1] * back[1] + r[2] * back[2] + r[3] * back[3];
            check(std::abs(same) > 0.999999, "axes to a rotation", same);
        }
        const auto facing = motion::look_along({3, 4, 0}, {0, 0, 0, 1});
        const auto up = motion::rotate({0, 0, 1}, facing), forward = motion::rotate({1, 0, 0}, facing);
        check(std::abs(up.x - 0.6) < 1e-6 && std::abs(up.y - 0.8) < 1e-6 && forward.z < -0.999, "up at the target",
              up.x);
        const auto above = motion::look_along({0, 0, 5}, about_z(1.0));
        check(std::abs(motion::rotate({1, 0, 0}, above).y - std::sin(1.0)) < 1e-6, "straight up keeps its heading");
    }
    // Controls a script has taken.
    {
        using namespace homeworldz::region;
        std::uint32_t buttons = 0;
        check(held_controls(0x401, buttons) == 0x1, "forward is held");
        check(held_controls(0x00080000, buttons) == 0x1, "a tap forward is forward");
        check(held_controls(0x01000000, buttons) == 0x20, "a tap down is down");
        check(held_controls(0x10000000, buttons) == control_lbutton && held_controls(0, buttons) == control_lbutton,
              "a button is held until it comes up");
        check(held_controls(0x20000000, buttons) == control_lbutton && held_controls(0, buttons) == 0, "and then not");
        const ControlGrab drives{true, 0x3, true, false}, listens{true, 0x3, true, true}, freezes{true, 0x3, false, false},
            nothing{true, 0x3, false, true};
        check(heard_controls(drives, true) == 0x3 && blocked_controls(drives) == 0x3, "taken");
        check(heard_controls(listens, false) == 0x3 && heard_controls(listens, true) == 0 &&
              blocked_controls(listens) == 0, "listened in on");
        check(heard_controls(freezes, false) == 0 && blocked_controls(freezes) == (all_controls & ~0x3U), "frozen");
        check(heard_controls(nothing, false) == 0 && blocked_controls(nothing) == 0, "neither");
        check(without_controls(0x00082401, 0x1) == 0x2400, "a taken key no longer walks, and flying goes on");
        check(heard_controls({}, false) == 0 && blocked_controls({}) == 0, "nothing taken");
    }
    // It is kept as text, and nothing going on is no text.
    {
        motion::Motion kept;
        check(kept.idle() && motion::encode(kept).empty() && motion::decode("").idle(), "nothing going on");
        motion::set_type(kept.vehicle, 4);
        motion::set_vector(kept.vehicle, Param::linear_motor_direction, {12, 0.5, -1});
        kept.vehicle.linear_motor_age = 3.5;
        kept.force = {1, 2, 3};
        kept.hover = motion::Hover{4, true, 0.5, true};
        kept.move = motion::MoveTarget{{1, 2, 3}, 0.7};
        kept.turn = motion::TurnTarget{about_x(0.5), 0.2};
        const auto text = motion::encode(kept);
        const auto back = motion::decode(text);
        check(motion::encode(back) == text && back.vehicle.type == 4 && back.vehicle.linear_motor_age == 3.5 &&
              back.hover && back.hover->repel && back.move && back.turn, "kept and brought back");
        check(motion::decode(text.substr(0, text.size() / 2)).idle(), "half of it is not taken for all of it");
        check(motion::decode("2 1 1").idle(), "nor another form");
    }
    std::cout << (failures ? "motion tests failed\n" : "motion tests passed\n");
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
