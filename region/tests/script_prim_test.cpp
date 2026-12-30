// What a script changes of a prim: faces, shape and the rules of
// llSetPrimitiveParams. Checked here on bare entities, since nothing in the
// region itself can be looked at without a viewer.
#include "homeworldz/script_prim.h"
#include "homeworldz/texture_entry.h"

#include <cmath>
#include <iostream>
#include <string>

using homeworldz::region::all_sides;
using homeworldz::scene::Entity;
using homeworldz::script::Type;
using homeworldz::script::Value;
namespace region = homeworldz::region;

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

bool near(double a, double b, double within = 0.005) { return std::fabs(a - b) <= within; }

Entity cube(homeworldz::scene::EntityId id = 1) {
    Entity prim;
    prim.id = id;
    prim.name = "Cube";
    return prim;
}

void faces() {
    Entity prim = cube();
    check(region::prim_face_count(prim) == 6, "a box has six faces");
    prim.profile_hollow = 25000;
    check(region::prim_face_count(prim) == 7, "a hollow box has seven");
    prim.profile_begin = 10000;
    check(region::prim_face_count(prim) == 9, "a cut hollow box has nine");
    Entity ball = cube();
    ball.path_curve = 0x20;
    ball.profile_curve = 0x05;
    check(region::prim_face_count(ball) == 1, "a sphere has one face");
    Entity pipe = cube();
    pipe.profile_curve = 0x00;
    check(region::prim_face_count(pipe) == 3, "a cylinder has three");
}

void colours() {
    Entity prim = cube();
    const auto untouched = region::face_color(prim, 0);
    check(near(untouched.red, 1.0) && near(untouched.alpha, 1.0), "a new prim is opaque white");
    check(region::set_face_color(prim, 2, std::array<double, 3>{1.0, 0.0, 0.0}, std::nullopt),
          "one face takes a colour");
    check(!region::set_face_color(prim, 2, std::array<double, 3>{1.0, 0.0, 0.0}, std::nullopt),
          "the same colour again is no change");
    const auto red = region::face_color(prim, 2);
    check(near(red.red, 1.0) && near(red.green, 0.0) && near(red.alpha, 1.0), "the face is red and still opaque");
    check(near(region::face_color(prim, 1).green, 1.0), "the other faces are as they were");
    check(near(region::face_color(prim, all_sides).green, 5.0 / 6.0), "ALL_SIDES reads the average");
    // Alpha alone, on every side, keeps each face's own colour.
    check(region::set_face_color(prim, all_sides, std::nullopt, 0.5), "every face takes an alpha");
    const auto faded = region::face_color(prim, 2);
    check(near(faded.red, 1.0) && near(faded.green, 0.0) && near(faded.alpha, 0.5), "red stayed red at half alpha");
    check(near(region::face_color(prim, 0).alpha, 0.5) && near(region::face_color(prim, 0).green, 1.0),
          "white stayed white at half alpha");
    check(!region::set_face_color(prim, 6, std::array<double, 3>{0, 0, 0}, std::nullopt),
          "a face the prim lacks is refused");
    check(homeworldz::texture_entry::parse(prim.texture_entry).has_value(), "the entry still parses");
}

void textures() {
    Entity prim = cube();
    const std::string wood = "89556747-24cb-43ed-920b-47caed15465f";
    check(region::set_face_texture(prim, 3, wood), "one face takes a texture");
    check(region::face_texture(prim, 3) == wood, "and gives it back");
    check(region::face_texture(prim, 0) != wood, "the others keep theirs");
    check(!region::set_face_texture(prim, 3, "not a key"), "a bad key is refused");
    check(region::set_face_mapping(prim, 3, std::array<double, 2>{2.0, 3.0},
                                   std::array<double, 2>{0.25, -0.5}, 1.5),
          "a face takes repeats, offsets and a turn");
    const auto mapping = region::face_mapping(prim, 3);
    check(near(mapping.scale_s, 2.0) && near(mapping.scale_t, 3.0) && near(mapping.offset_s, 0.25) &&
          near(mapping.offset_t, -0.5) && near(mapping.rotation, 1.5),
          "and reads them back");
    const auto plain = region::face_mapping(prim, 0);
    check(near(plain.scale_s, 1.0) && near(plain.offset_s, 0.0), "another face is unmapped");
    check(region::face_texture(prim, 3) == wood, "mapping left the texture alone");
}

void rules() {
    Entity root = cube(1);
    root.position = {100, 100, 30};
    Entity child = cube(2);
    child.parent_id = 1;
    child.local_position = {1, 0, 0};
    homeworldz::scene::update_linked_world_transform(child, root);
    region::PrimHost host;
    host.linked = [&](std::int32_t link) {
        std::vector<Entity*> out;
        if (link == 1) out.push_back(&root);
        if (link == 2) out.push_back(&child);
        return out;
    };
    host.root = [&](const Entity& prim) -> const Entity* { return prim.id == 2 ? &root : nullptr; };
    host.texture = [](const std::string& name) {
        return name == "planks" ? std::string("89556747-24cb-43ed-920b-47caed15465f") : std::string{};
    };
    const auto I = [](std::int32_t v) { return Value::make_integer(v); };
    const auto F = [](double v) { return Value::make_float(v); };
    const auto V = [](double x, double y, double z) { return Value::make_vector(x, y, z); };
    const auto S = [](const char* v) { return Value::make_string(v); };

    // Position, size, colour and text on the root; then the child by link.
    auto changes = region::set_prim_params({&root}, {
        I(6), V(120, 300, 40), I(7), V(2, 100, 0.001), I(18), I(all_sides), V(0, 0, 1), F(0.25),
        I(26), S("hello"), V(1, 1, 1), F(1.0), I(27), S("Renamed"),
        I(34), I(2), I(33), V(0, 2, 0), I(25), I(0), F(0.5), I(20), I(1), I(1)}, host);
    check(near(root.position.x, 120) && near(root.position.y, 256) && near(root.position.z, 40),
          "a root is put where asked, inside the region");
    check(near(root.scale.x, 2) && near(root.scale.y, 64) && near(root.scale.z, 0.01), "size is kept in bounds");
    check(near(region::face_color(root, 4).blue, 1.0) && near(region::face_color(root, 4).alpha, 0.25),
          "every face is blue and mostly clear");
    check(root.hover_text == "hello" && root.hover_color[3] == 255 && root.name == "Renamed", "text and name");
    check((changes[1] & region::prim_reframed) != 0 && (changes[1] & region::prim_reshaped) != 0,
          "the root's move is reported as one its children follow");
    check(near(child.local_position.y, 2) && near(child.position.y, root.position.y + 2),
          "PRIM_LINK_TARGET aims the next rules at the child, moved in the root's frame");
    check((changes[2] & region::prim_changed) != 0 && (changes[2] & region::prim_reframed) == 0,
          "the child's change is its own");
    // What each prim's scripts hear: the root was resized and recoloured
    // (CHANGED_SCALE | CHANGED_COLOR), the child moved and glowed, which is
    // nothing a changed event tells of.
    check(region::changed_event_bits(changes[1]) == (0x08 | 0x02) &&
          region::changed_event_bits(changes[2]) == 0, "a changed event names what changed, and only that");
    {
        // The same size again is no change of scale.
        const auto again = region::set_prim_params({&root}, {I(7), V(2, 100, 0.001)}, host);
        check(region::changed_event_bits(again.contains(1) ? again.at(1) : 0u) == 0,
              "setting the size it has changes nothing");
        // An edit from outside a script is told by what differs.
        Entity edited = root;
        check(region::changed_event_bits(root, edited) == 0, "an edit that changed nothing says nothing");
        edited.scale.x = 3;
        edited.profile_hollow = 5000;
        check(region::changed_event_bits(root, edited) == (0x08 | 0x04), "a resized, hollowed prim says both");
        edited = root;
        region::set_face_color(edited, 0, std::array<double, 3>{1.0, 0.0, 0.0}, std::nullopt);
        check(region::changed_event_bits(root, edited) == 0x02, "a recoloured face is CHANGED_COLOR alone");
        edited = root;
        region::set_face_mapping(edited, 0, std::array<double, 2>{3.0, 3.0}, std::nullopt, std::nullopt);
        check(region::changed_event_bits(root, edited) == 0x10, "a remapped texture is CHANGED_TEXTURE alone");
    }

    // A cylinder, hollowed and cut, and what the getter says of it.
    changes = region::set_prim_params({&child}, {
        I(9), I(1), I(0), V(0.25, 0.75, 0), F(0.5), V(0, 0, 0), V(1, 1, 0), V(0, 0, 0),
        I(17), I(0), S("planks"), V(2, 2, 0), V(0, 0, 0), F(0.0)}, host);
    check(region::prim_face_count(child) == 6, "a cut hollow cylinder has six faces");
    check(region::face_texture(child, 0) == "89556747-24cb-43ed-920b-47caed15465f", "a texture by name");
    const auto got = region::get_prim_params({&child}, {I(9), I(7), I(25), I(0), I(20), I(1), I(33)}, host);
    check(got.size() == 11 && got[0].integer == 1 && near(got[2].components[0], 0.25) &&
          near(got[2].components[1], 0.75) && near(got[3].number(), 0.5) &&
          near(got[5].components[0], 1.0) && got[7].type == Type::Vector &&
          near(got[8].number(), 0.5) && got[9].integer == 1 && near(got[10].components[1], 2.0),
          "the getter answers shape, size, glow, brightness and local position");

    // A rule the region does not know stops the list; one it only reads past
    // does not.
    Entity lone = cube(3);
    host.root = [](const Entity&) -> const Entity* { return nullptr; };
    changes = region::set_prim_params({&lone}, {
        I(23), I(1), V(1, 1, 1), F(1.0), F(10.0), F(0.75), I(27), S("lit"), I(999), I(27), S("never")}, host);
    check(lone.name == "lit" && !lone.light.empty(), "a light is set and the name after it taken; an unknown rule ends the list");
    const auto lit = region::get_prim_params({&lone}, {I(23)}, host);
    check(lit.size() == 5 && lit[0].integer == 1 && near(lit[1].components[2], 1.0) && near(lit[2].number(), 1.0) &&
          near(lit[3].number(), 10.0) && near(lit[4].number(), 0.75), "a script reads the light back");
    changes = region::set_prim_params({&lone}, {
        I(21), I(1), I(2), F(0.3), F(2.0), F(1.5), F(1.0), V(0.5, 0, -1)}, host);
    const auto bent = region::get_prim_params({&lone}, {I(21), I(9)}, host);
    check(homeworldz::scene::is_flexible(lone) && region::changed_event_bits(cube(3), lone) == 0x04 &&
          bent.size() >= 8 && bent[0].integer == 1 && bent[1].integer == 2 && near(bent[2].number(), 0.3) &&
          near(bent[3].number(), 2.0) && near(bent[4].number(), 1.5) && near(bent[5].number(), 1.0) &&
          near(bent[6].components[2], -1.0) && bent[7].integer == 0,
          "a prim made flexible says so, is still a box, and has changed shape");
    changes = region::set_prim_params({&lone}, {
        I(9), I(1), I(0), V(0, 1, 0), F(0.0), V(0, 0, 0), V(1, 1, 0), V(0, 0, 0)}, host);
    check(homeworldz::scene::is_flexible(lone) && !lone.flexible.empty(), "it stays flexible as a cylinder");
    changes = region::set_prim_params({&lone}, {
        I(9), I(3), I(0), V(0, 1, 0), F(0.0), V(0, 0, 0), V(0, 1, 0)}, host);
    check(region::get_prim_params({&lone}, {I(21)}, host)[0].integer == 0, "but not as a sphere");
    changes = region::set_prim_params({&lone}, {I(23), I(0), V(0, 0, 0), F(0.0), F(0.0), F(0.0)}, host);
    check(lone.light.empty() && region::get_prim_params({&lone}, {I(23)}, host)[0].integer == 0, "a light goes out");

    // A physical object is not placed by a script.
    lone.physical = true;
    lone.position = {10, 10, 10};
    changes = region::set_prim_params({&lone}, {I(6), V(50, 50, 50)}, host);
    check(near(lone.position.x, 10) && changes.empty(), "a physical object stays where physics has it");
}

void particles() {
    const auto I = [](std::int32_t v) { return Value::make_integer(v); };
    const auto F = [](double v) { return Value::make_float(v); };
    const auto resolve = [](const std::string& name) { return name; };
    check(region::pack_particle_system({}, resolve, "").empty(), "no rules is no particles");
    // Pattern explode, two particles a burst, a second apart, with an
    // acceleration that goes down.
    const auto legacy = region::pack_particle_system(
        {I(9), I(2), I(15), I(2), I(13), F(1.0), I(8), Value::make_vector(0, 0, -1.5), I(7), F(2.5),
         I(0), I(0x103), I(1), Value::make_vector(1, 0.5, 0), I(2), F(0.5),
         I(12), Value::make_string("89556747-24cb-43ed-920b-47caed15465f")},
        resolve, "");
    const auto at = [&](std::size_t index) { return static_cast<unsigned>(legacy[index]); };
    check(legacy.size() == 86, "the plain block is the 86 bytes viewers take as the old form");
    check(at(8) == 2, "the pattern");
    check(at(15) == 0 && at(16) == 1, "a burst each second, in 8.8 fixed point");
    check(at(23) == 2, "particles in a burst");
    // Acceleration z of -1.5 is (256 - 1.5) * 128 = 32576 = 0x7F40.
    check(at(34) == 0x40 && at(35) == 0x7F, "a negative acceleration is offset to be unsigned");
    check(at(36) == 0x89 && at(37) == 0x55, "the texture");
    check(at(68) == 0x03 && at(69) == 0x01, "the particle flags");
    check(at(72) == 0x80 && at(73) == 0x02, "a particle lives two and a half seconds");
    check(at(74) == 255 && at(75) == 128 && at(76) == 0 && at(77) == 128, "start colour and alpha, as they are");
    // Glow needs the longer form: each half behind its length.
    const auto glowing = region::pack_particle_system({I(26), F(1.0)}, resolve, "");
    check(glowing.size() == 4 + 68 + 4 + 20 && static_cast<unsigned>(glowing[0]) == 68 &&
          static_cast<unsigned>(glowing[72]) == 20 && static_cast<unsigned>(glowing[78]) == 0x01 &&
          static_cast<unsigned>(glowing[94]) == 255,
          "a glow puts the block in its longer form and sets the flag that says so");
    check(region::pack_particle_system({I(9), F(1.0)}, resolve, "").empty() &&
          region::pack_particle_system({I(99), I(1)}, resolve, "").empty(),
          "a rule of the wrong type, or an unknown one, makes no particles");
}

void rays() {
    using homeworldz::scene::Vector3;
    const auto near_to = [](double a, double b) { return std::abs(a - b) < 1e-6; };
    // Straight down onto a metre cube at the origin.
    const auto top = region::ray_hits_box({0, 0, 5}, {0, 0, -5}, {0, 0, 0}, {1, 1, 1}, {});
    check(top && near_to(top->fraction, 0.45) && near_to(top->point.z, 0.5) && near_to(top->normal.z, 1.0),
          "a ray from above meets the top face");
    const auto under = region::ray_hits_box({0, 0, -5}, {0, 0, 5}, {0, 0, 0}, {1, 1, 1}, {});
    check(under && near_to(under->point.z, -0.5) && near_to(under->normal.z, -1.0),
          "a ray from below meets the bottom face, which looks down");
    check(!region::ray_hits_box({2, 0, 5}, {2, 0, -5}, {0, 0, 0}, {1, 1, 1}, {}), "one to the side misses");
    check(!region::ray_hits_box({0, 0, 5}, {0, 0, 1}, {0, 0, 0}, {1, 1, 1}, {}), "one that stops short misses");
    check(!region::ray_hits_box({0, 0, 0}, {0, 0, 5}, {0, 0, 0}, {1, 1, 1}, {}), "one from inside does not hit its own box");
    // A box 4 long turned a quarter about z lies along y: a ray along x at
    // y = 1.5 meets it only because it is turned, on a face that now looks
    // down x.
    const double quarter = std::sqrt(0.5);
    const auto turned = region::ray_hits_box({-5, 1.5, 0}, {5, 1.5, 0}, {0, 0, 0}, {4, 1, 1}, {0, 0, quarter});
    check(turned && near_to(turned->point.x, -0.5) && near_to(turned->normal.x, -1.0),
          "a turned box is met where it stands, and its face looks back along the ray");
    check(!region::ray_hits_box({-5, 1.5, 0}, {5, 1.5, 0}, {0, 0, 0}, {4, 1, 1}, {}),
          "and the same box unturned is missed");
}

} // namespace

int main() {
    particles();
    rays();
    faces();
    colours();
    textures();
    rules();
    if (failures == 0) std::cout << "script prim tests passed\n";
    return failures == 0 ? 0 : 1;
}
