#include "homeworldz/creator_content.h"

#include "homeworldz/api_models.h"
#include "homeworldz/object_asset.h"
#include "homeworldz/session_protocol.h"
#include "homeworldz/texture_entry.h"
#include "homeworldz/viewer_protocol.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>

namespace homeworldz::region {
namespace {

constexpr std::string_view nobody = "00000000-0000-0000-0000-000000000000";
constexpr std::string_view blank_texture = "5748decc-f629-461c-9a36-a35a221fe21f";

std::string whole(double value) { return std::to_string(static_cast<long long>(value)); }

} // namespace

bool is_object_root(const scene::Entity& entity) {
    return !entity.object_id.empty() && (entity.parent_id == 0 || entity.attachment_point != 0);
}

std::string creator_content_json(const scene::Scene& scene, std::string_view creator_id) {
    std::map<scene::EntityId, std::vector<const scene::Entity*>> linksets;
    for (const auto& [id, entity] : scene.entities()) {
        if (is_object_root(entity)) linksets[id].push_back(&entity);
        else if (!entity.object_id.empty()) linksets[entity.parent_id].push_back(&entity);
    }
    std::string objects;
    for (const auto& [root_id, parts] : linksets) {
        const auto* root = scene.find(root_id);
        if (root == nullptr || !is_object_root(*root)) continue;
        std::size_t theirs = 0;
        std::uint64_t created = 0;
        std::string items;
        for (const auto* part : parts) {
            if (part->creator_id == creator_id) {
                ++theirs;
                created = std::max(created, part->creation_date);
            }
            for (const auto& item : part->task_inventory) {
                if (item.creator_id != creator_id) continue;
                if (!items.empty()) items += ',';
                items += "{\"objectId\":" + api::json_string(part->object_id) +
                    ",\"itemId\":" + api::json_string(item.item_id) +
                    ",\"name\":" + api::json_string(item.name) +
                    ",\"assetId\":" + api::json_string(item.asset_id) +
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

std::vector<std::string> uuids_in(std::string_view text) {
    std::vector<std::string> found;
    for (std::size_t at = 0; at + 36 <= text.size();) {
        if (text[at + 8] == '-' && viewer::parse_uuid(text.substr(at, 36))) {
            std::string id(text.substr(at, 36));
            for (auto& character : id)
                character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
            found.push_back(std::move(id));
            at += 36;
        } else {
            ++at;
        }
    }
    return found;
}

std::optional<CreatorRequest> parse_creator_request(std::string_view body) {
    CreatorRequest request;
    request.creator_id = session::json_field(body, "creatorId");
    request.object_id = session::json_field(body, "objectId");
    request.item_id = session::json_field(body, "itemId");
    request.asset_id = session::json_field(body, "assetId");
    const auto before = session::json_number(body, "before").value_or(0.0);
    if (!viewer::parse_uuid(request.creator_id) || request.creator_id == nobody || before < 0.0 || before > 1e11)
        return std::nullopt;
    request.before = static_cast<std::uint64_t>(before);
    for (const auto* id : {&request.object_id, &request.item_id, &request.asset_id})
        if (!id->empty() && !viewer::parse_uuid(*id)) return std::nullopt;
    constexpr std::string_view marker = "\"assets\":[";
    if (const auto start = body.find(marker); start != std::string_view::npos) {
        const auto end = body.find(']', start);
        if (end == std::string_view::npos) return std::nullopt;
        for (auto& id : uuids_in(body.substr(start, end - start))) request.assets.insert(std::move(id));
        request.assets.erase(std::string(nobody));
        request.assets.erase(std::string(blank_texture));
    }
    return request;
}

bool is_their_item(const scene::TaskInventoryItem& item, const CreatorRequest& request) {
    if (item.creator_id == request.creator_id) return true;
    return (item.creator_id.empty() || item.creator_id == nobody) && request.assets.contains(item.asset_id);
}

scene::EntityId find_creator_thing(const scene::Scene& scene, const CreatorRequest& request, bool whole) {
    if (request.object_id.empty()) return 0;
    for (const auto& [id, entity] : scene.entities()) {
        if (entity.object_id != request.object_id) continue;
        const auto* root = is_object_root(entity) ? &entity : scene.find(entity.parent_id);
        if (root == nullptr || root->attachment_point != 0) return 0;
        if (!request.item_id.empty())
            return std::any_of(entity.task_inventory.begin(), entity.task_inventory.end(),
                       [&](const auto& item) {
                           return item.item_id == request.item_id && is_their_item(item, request);
                       })
                ? id : 0;
        if (root != &entity) return 0;
        if (whole)
            for (const auto& [part_id, part] : scene.entities())
                if ((part_id == id || part.parent_id == id) && part.creator_id != request.creator_id) return 0;
        return id;
    }
    return 0;
}

Blanked& Blanked::operator+=(const Blanked& more) {
    prims += more.prims;
    textures += more.textures;
    shapes += more.shapes;
    materials += more.materials;
    effects += more.effects;
    inside += more.inside;
    return *this;
}

bool Blanked::any() const { return prims + textures + shapes + materials + effects + inside != 0; }

std::string Blanked::json() const {
    return "\"prims\":" + std::to_string(prims) + ",\"textures\":" + std::to_string(textures) +
        ",\"shapes\":" + std::to_string(shapes) + ",\"materials\":" + std::to_string(materials) +
        ",\"effects\":" + std::to_string(effects) + ",\"inside\":" + std::to_string(inside);
}

namespace {

std::string id_of(std::span<const std::byte> bytes) {
    viewer::Uuid id{};
    static_assert(sizeof(id) == 16);
    if (bytes.size() != 16) return {};
    std::memcpy(&id, bytes.data(), 16);
    return viewer::format_uuid(id);
}

bool none(const std::vector<std::byte>& id) {
    return std::all_of(id.begin(), id.end(), [](auto byte) { return byte == std::byte{}; });
}

void make_box(scene::Entity& prim) {
    const scene::Entity box;
    prim.path_curve = box.path_curve;
    prim.profile_curve = box.profile_curve;
    prim.path_begin = box.path_begin;
    prim.path_end = box.path_end;
    prim.path_scale_x = box.path_scale_x;
    prim.path_scale_y = box.path_scale_y;
    prim.path_shear_x = box.path_shear_x;
    prim.path_shear_y = box.path_shear_y;
    prim.path_twist = box.path_twist;
    prim.path_twist_begin = box.path_twist_begin;
    prim.path_radius_offset = box.path_radius_offset;
    prim.path_taper_x = box.path_taper_x;
    prim.path_taper_y = box.path_taper_y;
    prim.path_revolutions = box.path_revolutions;
    prim.path_skew = box.path_skew;
    prim.profile_begin = box.profile_begin;
    prim.profile_end = box.profile_end;
    prim.profile_hollow = box.profile_hollow;
    prim.physics_shape_type = box.physics_shape_type;
    prim.sculpt_id.clear();
    prim.sculpt_type = 0;
    prim.flexible.clear();
    prim.plant = 0;
    prim.species = 0;
}

// Runs over every value a field has: the one most faces share, and the others.
template <typename Change>
void each_value(texture_entry::FieldValues& field, Change change) {
    if (field.fallback.size() == 16) change(field.fallback);
    for (auto& [faces, value] : field.exceptions)
        if (value.size() == 16) change(value);
}

} // namespace

Blanked blank_prim(scene::Entity& prim, const CreatorRequest& request, bool prims,
                   const MaterialTextures& materials) {
    Blanked did;
    const bool theirs = prims && prim.creator_id == request.creator_id;
    const auto known = [&](const std::string& id) { return request.assets.contains(id); };
    const auto any_known = [&](const std::vector<std::string>& ids) {
        return std::any_of(ids.begin(), ids.end(), known);
    };
    const auto blank = viewer::parse_uuid(blank_texture).value();
    std::unordered_set<std::string> gone;
    if (auto entry = texture_entry::parse(std::span<const std::byte>(prim.texture_entry))) {
        bool changed = false;
        each_value((*entry)[texture_entry::texture], [&](std::vector<std::byte>& value) {
            const auto id = id_of(value);
            if (id == blank_texture || (!theirs && !known(id))) return;
            std::memcpy(value.data(), &blank, 16);
            gone.insert(id);
            changed = true;
        });
        each_value((*entry)[texture_entry::material_id], [&](std::vector<std::byte>& value) {
            if (none(value)) return;
            if (!theirs && !any_known(materials.legacy(value))) return;
            std::fill(value.begin(), value.end(), std::byte{});
            ++did.materials;
            changed = true;
        });
        if (changed) prim.texture_entry = texture_entry::encode(*entry);
    } else if (theirs) {
        prim.texture_entry = viewer::default_texture_entry(blank);
    }
    did.textures = gone.size();
    did.materials += std::erase_if(prim.face_materials, [&](const auto& face) {
        return theirs || known(face.second) || any_known(materials.gltf(face.second));
    });
    if (!prim.sculpt_id.empty() && !theirs && known(prim.sculpt_id)) {
        make_box(prim);
        ++did.shapes;
    }
    bool particles = theirs && !prim.particle_system.empty();
    for (std::size_t at = 0; !particles && at + 16 <= prim.particle_system.size(); ++at)
        particles = known(id_of(std::span(prim.particle_system).subspan(at, 16)));
    if (particles) {
        prim.particle_system.clear();
        ++did.effects;
    }
    if (!prim.sound_id.empty() && (theirs || known(prim.sound_id))) {
        prim.sound_id.clear();
        ++did.effects;
    }
    if (!theirs) return did;
    make_box(prim);
    prim.texture_animation.clear();
    prim.light.clear();
    prim.creator_id = nobody;
    return {.prims = 1};
}

std::vector<std::string> shown_assets(const scene::Entity& prim, const MaterialTextures& materials) {
    static const std::unordered_set<std::string_view> everywhere{
        nobody, blank_texture, "89556747-24cb-43ed-920b-47caed15465f", // plywood
        "8dcd4a48-2d37-4909-9f78-f7a9eb4ef903", "3a367d1c-bef1-6d43-7595-e88c1e3aadb3"};
    auto shown = asset::texture_entry_texture_ids(std::span(prim.texture_entry));
    if (!prim.sculpt_id.empty()) shown.push_back(prim.sculpt_id);
    if (auto entry = texture_entry::parse(std::span<const std::byte>(prim.texture_entry)))
        each_value((*entry)[texture_entry::material_id], [&](std::vector<std::byte>& value) {
            if (none(value)) return;
            for (auto& id : materials.legacy(value)) shown.push_back(std::move(id));
        });
    std::erase_if(shown, [&](const auto& id) {
        return id.empty() || everywhere.contains(id) || viewer::is_baked_skin_marker(id);
    });
    return shown;
}

} // namespace homeworldz::region
