#include <cmath>
#include "homeworldz/object_asset.h"
#include "homeworldz/llsd_binary.h"
#include "homeworldz/render_material.h"
#include "homeworldz/texture_entry.h"
#include "homeworldz/viewer_protocol.h"

#include <algorithm>
#include <span>
#include <vector>

#include <array>
#include <string>

static int mesh_wrapper_chain();
static int materials_travel();

int main() {
    const std::string json = R"({"format":"homeworldz-object-v1","creatorId":"10000000-0000-4000-8000-000000000001","name":"Prism","scale":[0.500000,0.500000,0.500000],"rotation":[0.000000,0.000000,0.382683],"description":"Round \"prim\"","material":3,"physicsShapeType":2,"physicsDensity":125.000000,"physicsFriction":0.700000,"physicsRestitution":0.250000,"physicsGravityMultiplier":1.500000,"textureEntry":"aabbcc","pathCurve":16,"profileCurve":1,"pathBegin":0,"pathEnd":0,"pathScaleX":200,"pathScaleY":100,"pathShearX":206,"pathShearY":0,"pathTwist":0,"pathTwistBegin":0,"pathRadiusOffset":0,"pathTaperX":0,"pathTaperY":0,"pathRevolutions":0,"pathSkew":0,"profileBegin":0,"profileEnd":0,"profileHollow":0,"physical":true,"phantom":false,"basePermissions":647168})";
    const auto bytes = std::span(reinterpret_cast<const std::byte*>(json.data()), json.size());
    const auto asset = homeworldz::asset::parse_object_asset(bytes);
    if (!asset || asset->scale.x != 0.5 || asset->rotation.z != 0.382683 ||
        asset->material != 3 || asset->physics_shape_type != 2 ||
        asset->physics_density != 125.0 || asset->physics_friction != 0.7 ||
        asset->physics_restitution != 0.25 || asset->physics_gravity_multiplier != 1.5 ||
        asset->texture_entry != std::vector<std::byte>{std::byte{0xaa}, std::byte{0xbb}, std::byte{0xcc}} ||
        asset->path_curve != 0x10 || asset->profile_curve != 0x01 || asset->path_scale_x != 200 ||
        asset->path_scale_y != 100 || asset->path_shear_x != 0xce || !asset->physical || asset->phantom ||
        asset->description != "Round \"prim\"")
        return 1;
    auto no_texture_json = json;
    const std::string texture_text = "\"textureEntry\":\"aabbcc\",";
    const auto texture_field = no_texture_json.find(texture_text);
    if (texture_field == std::string::npos) return 1;
    no_texture_json.erase(texture_field, texture_text.size());
    const auto no_texture = homeworldz::asset::parse_object_asset(std::span(
        reinterpret_cast<const std::byte*>(no_texture_json.data()), no_texture_json.size()));
    if (!no_texture || !no_texture->texture_entry.empty()) return 1;
    const std::string invalid = R"({"format":"homeworldz-object-v1","scale":[0,1,1],"rotation":[0,0,0],"description":"","material":3})";
    if (homeworldz::asset::parse_object_asset(
            std::span(reinterpret_cast<const std::byte*>(invalid.data()), invalid.size())))
        return 1;
    homeworldz::scene::Entity root;
    root.id = 10;
    root.name = "Root Prim";
    root.creator_id = "10000000-0000-4000-8000-000000000001";
    root.scale = {1.0, 2.0, 3.0};
    root.rotation = {0.0, 0.0, 0.25};
    root.owner_permissions = 0x0008e000;
    root.task_inventory_serial = 7;
    root.task_inventory.push_back({
        "30000000-0000-4000-8000-000000000003",
        "40000000-0000-4000-8000-000000000004",
        root.creator_id, "50000000-0000-4000-8000-000000000005",
        "60000000-0000-4000-8000-000000000006",
        "00000000-0000-0000-0000-000000000000", "Surface Texture", "Task content",
        0, 0, 0x01020304, 0x0008e000, 0x0008a000, 0, 0x00008000, 0x00002000,
        1, 25, 1234567890});
    homeworldz::scene::Entity child;
    child.id = 11;
    child.parent_id = root.id;
    child.name = "Child Prim";
    child.creator_id = "20000000-0000-4000-8000-000000000002";
    child.scale = {0.5, 0.75, 1.0};
    child.local_position = {2.0, -3.0, 4.0};
    child.local_rotation = {0.125, 0.0, -0.25};
    child.next_owner_permissions = 0x00082000;
    child.task_inventory_serial = 2;
    child.task_inventory.push_back(root.task_inventory.front());
    child.task_inventory.front().name = "Child Texture";
    // A seat on the child, none on the root: a take must carry the seat with
    // the prim that has it and must not invent one on the prim that does not.
    child.sit_target_position = {0.0, 0.4, 0.6};
    child.sit_target_rotation = {0.0, 0.0, -0.5};
    child.sit_text = "Lounge";
    child.click_action = 1;
    child.hover_text = "Sit \"here\"";
    child.hover_color = {10, 20, 30, 255};
    child.omega = {0.0, 0.5, -2.0};
    child.particle_system = {std::byte{0x01}, std::byte{0xFE}};
    child.texture_animation = {std::byte{0x03}, std::byte{0xFF}};
    child.sound_id = "89556747-24cb-43ed-920b-47caed15465f";
    child.sound_gain = 0.25;
    child.sound_flags = 1;
    child.sound_radius = 12.0;
    child.touch_text = "Ring";
    child.pass_touches = 1;
    child.pass_collisions = true;
    root.motion = "1 2 3";
    child.camera_eye_offset = {-1.5, 0.0, 1.0};
    child.camera_at_offset = {1.0, 0.0, 0.25};
    const std::array<const homeworldz::scene::Entity*, 1> children{&child};
    // Taken off a joint, the root keeps the joint, its offset, and the rotation
    // it wore at - not its world rotation - so the next wear puts it back.
    {
        auto worn = root;
        worn.attachment_point = 2;
        worn.local_position = {-0.33013, 0.25947, 0.15929};
        worn.local_rotation = {0.5, -0.25, 0.125};
        const auto worn_text = homeworldz::asset::serialize_linkset_asset(worn, children);
        const auto taken_off = homeworldz::asset::parse_linkset_asset(std::span(
            reinterpret_cast<const std::byte*>(worn_text.data()), worn_text.size()));
        if (!taken_off || taken_off->root.attachment_point != 2 ||
            std::abs(taken_off->root.attached_position.x + 0.33013) > 1e-5 ||
            std::abs(taken_off->root.attached_position.z - 0.15929) > 1e-5 ||
            taken_off->root.rotation.x != 0.5 || taken_off->root.rotation.z != 0.125 ||
            taken_off->children.size() != 1 || taken_off->children[0].attachment_point != 0)
            return 1;
    }
    // A script's running state goes into the document only where one is
    // offered, only for a script, and comes back byte for byte.
    {
        auto scripted = root;
        scripted.task_inventory.push_back(scripted.task_inventory.front());
        scripted.task_inventory.back().item_id = "70000000-0000-4000-8000-000000000007";
        scripted.task_inventory.back().name = "Script";
        scripted.task_inventory.back().asset_type = 10;
        scripted.task_inventory.back().inventory_type = 10;
        std::string state;
        for (int byte = 0; byte < 256; ++byte) state.push_back(static_cast<char>(byte));
        int asked = 0;
        const auto with_state = homeworldz::asset::serialize_linkset_asset(
            scripted, {},
            [&](const homeworldz::scene::Entity&, const homeworldz::scene::TaskInventoryItem& item) {
                ++asked;
                return item.name == "Script" ? state : std::string("never written");
            });
        const auto parsed = homeworldz::asset::parse_linkset_asset(std::span(
            reinterpret_cast<const std::byte*>(with_state.data()), with_state.size()));
        if (asked != 1 || !parsed || parsed->root.task_inventory.size() != 2 ||
            !parsed->root.task_inventory[0].script_state.empty() ||
            parsed->root.task_inventory[1].script_state != state ||
            parsed->root.task_inventory[1].name != "Script")
            return 120;
        // Held on the item, it is not written back: only a running script's
        // state, asked for, ever is.
        scripted.task_inventory.back().script_state = state;
        const auto without = homeworldz::asset::serialize_linkset_asset(scripted);
        if (without.find("scriptState") != std::string::npos) return 121;
        // A state that does not read is dropped, and the item still parses.
        auto broken = with_state;
        broken.replace(broken.find("\"scriptState\":\"") + 15, 2, "zz");
        const auto survived = homeworldz::asset::parse_linkset_asset(std::span(
            reinterpret_cast<const std::byte*>(broken.data()), broken.size()));
        if (!survived || survived->root.task_inventory.size() != 2 ||
            !survived->root.task_inventory[1].script_state.empty())
            return 122;
    }
    const auto linkset_text = homeworldz::asset::serialize_linkset_asset(root, children);
    const auto linkset = homeworldz::asset::parse_linkset_asset(std::span(
        reinterpret_cast<const std::byte*>(linkset_text.data()), linkset_text.size()));
    if (!linkset || linkset->root.name != "Root Prim" || linkset->root.scale.y != 2.0 ||
        linkset->root.rotation.z != 0.25 || linkset->root.owner_permissions != 0x0008e000 ||
        linkset->children.size() != 1 || linkset->children[0].name != "Child Prim" ||
        linkset->children[0].creator_id != child.creator_id ||
        linkset->children[0].local_position.x != 2.0 ||
        linkset->children[0].local_position.y != -3.0 ||
        linkset->children[0].local_rotation.z != -0.25 ||
        linkset->children[0].next_owner_permissions != 0x00082000 ||
        linkset->root.task_inventory_serial != 7 || linkset->root.task_inventory.size() != 1 ||
        linkset->root.task_inventory[0].name != "Surface Texture" ||
        linkset->root.task_inventory[0].flags != 0x01020304 ||
        linkset->root.task_inventory[0].base_permissions != 0x0008e000 ||
        linkset->root.task_inventory[0].current_permissions != 0x0008a000 ||
        linkset->root.task_inventory[0].everyone_permissions != 0x00008000 ||
        linkset->root.task_inventory[0].next_permissions != 0x00002000 ||
        linkset->root.task_inventory[0].sale_price != 25 ||
        linkset->children[0].task_inventory_serial != 2 ||
        linkset->children[0].task_inventory.size() != 1 ||
        linkset->children[0].task_inventory[0].name != "Child Texture" ||
        linkset->children[0].sit_target_position.y != 0.4 ||
        linkset->children[0].sit_target_position.z != 0.6 ||
        linkset->children[0].sit_target_rotation.z != -0.5 ||
        linkset->root.sit_target_position.x != 0.0 ||
        linkset->root.sit_target_position.y != 0.0 ||
        linkset->root.sit_target_position.z != 0.0 ||
        // The rest of a sit script's settings ride with the seat, and the root
        // without any keeps none (ADR 0040).
        linkset->children[0].sit_text != "Lounge" || linkset->children[0].click_action != 1 ||
        linkset->children[0].hover_text != "Sit \"here\"" ||
        linkset->children[0].hover_color != std::array<std::uint8_t, 4>{10, 20, 30, 255} ||
        linkset->children[0].omega.y != 0.5 || linkset->children[0].omega.z != -2.0 ||
        linkset->children[0].particle_system != std::vector<std::byte>{std::byte{0x01}, std::byte{0xFE}} ||
        linkset->children[0].texture_animation != std::vector<std::byte>{std::byte{0x03}, std::byte{0xFF}} ||
        !linkset->root.texture_animation.empty() ||
        linkset->children[0].sound_id != "89556747-24cb-43ed-920b-47caed15465f" ||
        linkset->children[0].sound_gain != 0.25 || linkset->children[0].sound_flags != 1 ||
        linkset->children[0].sound_radius != 12.0 ||
        linkset->children[0].touch_text != "Ring" || linkset->children[0].pass_touches != 1 ||
        !linkset->children[0].pass_collisions || linkset->children[0].volume_detect ||
        linkset->root.pass_collisions || linkset->root.motion != "1 2 3" ||
        !linkset->children[0].motion.empty() ||
        !linkset->root.touch_text.empty() || linkset->root.pass_touches != 0 ||
        linkset->root.omega.z != 0.0 || !linkset->root.particle_system.empty() ||
        !linkset->root.sound_id.empty() ||
        !linkset->root.hover_text.empty() ||
        linkset->children[0].camera_eye_offset.x != -1.5 ||
        linkset->children[0].camera_at_offset.z != 0.25 || !linkset->root.sit_text.empty() ||
        linkset->root.click_action != 0)
        return 1;
    // The offset is the whole answer to "is there a seat here".
    if (!homeworldz::scene::has_sit_target(child) || homeworldz::scene::has_sit_target(root))
        return 1;
    const auto single = homeworldz::asset::parse_linkset_asset(bytes);
    if (!single || !single->children.empty() || single->root.description != "Round \"prim\"")
        return 1;
    if (single->root.task_inventory_serial != 0 || !single->root.task_inventory.empty()) return 1;

    // The texture UUIDs a TextureEntry names: the default, then per-face
    // exceptions behind varint bitfields, terminated by a zero bitfield. The
    // zero UUID means "none" and duplicates collapse; sections after the
    // terminator (colors etc.) must not be read as textures.
    {
        const auto uuid_bytes = [](std::uint8_t seed) {
            std::vector<std::byte> raw(16);
            for (std::size_t index = 0; index < 16; ++index)
                raw[index] = static_cast<std::byte>(seed);
            return raw;
        };
        std::vector<std::byte> entry = uuid_bytes(0x11);       // default texture
        entry.push_back(static_cast<std::byte>(0x02));         // face 1
        const auto face_texture = uuid_bytes(0xab);
        entry.insert(entry.end(), face_texture.begin(), face_texture.end());
        entry.push_back(static_cast<std::byte>(0x81));         // two-byte varint...
        entry.push_back(static_cast<std::byte>(0x04));         // ...faces 0x84
        const auto duplicate = uuid_bytes(0x11);               // same as default
        entry.insert(entry.end(), duplicate.begin(), duplicate.end());
        entry.push_back(static_cast<std::byte>(0x00));         // terminator
        const auto trailing = uuid_bytes(0xff);                // colors section noise
        entry.insert(entry.end(), trailing.begin(), trailing.end());
        const auto ids = homeworldz::asset::texture_entry_texture_ids(entry);
        if (ids.size() != 2 || ids[0] != "11111111-1111-1111-1111-111111111111" ||
            ids[1] != "abababab-abab-abab-abab-abababababab")
            return 1;
        // The zero UUID and short buffers yield nothing.
        std::vector<std::byte> zero(16, std::byte{});
        if (!homeworldz::asset::texture_entry_texture_ids(zero).empty()) return 1;
        std::vector<std::byte> tiny(7, std::byte{0x22});
        if (!homeworldz::asset::texture_entry_texture_ids(tiny).empty()) return 1;
    }
    if (const auto chain = mesh_wrapper_chain(); chain != 0) return chain;
    if (const auto materials = materials_travel(); materials != 0) return materials;
    return 0;
}
// Appended: the mesh wrapper chain end to end at the wire level — an entity
// with a sculpt reference serializes, parses, and encodes into an
// ObjectUpdate whose ExtraParams carry the mesh parameter (0x60) with the
// shaping asset and type 5. Guards the exact chain a rezzed GLB wrapper
// travels (ADR 0033).
static int mesh_wrapper_chain() {
    homeworldz::scene::Entity wrapper;
    wrapper.name = "Wrapped Mesh";
    wrapper.creator_id = "cccccccc-cccc-4ccc-8ccc-cccccccccccc";
    wrapper.owner_id = wrapper.creator_id;
    wrapper.scale = {2.0, 1.0, 0.5};
    wrapper.sculpt_id = "17b03cc1-091e-49d8-bc57-18c2d5d10f93";
    wrapper.sculpt_type = 5;
    const auto serialized = homeworldz::asset::serialize_linkset_asset(wrapper);
    const auto parsed = homeworldz::asset::parse_linkset_asset(std::span(
        reinterpret_cast<const std::byte*>(serialized.data()), serialized.size()));
    if (!parsed || parsed->root.sculpt_id != wrapper.sculpt_id ||
        parsed->root.sculpt_type != 5)
        return 100;

    homeworldz::viewer::StaticObject object;
    object.local_id = 7;
    object.id = homeworldz::viewer::parse_uuid("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa").value();
    object.owner_id = homeworldz::viewer::parse_uuid(wrapper.creator_id).value();
    object.sculpt_id = homeworldz::viewer::parse_uuid(wrapper.sculpt_id).value();
    object.sculpt_type = 5;
    const auto update = homeworldz::viewer::encode_static_object_update(0, object);
    if (update.empty()) return 101;
    // The ExtraParams payload: count 1, parameter 0x60 (little-endian u16),
    // size 17 (little-endian u32), 16-byte uuid, type byte 5. Find it as a
    // byte sequence: [01][60 00][11 00 00 00][uuid...][05].
    std::vector<std::byte> expected{std::byte{1}, std::byte{0x60}, std::byte{0},
                                    std::byte{17}, std::byte{0}, std::byte{0}, std::byte{0}};
    const auto uuid_raw = homeworldz::viewer::parse_uuid(wrapper.sculpt_id).value();
    expected.insert(expected.end(), uuid_raw.begin(), uuid_raw.end());
    expected.push_back(std::byte{5});
    const auto found = std::search(update.begin(), update.end(),
                                   expected.begin(), expected.end());
    if (found == update.end()) return 102;
    // And the length byte of the variable field precedes the block.
    if (found == update.begin() || *(found - 1) != std::byte{24}) return 103;
    return 0;
}

// Chain check runs after the existing assertions via a static initializer
// shim replaced below by an explicit call — see main.

// What a material id on a face stands for goes along with the object, and an
// object's assets include its materials, sound and particles.
static int materials_travel() {
    using namespace homeworldz;
    const auto text = [](int n) { return "aaaaaaaa-0000-4000-8000-00000000000" + std::to_string(n); };
    const auto raw = [](const std::string& id) {
        const auto uuid = *viewer::parse_uuid(id);
        return std::vector<std::byte>(uuid.begin(), uuid.end());
    };
    material::RenderMaterial shiny;
    shiny.normal_map = text(1);
    shiny.specular_map = text(2);
    shiny.specular_exponent = 51;
    const auto id = material::identify(shiny);
    const auto id_text = material::format_id(id);
    const auto definition = llsd::to_binary(material::to_llsd(shiny));
    if (material::read_definition(id_text, definition) != shiny ||
        material::read_definition(text(1), definition) || material::read_definition(id_text, {}))
        return 120;

    scene::Entity prim;
    prim.id = 1;
    prim.name = "Shiny \\\"renderMaterials\\\":{";
    prim.creator_id = text(9);
    auto entry = *texture_entry::parse(viewer::default_texture_entry(*viewer::parse_uuid(text(3))));
    const std::vector<std::byte> face_id(id.begin(), id.end());
    for (const auto face : {0u, 2u}) texture_entry::set_face(entry, texture_entry::material_id, face, face_id);
    // One nobody knows is left out.
    texture_entry::set_face(entry, texture_entry::material_id, 4, raw(text(8)));
    prim.texture_entry = texture_entry::encode(entry);
    prim.sculpt_id = text(4);
    prim.face_materials = {{0, text(5)}};
    prim.sound_id = text(6);
    prim.particle_system.assign(86, std::byte{});
    const auto picture = raw(text(7));
    std::copy(picture.begin(), picture.end(), prim.particle_system.begin() + 36);
    auto child = prim;
    child.id = 2;
    child.parent_id = 1;
    const scene::Entity* children[]{&child};
    const auto written = asset::serialize_linkset_asset(prim, children, {}, [&](const std::string& wanted) {
        return wanted == id_text ? definition : std::vector<std::byte>{};
    });
    const auto read = asset::parse_linkset_asset(std::as_bytes(std::span(written)));
    if (!read || read->children.size() != 1) return 121;
    for (const auto* part : {&read->root, &read->children.front()}) {
        if (part->render_materials.size() != 1 || part->render_materials.front().first != id_text ||
            part->render_materials.front().second != definition)
            return 122;
        const std::vector<std::pair<std::string, int>> expected{
            {text(3), 0}, {text(4), 49}, {text(5), 57}, {text(6), 1}, {text(7), 0}};
        if (asset::assets_shown(*part) != expected || asset::assets_shown(prim) != expected) return 123;
    }
    if (asset::serialize_linkset_asset(prim).find("\"renderMaterials\":{\"") != std::string::npos) return 124;
    return 0;
}
