#include "homeworldz/extra_params.h"
#include "homeworldz/object_asset.h"
#include "homeworldz/viewer_protocol.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iostream>
#include <limits>

namespace {

namespace extra = homeworldz::extra_params;
namespace scene = homeworldz::scene;
namespace viewer = homeworldz::viewer;
using Bytes = std::vector<std::byte>;

int failures = 0;
void check(bool passed, const char* what) {
    if (passed) return;
    ++failures;
    std::cerr << "failed: " << what << '\n';
}

Bytes bytes(std::initializer_list<int> values) {
    Bytes out;
    for (const auto value : values) out.push_back(static_cast<std::byte>(value));
    return out;
}
bool near(double left, double right) { return std::abs(left - right) < 1e-6; }
bool holds(const Bytes& all, const Bytes& part) {
    return std::search(all.begin(), all.end(), part.begin(), part.end()) != all.end();
}

// What Firestorm's LLFlexibleObjectData::pack and LLLightParams::pack write for
// the same values, worked out from their source.
const auto flexible_bytes =
    bytes({0x85, 0x8A, 0x67, 0x0F, 0, 0, 0, 0x3F, 0, 0, 0x80, 0xBF, 0, 0, 0, 0});
const auto light_bytes = bytes({255, 128, 0, 204, 0, 0, 0x20, 0x41, 0, 0, 0, 0, 0, 0, 0x40, 0x3F});
extra::Flexible flexible() { return {3, 0.5, 1.0, 0.3, 1.5, {0.5, -1.0, 0.0}}; }
extra::Light light() { return {{255, 128, 0, 204}, 10.0, 0.0, 0.75}; }

void blocks() {
    check(extra::pack(flexible()) == flexible_bytes, "a flexible path is packed as a viewer packs it");
    check(extra::pack(light()) == light_bytes, "a light is packed as a viewer packs it");
    const auto read = extra::read_flexible(flexible_bytes);
    check(read && read->softness == 3 && near(read->tension, 0.5) && near(read->drag, 1.0) &&
          near(read->gravity, 0.3) && near(read->wind, 1.5) && near(read->force[1], -1.0), "and read back");
    for (int softness = 0; softness < 4; ++softness) {
        auto value = flexible();
        value.softness = softness;
        const auto again = extra::read_flexible(extra::pack(value));
        check(again && again->softness == softness && near(again->tension, 0.5) && near(again->drag, 1.0),
              "every softness survives in the bits it borrows");
    }
    check(extra::read_flexible(std::span(flexible_bytes).first(4)).has_value(), "the oldest form has no force");
    check(!extra::read_flexible(std::span(flexible_bytes).first(9)) && !extra::read_flexible({}) &&
          !extra::read_light(std::span(light_bytes).first(15)), "a block cut short is refused");
    check(extra::well_formed(0x10, flexible_bytes) && extra::well_formed(0x20, light_bytes) &&
          !extra::well_formed(0x20, {}) && !extra::well_formed(0x40, light_bytes), "only blocks the region keeps pass");
    auto broken = light_bytes;
    broken[6] = broken[7] = std::byte{0xFF};
    check(!extra::read_light(broken), "so is one that is not a number");
    const auto wild = extra::read_light(extra::pack(extra::Light{{}, 1e9, -5.0, std::nan("")}));
    check(wild && wild->radius == 20.0 && wild->cutoff == 0.0 && wild->falloff == 0.0,
          "values out of range are brought into it");
}

void bending() {
    scene::Entity prim;
    extra::set_flexible(prim, flexible());
    check(scene::is_flexible(prim) && prim.flexible == flexible_bytes && !scene::has_solid_shape(prim),
          "a flexible prim has a flexible path and is walked through");
    extra::set_flexible(prim, std::nullopt);
    check(prim.path_curve == scene::path_line && prim.flexible.empty() && scene::has_solid_shape(prim),
          "a stiff one is solid again");
    prim.path_curve = 0x20;
    extra::set_flexible(prim, flexible());
    check(prim.path_curve == 0x20 && prim.flexible.empty(), "a sphere does not bend");
    scene::Entity mesh, tree;
    mesh.sculpt_type = 5;
    tree.plant = scene::plant_tree;
    extra::set_flexible(mesh, flexible());
    extra::set_flexible(tree, flexible());
    check(!scene::is_flexible(mesh) && mesh.flexible.empty() && !scene::is_flexible(tree) && tree.flexible.empty(),
          "nor does a mesh or a tree");
    prim.flexible = flexible_bytes;
    check(scene::has_solid_shape(prim), "a leftover block does not make a sphere passable");
}

void wire() {
    viewer::StaticObject object;
    object.flexible = flexible_bytes;
    object.light = light_bytes;
    auto wanted = bytes({45, 2, 0x10, 0, 16, 0, 0, 0});
    wanted.insert(wanted.end(), flexible_bytes.begin(), flexible_bytes.end());
    for (const auto byte : bytes({0x20, 0, 16, 0, 0, 0})) wanted.push_back(byte);
    wanted.insert(wanted.end(), light_bytes.begin(), light_bytes.end());
    check(holds(viewer::encode_static_object_update(1, object), wanted), "a viewer is sent both blocks");

    // Message type 1, handle 8, dilation 2, count 1, local id 4: the state is
    // byte 16, and the code follows the state, the id and the CRC.
    viewer::StaticObject tree;
    tree.pcode = scene::plant_new_tree;
    tree.species = 17;
    const auto sent = viewer::encode_static_object_update(1, tree);
    const auto prim = viewer::encode_static_object_update(1, viewer::StaticObject{});
    check(sent.size() == prim.size() && sent[16] == std::byte{17} && prim[16] == std::byte{0} &&
          sent[37] == std::byte{111} && prim[37] == std::byte{9}, "grass is told its species in the state");
    // Texture entry and name values are empty here, so Data's length and byte
    // come after their lengths and the animation's.
    check(holds(sent, bytes({0, 0, 0, 0, 0, 1, 0, 17})) && holds(prim, bytes({0, 0, 0, 0, 0, 1, 0, 1})),
          "a tree is told its species in the data");

    auto message = bytes({0xff, 0xff, 0x00, 0x63});
    message.insert(message.end(), 16, std::byte{0xAA});
    message.insert(message.end(), 16, std::byte{0xBB});
    for (const auto byte : bytes({2, 0x78, 0x56, 0x34, 0x12, 0x10, 0, 1, 16, 0, 0, 0, 16})) message.push_back(byte);
    message.insert(message.end(), flexible_bytes.begin(), flexible_bytes.end());
    for (const auto byte : bytes({5, 0, 0, 0, 0x20, 0, 0, 0, 0, 0, 0, 0})) message.push_back(byte);
    const auto read = viewer::decode_object_extra_params(message);
    check(read && read->agent_id[0] == std::byte{0xAA} && read->objects.size() == 2 &&
          read->objects[0].local_id == 0x12345678 && read->objects[0].type == extra::flexible_type &&
          read->objects[0].in_use && read->objects[0].data == flexible_bytes &&
          read->objects[1].local_id == 5 && read->objects[1].type == extra::light_type &&
          !read->objects[1].in_use && read->objects[1].data.empty(), "an edit is read");
    bool refused = true;
    for (std::size_t size = 0; size < message.size(); ++size)
        refused = refused && !viewer::decode_object_extra_params(std::span(message).first(size));
    check(refused, "and one cut short anywhere is not");
}

void taken() {
    scene::Entity prim;
    prim.creator_id = "aaaaaaaa-0000-4000-8000-000000000001";
    extra::set_flexible(prim, flexible());
    prim.light = light_bytes;
    const auto read_back = [](const scene::Entity& entity) {
        const auto written = homeworldz::asset::serialize_linkset_asset(entity, {});
        return homeworldz::asset::parse_linkset_asset(std::as_bytes(std::span(written)));
    };
    const auto read = read_back(prim);
    check(read && read->root.flexible == flexible_bytes && read->root.light == light_bytes &&
          read->root.path_curve == scene::path_flexible && read->root.plant == 0,
          "a taken object keeps its flexible path and light");
    scene::Entity tree;
    tree.creator_id = prim.creator_id;
    tree.plant = scene::plant_tree;
    tree.species = 4;
    const auto planted = read_back(tree);
    check(planted && planted->root.plant == scene::plant_tree && planted->root.species == 4 &&
          planted->root.flexible.empty() && planted->root.light.empty(), "and a tree is still that tree");
}

} // namespace

int main() {
    blocks();
    bending();
    wire();
    taken();
    if (failures == 0) std::cout << "extra params tests passed\n";
    return failures == 0 ? 0 : 1;
}
