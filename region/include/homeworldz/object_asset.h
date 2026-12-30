#pragma once

#include "homeworldz/scene.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace homeworldz::asset {

struct ObjectAsset {
    std::string name;
    std::string creator_id;
    scene::Vector3 scale;
    scene::Vector3 rotation;
    std::uint8_t material{};
    std::string description;
    std::uint8_t physics_shape_type{};
    double physics_density{1000.0};
    double physics_friction{0.6};
    double physics_restitution{0.5};
    double physics_gravity_multiplier{1.0};
    std::vector<std::byte> texture_entry;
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
    bool physical{};
    bool phantom{};
    std::uint32_t base_permissions{scene::permission_creator};
    std::uint32_t owner_permissions{scene::permission_creator};
    std::uint32_t group_permissions{};
    std::uint32_t everyone_permissions{};
    std::uint32_t next_owner_permissions{scene::permission_all};
    std::uint16_t task_inventory_serial{};
    std::vector<scene::TaskInventoryItem> task_inventory;
    scene::Vector3 local_position;
    scene::Vector3 local_rotation;
    // Mesh and sculpted prims: the shaping asset and the sculpt type byte
    // (5 = mesh, ADR 0033). Empty id is an ordinary parametric prim.
    std::string sculpt_id;
    std::uint8_t sculpt_type{};
    // glTF materials by face, as (face index, material asset id). Stored with
    // the object because publishing assigns them and this asset is written
    // immediately afterwards — a field the asset cannot hold is a field that
    // never survives to be sent.
    std::vector<std::pair<std::uint8_t, std::string>> face_materials;
    // What the material ids in the texture entry stand for: the normal and
    // specular maps, by id, as the LLSD binary render_material.h defines. A
    // region keeps these for itself, so an object takes along what it needs.
    // An id is the hash of its definition; whoever reads one checks it.
    std::vector<std::pair<std::string, std::vector<std::byte>>> render_materials;
    // The seat a script put on the prim. Carried by the asset so that a take,
    // a rez, and a border crossing all preserve it — a seat that survived
    // being taken but not being crossed would be a strange thing to explain.
    scene::Vector3 sit_target_position;
    scene::Vector3 sit_target_rotation;
    // The rest of what a sit script sets on its prim (ADR 0040), carried for
    // the same reason.
    // The text a script floats over the prim (llSetText), and its colour as
    // red, green, blue and opacity. Empty for none.
    std::string hover_text;
    std::array<std::uint8_t, 4> hover_color{};
    // A script's spin, particles and looping sound on the prim.
    scene::Vector3 omega;
    std::vector<std::byte> particle_system;
    std::vector<std::byte> texture_animation;
    std::vector<std::byte> flexible;
    std::vector<std::byte> light;
    std::uint8_t plant{};
    std::uint8_t species{};
    scene::LinksetData linkset_data;
    std::string sound_id;
    double sound_gain{};
    std::uint8_t sound_flags{};
    double sound_radius{};
    std::string sit_text;
    std::string touch_text;
    std::uint8_t pass_touches{};
    bool volume_detect{};
    std::string motion;
    bool pass_collisions{};
    std::uint8_t click_action{};
    scene::Vector3 camera_eye_offset;
    scene::Vector3 camera_at_offset;
    // Where a worn object sat when it was taken off: the joint, and the root's
    // offset from it. Its rotation is the root's `rotation`, which for a worn
    // object is relative to the joint. Zero is a never-worn object.
    std::uint8_t attachment_point{};
    scene::Vector3 attached_position;
};

struct LinksetAsset {
    ObjectAsset root;
    std::vector<ObjectAsset> children;
};

// The texture asset UUIDs a viewer TextureEntry names: the default texture
// and every per-face exception, in encounter order, deduplicated, with the
// zero UUID (the format's "none") dropped. Only the texture section is read;
// the colors, repeats, and bump sections that follow carry no asset
// references. Used to walk an object's reference closure (ADR 0026).
std::vector<std::string> texture_entry_texture_ids(std::span<const std::byte> texture_entry);

// The normal and specular material ids a TextureEntry names, deduplicated.
std::vector<std::string> texture_entry_material_ids(std::span<const std::byte> texture_entry);

// Every asset a prim needs in order to look and sound as it does, with its
// type, but for the maps of its render materials: textures, its mesh or sculpt,
// glTF materials, its sound and the picture on its particles. What is in its
// contents is not included.
std::vector<std::pair<std::string, int>> assets_shown(const scene::Entity& prim);
std::vector<std::pair<std::string, int>> assets_shown(const ObjectAsset& prim);

std::optional<ObjectAsset> parse_object_asset(std::span<const std::byte> content);
std::optional<LinksetAsset> parse_linkset_asset(std::span<const std::byte> content);
// What a script in an object's contents is doing right now, as the bytes the
// script runtime captures; empty for a script that is not running. Given to
// serialize_linkset_asset where the object is leaving the scene with its
// scripts mid-flight (a take, a crossing), so the state goes with it. A
// parsed asset carries each one back in TaskInventoryItem::script_state.
using ScriptStateSource =
    std::function<std::string(const scene::Entity&, const scene::TaskInventoryItem&)>;

// The definition behind a material id in a texture entry; empty if unknown.
using MaterialSource = std::function<std::vector<std::byte>(const std::string&)>;

std::string serialize_linkset_asset(
    const scene::Entity& root, std::span<const scene::Entity* const> children = {},
    const ScriptStateSource& script_state = {}, const MaterialSource& materials = {});

} // namespace homeworldz::asset
