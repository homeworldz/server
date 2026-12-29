#include "homeworldz/creator_content.h"
#include "homeworldz/texture_entry.h"
#include "homeworldz/viewer_protocol.h"

#include <algorithm>
#include <span>
#include <string>
#include <vector>

int main() {
    using namespace homeworldz;
    const std::string julia = "11111111-1111-4111-8111-111111111111";
    const std::string other = "22222222-2222-4222-8222-222222222222";
    const auto id = [](int n) { return "33333333-3333-4333-8333-33333333333" + std::to_string(n); };
    scene::Scene scene;
    const auto make = [&](int n, const std::string& creator, scene::EntityId parent,
                          std::uint64_t created) {
        const auto made = scene.create("Thing " + std::to_string(n));
        auto* entity = scene.find(made);
        entity->object_id = id(n);
        entity->creator_id = creator;
        entity->owner_id = other;
        entity->parent_id = parent;
        entity->creation_date = created;
        return made;
    };
    const auto avatar = scene.create("Avatar");
    const auto hers = make(1, julia, 0, 500);
    make(2, julia, hers, 400);
    const auto mixed = make(3, other, 0, 900);
    make(4, julia, mixed, 300);
    const auto holder = make(5, other, 0, 900);
    scene::TaskInventoryItem item;
    item.item_id = id(9);
    item.creator_id = julia;
    item.name = "A \"note\"";
    item.asset_type = 7;
    item.creation_date = 123;
    scene.find(holder)->task_inventory.push_back(item);
    make(6, other, 0, 900);
    const auto worn = make(7, julia, avatar, 600);
    scene.find(worn)->attachment_point = 5;

    const auto json = region::creator_content_json(scene, julia);
    const auto has = [&](std::string_view text) { return json.find(text) != std::string::npos; };
    if (!has("\"objectId\":\"" + id(1) + "\",\"name\":\"Thing 1\"") ||
        !has("\"worn\":false,\"parts\":2,\"theirParts\":2,\"created\":500"))
        return 1;
    if (!has("\"parts\":2,\"theirParts\":1,\"created\":300")) return 2;
    if (!has("\"theirParts\":0,\"created\":0") ||
        !has("\"itemId\":\"" + id(9) + "\",\"name\":\"A \\\"note\\\"\",\"assetId\":\"\",\"assetType\":7,\"created\":123"))
        return 3;
    if (has(id(6)) || !has("\"worn\":true")) return 4;
    if (region::creator_content_json(scene, id(8)) != "{\"objects\":[]}") return 5;

    const auto found = [&](const std::string& creator, int object, std::string item_id, bool whole = true) {
        region::CreatorRequest request;
        request.creator_id = creator;
        request.object_id = id(object);
        request.item_id = std::move(item_id);
        return region::find_creator_thing(scene, request, whole);
    };
    if (found(julia, 1, {}) != hers || found(julia, 3, {}, false) != mixed || found(julia, 5, id(9)) != holder)
        return 6;
    // A child is not an object; what is worn, or partly somebody else's, stays.
    if (found(julia, 2, {}) != 0 || found(julia, 7, {}) != 0 || found(other, 1, {}) != 0 ||
        found(julia, 3, {}) != 0 || found(other, 5, id(9)) != 0 || found(julia, 8, {}, false) != 0)
        return 7;

    const std::string wall = "aaaaaaaa-0000-4000-8000-000000000001";
    const std::string door = "aaaaaaaa-0000-4000-8000-000000000002";
    const std::string mesh = "aaaaaaaa-0000-4000-8000-000000000003";
    const std::string blank = "5748decc-f629-461c-9a36-a35a221fe21f";
    const auto request = region::parse_creator_request(
        "{\"creatorId\":\"" + julia + "\",\"objectId\":\"" + id(5) + "\",\"itemId\":\"" + id(9) +
        "\",\"before\":700,\"assets\":[\"" + wall + "\",\"" + mesh + "\",\"" + blank + "\"]}");
    if (!request || request->item_id != id(9) || request->object_id != id(5) || request->before != 700 ||
        request->assets.size() != 2)
        return 8;
    if (region::parse_creator_request("{\"creatorId\":\"julia\"}") ||
        region::parse_creator_request("{\"creatorId\":\"00000000-0000-0000-0000-000000000000\"}"))
        return 9;

    // An item that names nobody is theirs only by what it is of.
    item.creator_id.clear();
    item.asset_id = wall;
    if (!region::is_their_item(item, *request)) return 10;
    item.asset_id = door;
    if (region::is_their_item(item, *request)) return 11;
    item.asset_id = wall;
    item.creator_id = other;
    if (region::is_their_item(item, *request)) return 12;

    const auto uuid = [](const std::string& text) { return *viewer::parse_uuid(text); };
    const auto as_bytes = [&](const std::string& text) {
        const auto value = uuid(text);
        const auto* raw = reinterpret_cast<const std::byte*>(&value);
        return std::vector<std::byte>(raw, raw + 16);
    };
    const region::MaterialTextures materials{
        [&](std::span<const std::byte>) { return std::vector<std::string>{wall}; },
        [&](const std::string& material) {
            return material == id(1) ? std::vector<std::string>{wall} : std::vector<std::string>{door};
        }};
    const auto dressed = [&](const std::string& creator) {
        scene::Entity prim;
        prim.creator_id = creator;
        prim.scale = {2, 3, 4};
        auto entry = *texture_entry::parse(viewer::default_texture_entry(uuid(wall)));
        texture_entry::set_face(entry, texture_entry::texture, 2, as_bytes(door));
        texture_entry::set_face(entry, texture_entry::material_id, 1, as_bytes(id(4)));
        prim.texture_entry = texture_entry::encode(entry);
        prim.sculpt_id = mesh;
        prim.sculpt_type = 5;
        prim.profile_hollow = 100;
        prim.face_materials = {{0, id(1)}, {1, id(2)}};
        prim.sound_id = wall;
        prim.particle_system = as_bytes(wall);
        prim.particle_system.insert(prim.particle_system.begin(), 5, std::byte{1});
        return prim;
    };
    const auto texture_of = [&](const scene::Entity& prim, unsigned face) {
        const auto value = texture_entry::face_value(
            *texture_entry::parse(prim.texture_entry), texture_entry::texture, face);
        return value == as_bytes(blank) ? 'b' : value == as_bytes(door) ? 'd' : value == as_bytes(wall) ? 'w' : '?';
    };
    auto theirs = dressed(julia);
    const auto shown = region::shown_assets(theirs, materials);
    if (std::count(shown.begin(), shown.end(), wall) == 0 || std::count(shown.begin(), shown.end(), mesh) != 1) return 13;
    if (const auto did = region::blank_prim(theirs, *request, true, materials);
        did.prims != 1 || did.textures != 0 || theirs.creator_id == julia || !theirs.sculpt_id.empty() ||
        theirs.profile_hollow != 0 || theirs.scale.y != 3 || texture_of(theirs, 0) != 'b' ||
        texture_of(theirs, 2) != 'b' || !theirs.face_materials.empty() || !theirs.sound_id.empty())
        return 14;
    if (!region::shown_assets(theirs, materials).empty() ||
        region::blank_prim(theirs, *request, true, materials).any())
        return 15;
    // Of somebody else's prim, or one made too lately, only what is known goes.
    for (const auto& creator : {other, julia}) {
        auto prim = dressed(creator);
        const auto did = region::blank_prim(prim, *request, creator == other, materials);
        if (did.prims != 0 || did.textures != 1 || did.shapes != 1 || did.materials != 2 || did.effects != 2 ||
            prim.creator_id != creator || texture_of(prim, 0) != 'b' || texture_of(prim, 2) != 'd' ||
            !prim.sculpt_id.empty() || prim.face_materials.size() != 1)
            return 16;
        if (region::blank_prim(prim, *request, creator == other, materials).any()) return 17;
    }
    auto untouched = dressed(other);
    region::CreatorRequest nothing;
    nothing.creator_id = julia;
    const auto original = untouched.texture_entry;
    if (region::blank_prim(untouched, nothing, true, materials).any() || untouched.texture_entry != original)
        return 18;
    return 0;
}
