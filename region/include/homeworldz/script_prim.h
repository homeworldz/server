#pragma once

// What a script reads and changes of a prim: the colour, texture and mapping
// of its faces, and the rules of llSetPrimitiveParams and its getter.
//
// Everything here works on scene entities alone. Telling viewers, physics and
// storage what changed is the region's part; each setter reports what kind of
// change it made so the region knows whom to tell.

#include "homeworldz/scene.h"
#include "homeworldz/script/bytecode.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace homeworldz::region {

// ALL_SIDES.
inline constexpr std::int32_t all_sides = -1;

// How many faces a prim has, as llGetNumberOfSides counts them: from its
// shape, its cuts and its hollow. A mesh says how many it has only in its
// asset, which is not read here, so a mesh answers the most a prim can have.
std::int32_t prim_face_count(const scene::Entity& prim);

struct FaceColor {
    double red{1.0}, green{1.0}, blue{1.0}, alpha{1.0};
};
// One face's colour, or with ALL_SIDES the average over the prim's faces.
FaceColor face_color(const scene::Entity& prim, std::int32_t face);
// A face out of range changes nothing and answers false.
bool set_face_color(scene::Entity& prim, std::int32_t face,
                    const std::optional<std::array<double, 3>>& rgb,
                    const std::optional<double>& alpha);

// The texture asset on a face; with ALL_SIDES, on the first.
std::string face_texture(const scene::Entity& prim, std::int32_t face);
bool set_face_texture(scene::Entity& prim, std::int32_t face, std::string_view texture_id);

struct FaceMapping {
    double scale_s{1.0}, scale_t{1.0};
    double offset_s{}, offset_t{};
    double rotation{};
};
FaceMapping face_mapping(const scene::Entity& prim, std::int32_t face);
bool set_face_mapping(scene::Entity& prim, std::int32_t face,
                      const std::optional<std::array<double, 2>>& scale,
                      const std::optional<std::array<double, 2>>& offset,
                      const std::optional<double>& rotation);

// What a change calls for.
enum PrimChange : unsigned {
    prim_changed = 1,      // viewers must be told
    prim_reshaped = 2,     // its physics body must be rebuilt
    prim_reframed = 4,     // a root moved or turned: its children follow
    prim_text_changed = 8, // hover text only
    // What the prim's scripts hear of it in a changed event: these four are
    // the CHANGED_ bits moved up by prim_event_shift.
    prim_recoloured = 0x02 << 8,
    prim_shape_changed = 0x04 << 8,
    prim_scale_changed = 0x08 << 8,
    prim_retextured = 0x10 << 8,
};
inline constexpr unsigned prim_event_shift = 8;
// The CHANGED_ bits a change calls for; none for one scripts hear nothing of.
constexpr std::int32_t changed_event_bits(unsigned changes) {
    return static_cast<std::int32_t>((changes >> prim_event_shift) & 0x1E);
}
// The same bits for a prim edited from outside a script, by what differs
// between how it was and how it is: colour, shape, scale, texture.
std::int32_t changed_event_bits(const scene::Entity& before, const scene::Entity& after);
using PrimChanges = std::map<scene::EntityId, unsigned>;

// What the rules need of the region.
struct PrimHost {
    // The prims a link number names, as seen from the calling prim.
    std::function<std::vector<scene::Entity*>(std::int32_t link)> linked;
    // The root of the object a prim is linked into; nothing for a prim that
    // is a root itself.
    std::function<const scene::Entity*(const scene::Entity& prim)> root;
    // The asset a texture name or key stands for; empty when it is neither a
    // texture in the calling prim nor a key.
    std::function<std::string(const std::string& name)> texture;
    // The edges of the region a root may be put within.
    double region_size_x{256.0};
    double region_size_y{256.0};
    // Whether the land at a place lets a root come there. Unset lets it.
    std::function<bool(const scene::Entity& root, const scene::Vector3& to)> admits;
};

// llSetPrimitiveParams and its kin. Rules are applied in order to `targets`
// (PRIM_LINK_TARGET names others) and stop at the first that is unknown or
// malformed, as Second Life stops.
PrimChanges set_prim_params(std::vector<scene::Entity*> targets,
                            const std::vector<script::Value>& rules, const PrimHost& host);

// llGetPrimitiveParams and its kin: the answers in order, with nothing for a
// rule the region keeps no answer to.
std::vector<script::Value> get_prim_params(std::vector<scene::Entity*> targets,
                                           const std::vector<script::Value>& rules,
                                           const PrimHost& host);

// llParticleSystem's rules as the block a viewer reads from an object update.
// Empty for no rules, which is how a script turns its particles off, and for
// rules that are malformed. `texture` resolves a name as PrimHost::texture
// does; `own_id` is the emitting prim, the target when the one named is not a
// key.
std::vector<std::byte> pack_particle_system(
    const std::vector<script::Value>& rules,
    const std::function<std::string(const std::string& name)>& texture, std::string_view own_id);

// Where the line from `start` to `end` first enters a box of `scale` centred
// on `center` and turned by `rotation`: how far along the line (0 to 1), the
// point, and the way the face it enters by looks. Nothing for a line that
// misses, or one that starts inside.
struct RayBoxHit {
    double fraction{};
    scene::Vector3 point;
    scene::Vector3 normal;
};
std::optional<RayBoxHit> ray_hits_box(const scene::Vector3& start, const scene::Vector3& end,
                                      const scene::Vector3& center, const scene::Vector3& scale,
                                      const scene::Vector3& rotation);

} // namespace homeworldz::region
