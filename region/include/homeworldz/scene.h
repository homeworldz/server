#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <array>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace homeworldz::scene {

using EntityId = std::uint64_t;

constexpr std::uint32_t permission_transfer = 0x00002000;
constexpr std::uint32_t permission_modify = 0x00004000;
constexpr std::uint32_t permission_copy = 0x00008000;
constexpr std::uint32_t permission_export = 0x00010000;
constexpr std::uint32_t permission_move = 0x00080000;
constexpr std::uint32_t permission_all = permission_transfer | permission_modify |
    permission_copy | permission_move;
constexpr std::uint32_t permission_creator = permission_all | permission_export;

constexpr std::uint8_t permission_field_base = 0x01;
constexpr std::uint8_t permission_field_owner = 0x02;
constexpr std::uint8_t permission_field_group = 0x04;
constexpr std::uint8_t permission_field_everyone = 0x08;
constexpr std::uint8_t permission_field_next_owner = 0x10;

struct Vector3 {
    double x{};
    double y{};
    double z{};
};

struct TaskInventoryItem {
    std::string item_id;
    std::string asset_id;
    std::string creator_id;
    std::string owner_id;
    std::string last_owner_id;
    std::string group_id;
    std::string name;
    std::string description;
    std::int8_t asset_type{-1};
    std::int8_t inventory_type{-1};
    std::uint32_t flags{};
    std::uint32_t base_permissions{};
    std::uint32_t current_permissions{};
    std::uint32_t group_permissions{};
    std::uint32_t everyone_permissions{};
    std::uint32_t next_permissions{};
    std::uint8_t sale_type{};
    std::int32_t sale_price{};
    std::uint64_t creation_date{};
    // A script's running state as it arrived with the object (from
    // inventory, from another region, from the object it was copied from):
    // opaque bytes the script runtime wrote. Held only until the script is
    // started from it, and never stored with the scene.
    std::string script_state;
};

// One script's captured state, and the script it belongs to: the object it is
// in and its item in that object's contents. How state is kept across a region
// restart, and how it travels with a wearer.
struct ScriptState {
    std::string object_id;
    std::string item_id;
    std::string state;
    bool operator==(const ScriptState&) const = default;
};

struct EffectivePermissions {
    std::uint32_t owner{};
    std::uint32_t next_owner{};
};

// One of the named values scripts keep with an object (llLinksetDataWrite),
// and the password it was written with, if any.
struct LinksetDatum {
    std::string value;
    std::string pass;
};
using LinksetData = std::map<std::string, LinksetDatum>;

constexpr std::uint8_t path_line = 0x10;
constexpr std::uint8_t path_flexible = 0x80;

// What a viewer draws from its own models: the kind of thing a plant is, as
// the protocol's PCode numbers them. A viewer makes the second kind of tree.
constexpr std::uint8_t plant_grass = 95;
constexpr std::uint8_t plant_new_tree = 111;
constexpr std::uint8_t plant_tree = 255;

struct Entity {
    EntityId id{};
    std::string name;
    Vector3 position;
    Vector3 velocity;
    std::string object_id;
    std::string owner_id;
    Vector3 scale{1.0, 1.0, 1.0};
    std::uint8_t material{3};
    std::string creator_id;
    std::uint32_t base_permissions{permission_creator};
    std::uint32_t owner_permissions{permission_creator};
    std::uint32_t group_permissions{};
    std::uint32_t everyone_permissions{};
    std::uint32_t next_owner_permissions{permission_all};
    std::uint64_t creation_date{};
    Vector3 rotation;
    std::string description;
    std::vector<std::byte> texture_entry;
    bool avatar_flying{};
    bool physical{};
    bool phantom{};
    bool temporary{};
    std::uint8_t physics_shape_type{};
    double physics_density{1000.0};
    double physics_friction{0.6};
    double physics_restitution{0.5};
    double physics_gravity_multiplier{1.0};
    std::uint8_t path_curve{0x10};
    std::uint8_t profile_curve{0x01};
    std::uint16_t path_begin{};
    std::uint16_t path_end{};
    std::uint8_t path_scale_x{100};
    std::uint8_t path_scale_y{100};
    std::uint8_t path_shear_x{};
    std::uint8_t path_shear_y{};
    std::uint8_t path_twist{};
    std::uint8_t path_twist_begin{};
    std::uint8_t path_radius_offset{};
    std::uint8_t path_taper_x{};
    std::uint8_t path_taper_y{};
    std::uint8_t path_revolutions{};
    std::uint8_t path_skew{};
    std::uint16_t profile_begin{};
    std::uint16_t profile_end{};
    std::uint16_t profile_hollow{};
    EntityId parent_id{};
    Vector3 local_position;
    Vector3 local_rotation;
    std::uint16_t task_inventory_serial{};
    std::vector<TaskInventoryItem> task_inventory;
    // A sculpted or mesh prim: the asset whose bytes shape it, and the sculpt
    // type byte viewers read (5 = mesh, ADR 0033). Empty id means an ordinary
    // parametric prim.
    std::string sculpt_id;
    std::uint8_t sculpt_type{};
    // glTF materials assigned per face, as (face index, material asset id).
    //
    // This is what carries the things a TextureEntry cannot say — two-sidedness
    // above all, without which single-sided hair cards lose half their faces to
    // backface culling. It rides ObjectUpdate's ExtraParams as the render
    // material block (0x80), which holds at most fourteen entries, and a face
    // with no entry keeps the TextureEntry alone.
    std::vector<std::pair<std::uint8_t, std::string>> face_materials;
    // Worn on an avatar. `attachment_point` is the viewer's point number with
    // ATTACHMENT_ADD already stripped; zero means this entity is not an
    // attachment, which is the only test any caller should make. When it is
    // set, `parent_id` is the wearer's avatar entity and `local_position` /
    // `local_rotation` are the offset from the attachment joint.
    std::uint8_t attachment_point{};
    // The inventory item being worn, on the root prim only. Detach reports it
    // back to the viewer, and it is how a second Wear of the same item is
    // recognised as a re-wear rather than a second copy.
    std::string attachment_item_id;
    // The seat `llSitTarget` put on this prim: an offset from the prim's centre
    // and a rotation, both in the prim's own space.
    //
    // A zero offset means no sit target, which is not a shortcut — it is LSL's
    // own rule, where `llSitTarget(ZERO_VECTOR, ZERO_ROTATION)` is how a script
    // takes a seat away. Keeping that rule means there is one answer to "does
    // this prim seat anyone", rather than a flag that can disagree with the
    // offset beside it.
    Vector3 sit_target_position;
    Vector3 sit_target_rotation;
    // What else a sit script sets on its prim (ADR 0040): the pie-menu label
    // for sitting (llSetSitText), what a left click does (llSetClickAction,
    // 1 = sit), and where the viewer puts its camera while seated here
    // (llSetCameraEyeOffset / llSetCameraAtOffset, in the prim's frame).
    // The text a script floats over the prim (llSetText), and its colour as
    // red, green, blue and opacity. Empty for none.
    std::string hover_text;
    std::array<std::uint8_t, 4> hover_color{};
    // What a script has set going on the prim, which each viewer draws or
    // plays for itself: a spin (llTargetOmega; radians a second about each
    // axis), a particle system in the form viewers read (llParticleSystem),
    // and a sound that goes on playing (llLoopSound) with its volume, flags
    // and reach.
    Vector3 omega;
    std::vector<std::byte> particle_system;
    // A texture a script has set moving over the prim's faces
    // (llSetTextureAnim), in the 16 bytes viewers read. Empty for none.
    std::vector<std::byte> texture_animation;
    // The named values its scripts keep (the llLinksetData functions). On
    // the root prim of a linkset only.
    LinksetData linkset_data;
    std::string sound_id;
    double sound_gain{};
    std::uint8_t sound_flags{};
    double sound_radius{};
    // A flexible path and a light, in the 16 bytes viewers read
    // (extra_params.h). Empty for none. A prim bends only while its path is
    // path_flexible too: see is_flexible.
    std::vector<std::byte> flexible;
    std::vector<std::byte> light;
    // One of the plant_ kinds above, and which species of it. Zero is a prim.
    std::uint8_t plant{};
    std::uint8_t species{};
    std::string sit_text;
    // The pie menu's label for touching, from llSetTouchText, and where a
    // touch on this prim goes, from llPassTouches: 0 to the root when no
    // script here handles touches, 1 always, 2 never.
    std::string touch_text;
    std::uint8_t pass_touches{};
    // llVolumeDetect: a phantom object that still tells its scripts what
    // enters and leaves it. Kept on the root, with phantom set beside it.
    bool volume_detect{};
    // llPassCollisions: a collision with this child prim is told to the
    // root's scripts as well as its own.
    bool pass_collisions{};
    // What scripts have the object doing, a vehicle or a steady force or
    // target, as motion::encode writes it. On the root only.
    std::string motion;
    std::uint8_t click_action{};
    Vector3 camera_eye_offset;
    Vector3 camera_at_offset;
};

// Whether a script has put a seat on this prim. The offset carries the answer;
// see the note on Entity::sit_target_position.
bool has_sit_target(const Entity& entity);

inline bool is_plant(std::uint8_t code) {
    return code == plant_grass || code == plant_new_tree || code == plant_tree;
}

// The path is what decides, as it is in a viewer: archives hold many solid
// prims with a flexible block left over from an old edit.
inline bool is_flexible(const Entity& entity) { return entity.path_curve == path_flexible; }

// Whether anything can bump into the prim, its object not being phantom. A
// flexible prim bends only in viewers, each in its own way, so nothing here
// knows where it is; plants are walked through as in Second Life.
inline bool has_solid_shape(const Entity& entity) {
    return entity.physics_shape_type != 0x01 && !is_flexible(entity) && entity.plant == 0;
}

// Rotations here are a quaternion's x, y and z with w implied non-negative, as
// every Entity rotation is stored.
Vector3 rotate_vector(Vector3 value, Vector3 rotation);
// left * right: the rotation `right` applied in the frame `left` describes.
Vector3 multiply_rotations(Vector3 left, Vector3 right);

struct RayIntersection {
    Vector3 position;
    Vector3 normal;
};

bool apply_permission_update(
    Entity& entity, std::string_view agent_id, std::uint8_t field, bool set,
    std::uint32_t mask);

bool apply_task_inventory_update(
    TaskInventoryItem& item, std::string_view name, std::string_view description,
    std::uint32_t flags, std::uint32_t owner_permissions,
    std::uint32_t group_permissions, std::uint32_t everyone_permissions,
    std::uint32_t next_permissions, std::uint8_t sale_type, std::int32_t sale_price);

EffectivePermissions effective_permissions(const Entity& entity);

std::optional<RayIntersection> intersect_box(
    Vector3 ray_start, Vector3 ray_end, Vector3 center, Vector3 scale);

void establish_link(Entity& child, const Entity& root);
void update_linked_world_transform(Entity& child, const Entity& root);
void scale_linked_child(Entity& child, Vector3 factors);

class Scene {
public:
    EntityId create(std::string name, Vector3 position = {}, Vector3 velocity = {});
    bool remove(EntityId id);
    Entity* find(EntityId id);
    const Entity* find(EntityId id) const;
    void step(double seconds);
    void restore(std::uint64_t revision, std::vector<Entity> entities);
    // Ids from here on are at least `first`; never moves the counter back.
    void reserve_ids_from(EntityId first);
    // Moves an entity, state and all, to a newly allocated id and returns it.
    // 0 if there is no such entity. Nothing may name the old id as its parent.
    EntityId renumber(EntityId id);

    std::size_t size() const { return entities_.size(); }
    std::uint64_t revision() const { return revision_; }
    std::uint64_t simulation_steps() const { return simulation_steps_; }
    const std::unordered_map<EntityId, Entity>& entities() const { return entities_; }

private:
    EntityId next_id_{1};
    std::uint64_t revision_{};
    std::uint64_t simulation_steps_{};
    std::unordered_map<EntityId, Entity> entities_;
};

EffectivePermissions effective_permissions(const Scene& scene, const Entity& selected);
// The same for every object at once, keyed by root id, in one pass over the
// scene. The one above searches the scene each time: for sending many objects,
// that held a region of 43,000 prims up for most of a minute.
std::unordered_map<EntityId, EffectivePermissions> linkset_permissions(const Scene& scene);
// What each entity has directly beneath it, in one pass.
std::unordered_map<EntityId, std::vector<const Entity*>> children_by_parent(const Scene& scene);

// Where a region starts numbering its entities, taken from its UUID: the first
// and last four hex digits as one 32-bit value, mapped into the middle half of
// the 32-bit range. A viewer names objects by (region, 32-bit local id), and
// Firestorm re-homes a seat's rider with the seat, so a rider whose id is the
// same in both regions is never remapped and loses its attachments. Halcyon
// starts each region at a random point in the same range; this is the same
// spread, made repeatable. 0 for a string that is not a UUID.
EntityId local_id_seed(std::string_view region_uuid);

} // namespace homeworldz::scene
