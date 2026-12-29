#include "homeworldz/creator_content.h"

#include <string>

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
        !has("\"worn\":false,\"parts\":2,\"theirParts\":2,\"created\":400"))
        return 1;
    if (!has("\"parts\":2,\"theirParts\":1,\"created\":300")) return 2;
    if (!has("\"theirParts\":0,\"created\":0") ||
        !has("\"itemId\":\"" + id(9) + "\",\"name\":\"A \\\"note\\\"\",\"assetType\":7,\"created\":123"))
        return 3;
    if (has(id(6)) || !has("\"worn\":true")) return 4;
    if (region::creator_content_json(scene, id(8)) != "{\"objects\":[]}") return 5;

    const auto found = [&](const std::string& creator, int object, std::string item_id) {
        return region::find_creator_thing(scene, {creator, id(object), std::move(item_id)});
    };
    if (found(julia, 1, {}) != hers || found(julia, 3, {}) != mixed || found(julia, 5, id(9)) != holder)
        return 6;
    // A child is not an object; what is worn, or no longer names them, stays.
    if (found(julia, 2, {}) != 0 || found(julia, 7, {}) != 0 || found(other, 1, {}) != 0 ||
        found(julia, 5, {}) != 0 || found(other, 5, id(9)) != 0 || found(julia, 8, {}) != 0)
        return 7;

    const auto thing = region::parse_creator_thing(
        "{\"creatorId\":\"" + julia + "\",\"objectId\":\"" + id(5) + "\",\"itemId\":\"" + id(9) + "\"}");
    if (!thing || thing->item_id != id(9) || thing->object_id != id(5)) return 8;
    if (region::parse_creator_thing("{\"creatorId\":\"" + julia + "\"}")) return 9;
    return 0;
}
