// Prims with something taken out of them or bent, in the engine the region
// runs: a ray goes through what a viewer draws as open and stops at what it
// draws as solid.
#include "homeworldz/physics_adapters.h"
#include "homeworldz/physics_scene.h"
#include "homeworldz/prim_pieces.h"

#include <cmath>
#include <iostream>
#include <optional>

using namespace homeworldz;

namespace {

int failures = 0;

void check(const char* what, bool passed) {
    if (passed) return;
    std::cerr << "FAIL " << what << '\n';
    ++failures;
}

scene::Entity prim(std::uint8_t path, std::uint8_t profile, scene::Vector3 scale) {
    scene::Entity entity;
    entity.id = 1;
    entity.object_id = "prim";
    entity.path_curve = path;
    entity.profile_curve = profile;
    entity.scale = scale;
    return entity;
}

// How far along the ray the prim is met, or nothing.
std::optional<double> meets(const scene::Entity& entity, scene::Vector3 from, scene::Vector3 direction,
                            double length = 200.0) {
    const auto world = physics::make_jolt_world();
    physics::StaticSceneMirror mirror(*world);
    if (!mirror.synchronize(entity)) return std::nullopt;
    const auto hit = world->ray_cast(from, direction, length);
    if (!hit) return std::nullopt;
    return hit->fraction * length;
}

bool at(std::optional<double> met, double distance, double within = 0.02) {
    return met && std::abs(*met - distance) < within;
}

constexpr scene::Vector3 down{0.0, 0.0, -1.0};
constexpr scene::Vector3 up{0.0, 0.0, 1.0};
constexpr scene::Vector3 along_x{1.0, 0.0, 0.0};

}  // namespace

int main() {
    // The slab around Linda Kellie's Welcome Center.
    auto slab = prim(0x10, 0x01, {100.0, 100.0, 1.0});
    slab.profile_hollow = 37500;
    check("a hollow slab is open in the middle", !meets(slab, {0, 0, 10}, down));
    check("and up to its rim", !meets(slab, {37, -37, 10}, down));
    check("and solid on every side", at(meets(slab, {38, 0, 10}, down), 9.5) &&
        at(meets(slab, {-45, 0, 10}, down), 9.5) && at(meets(slab, {0, 38, 10}, down), 9.5) &&
        at(meets(slab, {49, -49, 10}, down), 9.5));
    auto hull = slab;
    hull.physics_shape_type = 2;
    check("as a convex hull it has no hole", at(meets(hull, {0, 0, 10}, down), 9.5));

    auto tunnel = prim(0x10, 0x11, {10.0, 10.0, 10.0});
    tunnel.profile_hollow = 40000;
    check("a round hole is round", !meets(tunnel, {3.8, 0, 10}, down) &&
        at(meets(tunnel, {3.3, 3.3, 10}, down), 5.0));

    auto pipe = prim(0x10, 0x00, {10.0, 10.0, 10.0});
    pipe.profile_hollow = 40000;
    check("a pipe is open inside, solid in its wall, and round outside",
        !meets(pipe, {0, 3.8, 10}, down) && at(meets(pipe, {0, 4.5, 10}, down), 5.0) &&
        !meets(pipe, {4, 4, 10}, down));

    // The first quarter of a box's profile is its side facing -y.
    auto cut = prim(0x10, 0x01, {10.0, 10.0, 10.0});
    cut.profile_begin = 12500;
    check("a cut box is open where it was cut", !meets(cut, {0, -4, 10}, down));
    check("and solid elsewhere", at(meets(cut, {0, 4, 10}, down), 5.0) &&
        at(meets(cut, {4, 0, 10}, down), 5.0) && at(meets(cut, {-4, 0, 10}, down), 5.0));
    cut.profile_end = 25000;
    check("cut to one side it is that side", at(meets(cut, {4, 0, 10}, down), 5.0) &&
        !meets(cut, {0, 4, 10}, down) && !meets(cut, {-4, 0, 10}, down));

    auto half = prim(0x10, 0x01, {10.0, 10.0, 10.0});
    half.path_begin = 25000;
    check("the lower half cut away", at(meets(half, {0, 0, -10}, up), 10.0) &&
        at(meets(half, {0, 0, 10}, down), 5.0));

    auto leaning = prim(0x10, 0x01, {10.0, 10.0, 10.0});
    leaning.path_shear_x = 50;
    check("a sheared box leans", at(meets(leaning, {9, 0, 20}, down), 15.0) &&
        !meets(leaning, {-4, 0, 20}, down, 16.0));

    // Twisted at its own proportions and stretched after, as a viewer does it.
    auto turned = prim(0x10, 0x01, {10.0, 10.0, 10.0});
    turned.path_twist_begin = turned.path_twist = 25;
    check("a box twisted all along is a turned box", at(meets(turned, {6.8, 0, 10}, down), 5.0) &&
        !meets(turned, {4, 4, 10}, down));

    // The wedge a viewer makes, its upright side at -x.
    auto wedge = prim(0x10, 0x01, {10.0, 10.0, 10.0});
    wedge.path_scale_x = 200;
    wedge.path_shear_x = 0xce;
    for (const auto& piece : physics::prim_pieces(wedge))
        for (const auto& corner : piece)
            check("a wedge's top edge is at -x", corner.z < 0.0 || std::abs(corner.x + 5.0) < 1e-9);

    auto torus = prim(0x20, 0x00, {10.0, 10.0, 10.0});
    torus.path_scale_y = 175;
    check("a torus is open through its middle", !meets(torus, {-20, 0, 0}, along_x) &&
        !meets(torus, {-20, 1.7, 1.7}, along_x));
    check("and solid all round", meets(torus, {-20, 3.75, 0}, along_x) &&
        meets(torus, {-20, -3.75, 0}, along_x) && meets(torus, {-20, 0, 3.75}, along_x) &&
        meets(torus, {-20, 0, -3.75}, along_x));
    torus.path_begin = 25000;
    check("half a torus is its lower half", !meets(torus, {-20, 0, 3.75}, along_x) &&
        meets(torus, {-20, 0, -3.75}, along_x));

    auto bowl = prim(0x20, 0x05, {10.0, 10.0, 10.0});
    bowl.path_begin = 25000;
    check("half a sphere is its lower half", at(meets(bowl, {0.5, 1, 10}, down), 10.0) &&
        at(meets(bowl, {0, 0, -10}, up), 5.0, 0.15));
    bowl.profile_hollow = 45000;
    check("hollowed, it is a bowl", at(meets(bowl, {0, 0, 10}, down), 14.5, 0.15));

    // Physical and linked, the pieces take their prim's place in the linkset.
    scene::Scene linked;
    const auto root = linked.create("root");
    const auto child = linked.create("child", {5.0, 0.0, 0.0});
    linked.find(root)->object_id = "root";
    linked.find(root)->physical = true;
    linked.find(child)->object_id = "child";
    linked.find(child)->scale = {4.0, 4.0, 1.0};
    linked.find(child)->profile_hollow = 37500;
    scene::establish_link(*linked.find(child), *linked.find(root));
    const auto world = physics::make_jolt_world();
    physics::StaticSceneMirror mirror(*world);
    check("a physical linkset with a hollow part is made", mirror.synchronize_linkset(linked, root));
    check("open through the part, solid in its rim", !world->ray_cast({5, 0, 10}, down, 20.0) &&
        world->ray_cast({6.8, 0, 10}, down, 20.0) && world->ray_cast({0, 0, 10}, down, 20.0));

    // Too thin to be made of pieces: it must not bring the region down.
    auto thin = prim(0x10, 0x01, {0.01, 0.01, 0.01});
    thin.profile_hollow = 49500;
    static_cast<void>(meets(thin, {0, 0, 1}, down));
    auto sculpt = slab;
    sculpt.sculpt_id = "sculpt";
    check("a sculpt has no pieces", physics::prim_pieces(sculpt).empty());

    if (failures == 0) std::cout << "prim pieces: all passed\n";
    return failures == 0 ? 0 : 1;
}
