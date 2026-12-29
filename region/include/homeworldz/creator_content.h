#pragma once

#include "homeworldz/scene.h"

#include <optional>
#include <string>
#include <string_view>

namespace homeworldz::region {

// Everything in a scene that names a creator, as the JSON the grid host's
// find-creator command reads: each object holding a part or an item of theirs.
std::string creator_content_json(const scene::Scene& scene, std::string_view creator_id);

// Which thing find-creator means: an object, or one item in a prim of it. The
// creator is named again so that a thing changed since the list was made is
// left alone.
struct CreatorThing {
    std::string creator_id;
    std::string object_id;
    std::string item_id;
};
std::optional<CreatorThing> parse_creator_thing(std::string_view body);

// The root of the object a thing is, or the prim an item of theirs is in. Zero
// if it is not there, is worn, or holds nothing of theirs any more.
scene::EntityId find_creator_thing(const scene::Scene& scene, const CreatorThing& thing);

} // namespace homeworldz::region
