#include "homeworldz/creator_content.h"

#include "homeworldz/api_models.h"
#include "homeworldz/session_protocol.h"
#include "homeworldz/viewer_protocol.h"

#include <algorithm>
#include <map>
#include <vector>

namespace homeworldz::region {
namespace {

// A worn object hangs on an avatar, which is an entity of its own.
bool is_root(const scene::Entity& entity) {
    return !entity.object_id.empty() && (entity.parent_id == 0 || entity.attachment_point != 0);
}

std::string whole(double value) { return std::to_string(static_cast<long long>(value)); }

} // namespace

std::string creator_content_json(const scene::Scene& scene, std::string_view creator_id) {
    std::map<scene::EntityId, std::vector<const scene::Entity*>> linksets;
    for (const auto& [id, entity] : scene.entities()) {
        if (is_root(entity)) linksets[id].push_back(&entity);
        else if (!entity.object_id.empty()) linksets[entity.parent_id].push_back(&entity);
    }
    std::string objects;
    for (const auto& [root_id, parts] : linksets) {
        const auto* root = scene.find(root_id);
        if (root == nullptr || !is_root(*root)) continue;
        std::size_t theirs = 0;
        std::uint64_t created = 0;
        std::string items;
        for (const auto* part : parts) {
            if (part->creator_id == creator_id) {
                created = theirs++ == 0 ? part->creation_date : std::min(created, part->creation_date);
            }
            for (const auto& item : part->task_inventory) {
                if (item.creator_id != creator_id) continue;
                if (!items.empty()) items += ',';
                items += "{\"objectId\":" + api::json_string(part->object_id) +
                    ",\"itemId\":" + api::json_string(item.item_id) +
                    ",\"name\":" + api::json_string(item.name) +
                    ",\"assetType\":" + std::to_string(static_cast<int>(item.asset_type)) +
                    ",\"created\":" + std::to_string(item.creation_date) + '}';
            }
        }
        if (theirs == 0 && items.empty()) continue;
        if (!objects.empty()) objects += ',';
        objects += "{\"objectId\":" + api::json_string(root->object_id) +
            ",\"name\":" + api::json_string(root->name) +
            ",\"ownerId\":" + api::json_string(root->owner_id) +
            ",\"creatorId\":" + api::json_string(root->creator_id) +
            ",\"worn\":" + (root->attachment_point != 0 ? "true" : "false") +
            ",\"parts\":" + std::to_string(parts.size()) +
            ",\"theirParts\":" + std::to_string(theirs) +
            ",\"created\":" + std::to_string(created) +
            ",\"position\":[" + whole(root->position.x) + ',' + whole(root->position.y) + ',' +
            whole(root->position.z) + "],\"items\":[" + items + "]}";
    }
    return "{\"objects\":[" + objects + "]}";
}

std::optional<CreatorThing> parse_creator_thing(std::string_view body) {
    CreatorThing thing{session::json_field(body, "creatorId"), session::json_field(body, "objectId"),
                       session::json_field(body, "itemId")};
    if (!viewer::parse_uuid(thing.creator_id) || !viewer::parse_uuid(thing.object_id) ||
        (!thing.item_id.empty() && !viewer::parse_uuid(thing.item_id)))
        return std::nullopt;
    return thing;
}

scene::EntityId find_creator_thing(const scene::Scene& scene, const CreatorThing& thing) {
    for (const auto& [id, entity] : scene.entities()) {
        if (entity.object_id != thing.object_id) continue;
        const auto* root = is_root(entity) ? &entity : scene.find(entity.parent_id);
        if (root == nullptr || root->attachment_point != 0) return 0;
        if (!thing.item_id.empty())
            return std::any_of(entity.task_inventory.begin(), entity.task_inventory.end(),
                       [&](const auto& item) {
                           return item.item_id == thing.item_id && item.creator_id == thing.creator_id;
                       })
                ? id : 0;
        if (root != &entity) return 0;
        for (const auto& [part_id, part] : scene.entities())
            if ((part_id == id || part.parent_id == id) && part.creator_id == thing.creator_id) return id;
        return 0;
    }
    return 0;
}

} // namespace homeworldz::region
