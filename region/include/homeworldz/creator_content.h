#pragma once

#include "homeworldz/scene.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace homeworldz::region {

// What the grid host's find-creator command (docs/ARCHIVES.md) asks a region
// about: whose work, and the one thing it means, if any.
struct CreatorRequest {
    std::string creator_id;
    // Prims and items made at or after this time, in seconds, are not touched.
    // Zero for no such limit.
    std::uint64_t before{};
    // The textures, meshes, sounds and materials known to be theirs. An archive
    // does not say who made those, so the grid works it out.
    std::unordered_set<std::string> assets;
    std::string object_id;
    std::string item_id;
    std::string asset_id;
};
std::optional<CreatorRequest> parse_creator_request(std::string_view body);

// Everything in a scene that names a creator: each object holding a part or an
// item of theirs, as JSON.
std::string creator_content_json(const scene::Scene& scene, std::string_view creator_id);

// Whether an item in an object's contents is theirs: it names them, or it names
// nobody and what it is of is known to be theirs.
bool is_their_item(const scene::TaskInventoryItem& item, const CreatorRequest& request);

// A worn object is one too, though it hangs on an avatar.
bool is_object_root(const scene::Entity& entity);

// The root the request's object is, or the prim its item is in. Zero if that is
// not there, is worn, is not theirs, or, for an object that is to go whole, has
// parts by somebody else.
scene::EntityId find_creator_thing(const scene::Scene& scene, const CreatorRequest& request, bool whole);

// Reads what a prim names by an id of its own: the maps of a legacy material,
// and the textures of a glTF one.
struct MaterialTextures {
    std::function<std::vector<std::string>(std::span<const std::byte>)> legacy;
    std::function<std::vector<std::string>(const std::string&)> gltf;
};

// What was taken out of a build that somebody else made.
struct Blanked {
    std::size_t prims{};     // theirs, now plain boxes
    std::size_t textures{};  // blanked on prims of others
    std::size_t shapes{};    // meshes and sculpts, now plain boxes
    std::size_t materials{}; // normal, specular and glTF, taken off faces
    std::size_t effects{};   // sounds and particles
    std::size_t inside{};    // objects in the contents that were blanked, or items taken out of those
    Blanked& operator+=(const Blanked& more);
    bool any() const;
    std::string json() const; // as members, without braces
};

// Takes a creator's work out of one prim and leaves the prim. What they made
// becomes a plain untextured box naming nobody, if prims is set; on anything
// else only what is known to be theirs goes.
Blanked blank_prim(scene::Entity& prim, const CreatorRequest& request, bool prims,
                   const MaterialTextures& materials);

// The textures, meshes and sculpts a prim shows, but for those every viewer has.
std::vector<std::string> shown_assets(const scene::Entity& prim, const MaterialTextures& materials);

// Every UUID written out in a text.
std::vector<std::string> uuids_in(std::string_view text);

} // namespace homeworldz::region
