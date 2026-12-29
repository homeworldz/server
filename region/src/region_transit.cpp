#include "homeworldz/region_transit.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>

#include "homeworldz/llsd_xml.h"
#include "homeworldz/session_protocol.h"
#include <string>
#include <string_view>
#include <utility>

namespace homeworldz::region {

OpenSides open_sides_at(int region_grid_x, int region_grid_y,
                        int region_size_x, int region_size_y,
                        std::array<double, 2> position,
                        std::span<const grid::RegionNeighbor> neighbors) {
    // Into [0, size), so the far edge's own cell is the last one inside.
    const auto inside = [](double value, int size) {
        const auto upper = std::nextafter(static_cast<double>((std::max)(size, 1)), 0.0);
        return std::clamp(std::isfinite(value) ? value : 0.0, 0.0, upper);
    };
    const auto cell_x = region_grid_x +
        static_cast<int>(std::floor(inside(position[0], region_size_x) / 256.0));
    const auto cell_y = region_grid_y +
        static_cast<int>(std::floor(inside(position[1], region_size_y) / 256.0));
    // size_x/size_y are metres. A facet reports 256x256 and is one cell; read
    // as cells it would cover a 256-cell square and open every side there is.
    const auto covered = [&](int want_x, int want_y) {
        return std::any_of(neighbors.begin(), neighbors.end(),
            [&](const grid::RegionNeighbor& neighbor) {
                const auto cells_x = (std::max)(neighbor.size_x, 256) / 256;
                const auto cells_y = (std::max)(neighbor.size_y, 256) / 256;
                return neighbor.online &&
                       want_x >= neighbor.grid_x && want_x < neighbor.grid_x + cells_x &&
                       want_y >= neighbor.grid_y && want_y < neighbor.grid_y + cells_y;
            });
    };
    return OpenSides{covered(cell_x - 1, cell_y), covered(cell_x + 1, cell_y),
                     covered(cell_x, cell_y - 1), covered(cell_x, cell_y + 1)};
}

std::optional<std::array<float, 3>> resolve_region_teleport_position(
    int region_grid_x, int region_grid_y, int region_size_x, int region_size_y,
    std::uint64_t requested_handle, std::array<float, 3> requested_position) {
    constexpr std::uint64_t map_cell_metres = 256;
    if (region_grid_x < 0 || region_grid_y < 0 || region_size_x <= 0 || region_size_y <= 0 ||
        region_size_x % map_cell_metres != 0 || region_size_y % map_cell_metres != 0 ||
        !std::isfinite(requested_position[0]) || !std::isfinite(requested_position[1]) ||
        !std::isfinite(requested_position[2]))
        return std::nullopt;
    const auto handle_x = requested_handle >> 32;
    const auto handle_y = requested_handle & 0xffffffffULL;
    if (handle_x % map_cell_metres != 0 || handle_y % map_cell_metres != 0) return std::nullopt;
    const auto origin_x = static_cast<std::uint64_t>(region_grid_x) * map_cell_metres;
    const auto origin_y = static_cast<std::uint64_t>(region_grid_y) * map_cell_metres;
    if (handle_x < origin_x || handle_x >= origin_x + static_cast<std::uint64_t>(region_size_x) ||
        handle_y < origin_y || handle_y >= origin_y + static_cast<std::uint64_t>(region_size_y))
        return std::nullopt;

    // Firestorm normally uses the Region's southwest handle and full variable-
    // Region coordinates. Some map and SLURL paths instead quantize the handle
    // to an internal 256 m tile and send coordinates relative to that tile.
    if (handle_x != origin_x || handle_y != origin_y) {
        requested_position[0] += static_cast<float>(handle_x - origin_x);
        requested_position[1] += static_cast<float>(handle_y - origin_y);
    }
    if (requested_position[0] < 0.0F || requested_position[0] > region_size_x ||
        requested_position[1] < 0.0F || requested_position[1] > region_size_y)
        return std::nullopt;
    return requested_position;
}

std::vector<std::uint32_t> child_circuit_farewell_ids(
    std::span<const FacetOccupant> occupants, int facet,
    std::string_view recipient_session) {
    std::vector<std::uint32_t> ids;
    for (const auto& occupant : occupants) {
        // A child circuit is filled with one facet and updated with one facet,
        // so it holds one facet's ids and nothing else. Naming another's would
        // be harmless — a viewer ignores an id it never held — but it would
        // also mean this no longer describes what that circuit was shown, and
        // the next reader would have to work out which.
        if (occupant.facet != facet) continue;
        if (!occupant.session_id.empty() && occupant.session_id == recipient_session) continue;
        ids.push_back(occupant.local_id);
    }
    return ids;
}

std::optional<BorderCrossing> plan_border_crossing(
    int source_grid_x, int source_grid_y, int source_size_x, int source_size_y,
    std::array<double, 3> source_position,
    std::span<const grid::RegionNeighbor> neighbors, double destination_inset) {
    if (source_size_x <= 0 || source_size_y <= 0 || destination_inset < 0.0 ||
        !std::isfinite(source_position[0]) || !std::isfinite(source_position[1]) ||
        !std::isfinite(source_position[2]))
        return std::nullopt;
    struct CrossedBorder {
        std::string_view direction;
        double overflow;
    };
    std::array<CrossedBorder, 4> crossed{};
    std::size_t crossed_count{};
    if (source_position[0] < 0.0)
        crossed[crossed_count++] = {"west", -source_position[0]};
    if (source_position[0] > source_size_x)
        crossed[crossed_count++] = {"east", source_position[0] - source_size_x};
    if (source_position[1] < 0.0)
        crossed[crossed_count++] = {"south", -source_position[1]};
    if (source_position[1] > source_size_y)
        crossed[crossed_count++] = {"north", source_position[1] - source_size_y};
    std::sort(crossed.begin(), crossed.begin() + crossed_count,
              [](const CrossedBorder& first, const CrossedBorder& second) {
                  return first.overflow > second.overflow;
              });
    constexpr double map_cell_metres = 256.0;
    const auto global_x = source_grid_x * map_cell_metres + source_position[0];
    const auto global_y = source_grid_y * map_cell_metres + source_position[1];
    for (std::size_t border_index = 0; border_index < crossed_count; ++border_index) {
        for (const auto& neighbor : neighbors) {
            if (!neighbor.online || neighbor.direction != crossed[border_index].direction ||
                neighbor.size_x <= 0 || neighbor.size_y <= 0)
                continue;
            const auto neighbor_x = neighbor.grid_x * map_cell_metres;
            const auto neighbor_y = neighbor.grid_y * map_cell_metres;
            const auto neighbor_max_x = neighbor_x + neighbor.size_x;
            const auto neighbor_max_y = neighbor_y + neighbor.size_y;
            const bool orthogonal_match =
                (neighbor.direction == "east" || neighbor.direction == "west")
                    ? global_y >= neighbor_y && global_y <= neighbor_max_y
                    : global_x >= neighbor_x && global_x <= neighbor_max_x;
            if (!orthogonal_match) continue;
            const auto maximum_x = std::max(destination_inset, neighbor.size_x - destination_inset);
            const auto maximum_y = std::max(destination_inset, neighbor.size_y - destination_inset);
            return BorderCrossing{
                neighbor,
                {static_cast<float>(std::clamp(global_x - neighbor_x,
                                               destination_inset, maximum_x)),
                 static_cast<float>(std::clamp(global_y - neighbor_y,
                                               destination_inset, maximum_y)),
                 static_cast<float>(source_position[2])}};
        }
    }
    return std::nullopt;
}

namespace {

// The envelope is written and read here and nowhere else, so it uses the
// smallest reader that can do the job rather than a JSON library the region
// does not otherwise carry. Every field is emitted, so every field is there to
// be found; a document missing one is rejected rather than defaulted, because
// a crossing that quietly defaults an owner or a position produces a plausible
// wrong object instead of a visible failure.
std::string_view json_string_field(std::string_view document, std::string_view name) {
    const std::string marker = "\"" + std::string(name) + "\":\"";
    const auto start = document.find(marker);
    if (start == std::string_view::npos) return {};
    const auto value_start = start + marker.size();
    const auto end = document.find('"', value_start);
    if (end == std::string_view::npos) return {};
    return document.substr(value_start, end - value_start);
}

std::optional<double> json_number_field(std::string_view document, std::string_view name) {
    const std::string marker = "\"" + std::string(name) + "\":";
    const auto start = document.find(marker);
    if (start == std::string_view::npos) return std::nullopt;
    const auto rest = document.substr(start + marker.size());
    double value{};
    const auto result = std::from_chars(rest.data(), rest.data() + rest.size(), value);
    if (result.ec != std::errc{} || result.ptr == rest.data()) return std::nullopt;
    return value;
}

// A bracketed run of numbers, read as exactly `count` of them. A vector that
// arrived short is a malformed document, not a vector of zeroes.
template <std::size_t count>
std::optional<std::array<double, count>> json_number_array(
    std::string_view document, std::string_view name) {
    const std::string marker = "\"" + std::string(name) + "\":[";
    const auto start = document.find(marker);
    if (start == std::string_view::npos) return std::nullopt;
    auto rest = document.substr(start + marker.size());
    std::array<double, count> values{};
    for (std::size_t index = 0; index < count; ++index) {
        while (!rest.empty() && (rest.front() == ' ' || rest.front() == ',')) rest.remove_prefix(1);
        const auto result = std::from_chars(rest.data(), rest.data() + rest.size(), values[index]);
        if (result.ec != std::errc{} || result.ptr == rest.data()) return std::nullopt;
        rest.remove_prefix(static_cast<std::size_t>(result.ptr - rest.data()));
    }
    while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
    if (rest.empty() || rest.front() != ']') return std::nullopt;
    return values;
}

std::vector<std::string> json_string_array(std::string_view document, std::string_view name) {
    std::vector<std::string> values;
    const std::string marker = "\"" + std::string(name) + "\":[";
    const auto start = document.find(marker);
    if (start == std::string_view::npos) return values;
    auto rest = document.substr(start + marker.size());
    while (!rest.empty() && rest.front() != ']') {
        if (rest.front() != '"') {
            rest.remove_prefix(1);
            continue;
        }
        rest.remove_prefix(1);
        const auto end = rest.find('"');
        if (end == std::string_view::npos) return values;
        values.emplace_back(rest.substr(0, end));
        rest.remove_prefix(end + 1);
    }
    return values;
}

// The worn set, as an array of objects rather than the string arrays above.
//
// Returns nullopt for a malformed element, and never a partial set. Half a worn
// set is worse than none: it dresses the avatar in some of its clothes and looks
// like a successful establishment. An empty array is a different answer and a
// legitimate one — it means wearing nothing.
std::optional<std::vector<grid::WornAttachment>> json_worn_array(
    std::string_view document, std::string_view name) {
    std::vector<grid::WornAttachment> worn;
    const std::string marker = "\"" + std::string(name) + "\":[";
    const auto start = document.find(marker);
    if (start == std::string_view::npos) return std::nullopt;
    auto rest = document.substr(start + marker.size());
    while (!rest.empty() && rest.front() != ']') {
        if (rest.front() != '{') {
            rest.remove_prefix(1);
            continue;
        }
        const auto close = rest.find('}');
        if (close == std::string_view::npos) return std::nullopt;
        const auto element = rest.substr(0, close);
        const auto item = json_string_field(element, "itemId");
        const auto point = json_number_field(element, "attachmentPoint");
        // Zero means "wherever the item says", which the region resolves long
        // before worn state is stored; an unresolved point arriving here is a
        // question mistaken for an answer.
        if (item.empty() || !point || *point < 1.0 || *point > 127.0)
            return std::nullopt;
        // Both or neither: an offset without its rotation is half a placement.
        const auto position = json_number_array<3>(element, "position");
        const auto rotation = json_number_array<3>(element, "rotation");
        if (position.has_value() != rotation.has_value()) return std::nullopt;
        std::optional<grid::WornPlacement> placement;
        if (position) {
            for (const auto& values : {*position, *rotation})
                for (const auto value : values)
                    if (!std::isfinite(value)) return std::nullopt;
            placement = grid::WornPlacement{*position, *rotation};
        }
        worn.push_back({std::string(item), static_cast<std::uint8_t>(*point), placement});
        rest.remove_prefix(close + 1);
    }
    return worn;
}

// The riders, in the same shape as the worn set and refused whole for the same
// reason: a rider half-described would be seated somewhere plausible and wrong.
// Absent is an empty list, from a source that predates seated crossings.
std::optional<std::vector<ObjectTransitSitter>> json_sitter_array(
    std::string_view document, std::string_view name) {
    std::vector<ObjectTransitSitter> sitters;
    const std::string marker = "\"" + std::string(name) + "\":[";
    const auto start = document.find(marker);
    if (start == std::string_view::npos) return sitters;
    auto rest = document.substr(start + marker.size());
    while (!rest.empty() && rest.front() != ']') {
        if (rest.front() != '{') {
            rest.remove_prefix(1);
            continue;
        }
        const auto close = rest.find('}');
        if (close == std::string_view::npos) return std::nullopt;
        const auto element = rest.substr(0, close);
        const auto agent = json_string_field(element, "agentId");
        const auto prim = json_string_field(element, "primObjectId");
        const auto position = json_number_array<3>(element, "position");
        const auto rotation = json_number_array<3>(element, "rotation");
        if (agent.empty() || prim.empty() || !position || !rotation) return std::nullopt;
        for (const auto& values : {*position, *rotation})
            for (const auto value : values)
                if (!std::isfinite(value)) return std::nullopt;
        const auto animation_ids = json_string_array(element, "animationIds");
        const auto animation_sources = json_string_array(element, "animationSources");
        if (animation_ids.size() != animation_sources.size()) return std::nullopt;
        std::vector<RiderAnimation> animations;
        for (std::size_t index = 0; index < animation_ids.size(); ++index)
            animations.push_back({animation_ids[index], animation_sources[index]});
        sitters.push_back({std::string(agent), std::string(prim), *position, *rotation,
                           std::move(animations)});
        rest.remove_prefix(close + 1);
    }
    return sitters;
}

std::vector<ScriptGrant> json_grant_array(std::string_view document) {
    std::vector<ScriptGrant> grants;
    constexpr std::string_view marker = "\"grants\":[";
    const auto start = document.find(marker);
    if (start == std::string_view::npos) return grants;
    auto rest = document.substr(start + marker.size());
    while (!rest.empty() && rest.front() != ']') {
        const auto close = rest.find('}');
        if (close == std::string_view::npos) break;
        const auto element = rest.substr(0, close);
        const auto number = [&](std::string_view name) {
            return static_cast<std::int32_t>(json_number_field(element, name).value_or(0));
        };
        ScriptGrant grant{std::string(json_string_field(element, "scriptObjectId")),
            std::string(json_string_field(element, "scriptItemId")),
            std::string(json_string_field(element, "agentId")), number("mask"), number("controls"),
            number("accept") != 0, number("passOn") != 0, number("held")};
        if (!grant.object_id.empty() && !grant.item_id.empty() && !grant.agent_id.empty())
            grants.push_back(std::move(grant));
        rest.remove_prefix(close + 1);
    }
    return grants;
}

// The nested linkset asset, lifted out whole. It is itself JSON, so it travels
// raw rather than escaped into a string: the crossing hands the destination
// the same bytes a take would have written, and the destination reads them
// with the same parser.
std::string_view json_nested_object(std::string_view document, std::string_view name) {
    const std::string marker = "\"" + std::string(name) + "\":{";
    const auto start = document.find(marker);
    if (start == std::string_view::npos) return {};
    const auto object_start = start + marker.size() - 1;
    std::size_t depth = 0;
    bool quoted_text = false;
    bool escaped = false;
    for (auto index = object_start; index < document.size(); ++index) {
        const auto character = document[index];
        if (quoted_text) {
            if (escaped) escaped = false;
            else if (character == '\\') escaped = true;
            else if (character == '"') quoted_text = false;
            continue;
        }
        if (character == '"') quoted_text = true;
        else if (character == '{') ++depth;
        else if (character == '}' && --depth == 0)
            return document.substr(object_start, index - object_start + 1);
    }
    return {};
}

std::string quoted_string(std::string_view value) {
    std::string result{'"'};
    for (const auto character : value) {
        if (character == '"' || character == '\\') result.push_back('\\');
        result.push_back(character);
    }
    result.push_back('"');
    return result;
}

// Round-trip precision, deliberately: a crossing that rounded a position would
// move the object, and one that rounded a velocity would bend its path.
std::string number(double value) {
    std::array<char, 32> buffer{};
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    return std::string(buffer.data(), result.ptr);
}

template <std::size_t count>
std::string number_array(const std::array<double, count>& values) {
    std::string result{'['};
    for (std::size_t index = 0; index < count; ++index) {
        if (index != 0) result.push_back(',');
        result += number(values[index]);
    }
    result.push_back(']');
    return result;
}

} // namespace

std::string encode_object_transit(const ObjectTransit& transit) {
    std::string children{'['};
    for (std::size_t index = 0; index < transit.child_object_ids.size(); ++index) {
        if (index != 0) children.push_back(',');
        children += quoted_string(transit.child_object_ids[index]);
    }
    children.push_back(']');
    std::string sitters{'['};
    for (std::size_t index = 0; index < transit.sitters.size(); ++index) {
        const auto& sitter = transit.sitters[index];
        if (index != 0) sitters.push_back(',');
        std::string animation_ids{'['};
        std::string animation_sources{'['};
        for (std::size_t played = 0; played < sitter.animations.size(); ++played) {
            if (played != 0) {
                animation_ids.push_back(',');
                animation_sources.push_back(',');
            }
            animation_ids += quoted_string(sitter.animations[played].animation_id);
            animation_sources += quoted_string(sitter.animations[played].source_id);
        }
        animation_ids.push_back(']');
        animation_sources.push_back(']');
        sitters += "{\"agentId\":" + quoted_string(sitter.agent_id) +
                   ",\"primObjectId\":" + quoted_string(sitter.prim_object_id) +
                   ",\"position\":" + number_array(sitter.position) +
                   ",\"rotation\":" + number_array(sitter.rotation) +
                   ",\"animationIds\":" + animation_ids +
                   ",\"animationSources\":" + animation_sources + '}';
    }
    sitters.push_back(']');
    std::string grants{'['};
    for (const auto& grant : transit.grants)
        grants += (grants.size() == 1 ? "" : ",") + std::string{"{\"scriptObjectId\":"} +
            quoted_string(grant.object_id) + ",\"scriptItemId\":" + quoted_string(grant.item_id) +
            ",\"agentId\":" + quoted_string(grant.agent_id) + ",\"mask\":" + std::to_string(grant.mask) +
            ",\"controls\":" + std::to_string(grant.controls) + ",\"accept\":" + (grant.accept ? "1" : "0") +
            ",\"passOn\":" + (grant.pass_on ? "1" : "0") +
            ",\"held\":" + std::to_string(grant.held) + '}';
    grants.push_back(']');
    return std::string{"{\"id\":"} + quoted_string(transit.id) +
        ",\"sourceRegionId\":" + quoted_string(transit.source_region_id) +
        ",\"destinationRegionId\":" + quoted_string(transit.destination_region_id) +
        ",\"objectId\":" + quoted_string(transit.object_id) +
        ",\"childObjectIds\":" + children +
        ",\"ownerId\":" + quoted_string(transit.owner_id) +
        ",\"creationDate\":" + std::to_string(transit.creation_date) +
        ",\"position\":" + number_array(transit.position) +
        (transit.facet_grid
             ? ",\"facetGridX\":" + std::to_string((*transit.facet_grid)[0]) +
                   ",\"facetGridY\":" + std::to_string((*transit.facet_grid)[1])
             : std::string{}) +
        ",\"rotation\":" + number_array(transit.rotation) +
        ",\"linearVelocity\":" + number_array(transit.linear_velocity) +
        ",\"angularVelocity\":" + number_array(transit.angular_velocity) +
        // After every top-level field the parser finds by name, so a rider's
        // own "position" is never mistaken for the object's.
        ",\"sitters\":" + sitters + ",\"grants\":" + grants +
        ",\"linkset\":" + transit.linkset + "}";
}

std::optional<ObjectTransit> parse_object_transit(std::string_view document) {
    ObjectTransit transit;
    transit.id = json_string_field(document, "id");
    transit.source_region_id = json_string_field(document, "sourceRegionId");
    transit.destination_region_id = json_string_field(document, "destinationRegionId");
    transit.object_id = json_string_field(document, "objectId");
    transit.child_object_ids = json_string_array(document, "childObjectIds");
    transit.owner_id = json_string_field(document, "ownerId");
    transit.linkset = json_nested_object(document, "linkset");
    const auto creation_date = json_number_field(document, "creationDate");
    const auto position = json_number_array<3>(document, "position");
    const auto rotation = json_number_array<4>(document, "rotation");
    const auto linear = json_number_array<3>(document, "linearVelocity");
    const auto angular = json_number_array<3>(document, "angularVelocity");
    // Only up to the linkset, which is a whole asset and not this document's.
    const auto sitters = json_sitter_array(
        document.substr(0, document.find("\"linkset\":")), "sitters");
    if (!sitters) return std::nullopt;
    transit.sitters = *sitters;
    transit.grants = json_grant_array(document.substr(0, document.find("\"linkset\":")));
    {
        const auto before_linkset = document.substr(0, document.find("\"linkset\":"));
        const auto facet_x = json_number_field(before_linkset, "facetGridX");
        const auto facet_y = json_number_field(before_linkset, "facetGridY");
        if (facet_x.has_value() != facet_y.has_value()) return std::nullopt;
        if (facet_x) transit.facet_grid = std::array<int, 2>{static_cast<int>(*facet_x),
                                                              static_cast<int>(*facet_y)};
    }
    if (transit.id.empty() || transit.source_region_id.empty() ||
        transit.destination_region_id.empty() || transit.object_id.empty() ||
        transit.owner_id.empty() || transit.linkset.empty() ||
        transit.source_region_id == transit.destination_region_id ||
        !creation_date || !position || !rotation || !linear || !angular)
        return std::nullopt;
    transit.creation_date = static_cast<std::uint64_t>(*creation_date);
    transit.position = *position;
    transit.rotation = *rotation;
    transit.linear_velocity = *linear;
    transit.angular_velocity = *angular;
    for (const auto& values : {transit.position, transit.linear_velocity, transit.angular_velocity})
        for (const auto value : values)
            if (!std::isfinite(value)) return std::nullopt;
    for (const auto value : transit.rotation)
        if (!std::isfinite(value)) return std::nullopt;
    return transit;
}

std::string object_cancel_object_id(std::string_view body) {
    return std::string(json_string_field(body, "objectId"));
}

bool InboundObjectRegistry::stage(ObjectTransit transit, std::string_view local_region_id,
                                  std::chrono::steady_clock::time_point now,
                                  std::chrono::seconds lifetime) {
    purge(now);
    if (transit.id.empty() || transit.destination_region_id != local_region_id ||
        transit.source_region_id.empty() ||
        transit.source_region_id == transit.destination_region_id ||
        lifetime <= std::chrono::seconds::zero())
        return false;
    // An already-arrived transit does not stage again. The source is retrying
    // a call whose answer it never heard, and re-staging would let a second
    // activation rez the object a second time.
    if (arrived(transit.id)) return true;
    const auto found = staged_.find(transit.id);
    if (found != staged_.end() && found->second.transit.object_id != transit.object_id)
        return false;
    const auto id = transit.id;
    staged_.insert_or_assign(id, Entry{std::move(transit), now + lifetime});
    return true;
}

std::optional<ObjectTransit> InboundObjectRegistry::activate(
    std::string_view transit_id, std::chrono::steady_clock::time_point now) {
    purge(now);
    const auto found = staged_.find(std::string(transit_id));
    if (found == staged_.end()) return std::nullopt;
    auto transit = std::move(found->second.transit);
    staged_.erase(found);
    return transit;
}

bool InboundObjectRegistry::arrived(std::string_view transit_id) const {
    return arrived_.find(std::string(transit_id)) != arrived_.end();
}

void InboundObjectRegistry::note_arrival(std::string_view transit_id,
                                         std::chrono::steady_clock::time_point now,
                                         std::chrono::seconds memory) {
    if (transit_id.empty()) return;
    arrived_.insert_or_assign(std::string(transit_id), now + memory);
}

void InboundObjectRegistry::discard(std::string_view transit_id) {
    staged_.erase(std::string(transit_id));
}

std::size_t InboundObjectRegistry::size(std::chrono::steady_clock::time_point now) {
    purge(now);
    return staged_.size();
}

void InboundObjectRegistry::purge(std::chrono::steady_clock::time_point now) {
    std::erase_if(staged_, [&](const auto& entry) { return entry.second.expires_at <= now; });
    std::erase_if(arrived_, [&](const auto& entry) { return entry.second <= now; });
}

bool InboundTransitRegistry::stage(const grid::AvatarTransit& transit,
                                   std::string_view local_region_id,
                                   std::chrono::steady_clock::time_point now,
                                   std::chrono::seconds lifetime) {
    purge(now);
    if (transit.state != "accepted" || transit.id.empty() || transit.generation == 0 ||
        transit.agent_id.empty() || transit.session_id.empty() ||
        transit.source_region_id.empty() || transit.destination_region_id != local_region_id ||
        transit.source_region_id == transit.destination_region_id || lifetime <= std::chrono::seconds::zero())
        return false;
    const auto found = entries_.find(transit.session_id);
    if (found != entries_.end() &&
        (found->second.transit.id != transit.id ||
         found->second.transit.generation != transit.generation))
        return false;
    entries_.insert_or_assign(transit.session_id, Entry{transit, now + lifetime});
    return true;
}

const grid::AvatarTransit* InboundTransitRegistry::authorize(
    std::string_view agent_id, std::string_view session_id,
    std::chrono::steady_clock::time_point now) {
    purge(now);
    const auto found = entries_.find(std::string(session_id));
    if (found == entries_.end() || found->second.transit.agent_id != agent_id) return nullptr;
    return &found->second.transit;
}

std::optional<grid::AvatarTransit> InboundTransitRegistry::consume(
    std::string_view session_id, std::chrono::steady_clock::time_point now) {
    purge(now);
    const auto found = entries_.find(std::string(session_id));
    if (found == entries_.end()) return std::nullopt;
    auto transit = std::move(found->second.transit);
    entries_.erase(found);
    return transit;
}

void InboundTransitRegistry::remove(std::string_view session_id) {
    entries_.erase(std::string(session_id));
}

std::size_t InboundTransitRegistry::size(std::chrono::steady_clock::time_point now) {
    purge(now);
    return entries_.size();
}

void InboundTransitRegistry::purge(std::chrono::steady_clock::time_point now) {
    std::erase_if(entries_, [&](const auto& entry) { return entry.second.expires_at <= now; });
}

std::string encode_arrival_scripts(const ArrivalScripts& arrival) {
    constexpr char digits[] = "0123456789abcdef";
    std::string document = "{\"kind\":" + quoted_string(arrival.kind) + ",\"scripts\":[";
    for (std::size_t index = 0; index < arrival.scripts.size(); ++index) {
        const auto& script = arrival.scripts[index];
        if (index != 0) document.push_back(',');
        document += "{\"objectId\":" + quoted_string(script.object_id) +
                    ",\"assetId\":" + quoted_string(script.item_id) + ",\"state\":\"";
        for (const auto character : script.state) {
            const auto byte = static_cast<unsigned char>(character);
            document.push_back(digits[byte >> 4]);
            document.push_back(digits[byte & 0x0f]);
        }
        document += "\"}";
    }
    return document + "]}";
}

std::optional<ArrivalScripts> parse_arrival_scripts(std::string_view document) {
    ArrivalScripts arrival;
    arrival.kind = std::string(json_string_field(document, "kind"));
    if (arrival.kind != "crossing" && arrival.kind != "teleport") return std::nullopt;
    constexpr std::string_view marker = "\"scripts\":[";
    const auto start = document.find(marker);
    if (start == std::string_view::npos) return std::nullopt;
    auto rest = document.substr(start + marker.size());
    const auto nibble = [](char character) {
        if (character >= '0' && character <= '9') return character - '0';
        if (character >= 'a' && character <= 'f') return character - 'a' + 10;
        return -1;
    };
    while (!rest.empty() && rest.front() != ']') {
        if (rest.front() != '{') {
            rest.remove_prefix(1);
            continue;
        }
        const auto close = rest.find('}');
        if (close == std::string_view::npos) return std::nullopt;
        const auto element = rest.substr(0, close);
        const auto object_id = json_string_field(element, "objectId");
        const auto item_id = json_string_field(element, "assetId");
        const auto hex = json_string_field(element, "state");
        if (object_id.empty() || item_id.empty() || hex.empty() || hex.size() % 2 != 0)
            return std::nullopt;
        std::string state(hex.size() / 2, '\0');
        for (std::size_t index = 0; index < state.size(); ++index) {
            const auto high = nibble(hex[index * 2]);
            const auto low = nibble(hex[index * 2 + 1]);
            if (high < 0 || low < 0) return std::nullopt;
            state[index] = static_cast<char>(high * 16 + low);
        }
        arrival.scripts.push_back({std::string(object_id), std::string(item_id), std::move(state)});
        rest.remove_prefix(close + 1);
    }
    // The array has to have closed: one cut short is a set with scripts missing.
    if (rest.empty()) return std::nullopt;
    return arrival;
}

std::string take_arrival_state(ArrivalScripts& arrival, std::string_view object_id,
                               std::string_view asset_id) {
    for (auto script = arrival.scripts.begin(); script != arrival.scripts.end(); ++script) {
        if (script->object_id != object_id || script->item_id != asset_id) continue;
        auto state = std::move(script->state);
        arrival.scripts.erase(script);
        return state;
    }
    return {};
}

std::string encode_child_agent_request(const ChildAgent& agent) {
    const std::array<double, 3> position{
        static_cast<double>(agent.position[0]),
        static_cast<double>(agent.position[1]),
        static_cast<double>(agent.position[2])};
    std::string worn{'['};
    for (std::size_t index = 0; index < agent.worn.size(); ++index) {
        if (index != 0) worn.push_back(',');
        const auto& entry = agent.worn[index];
        worn += "{\"itemId\":" + quoted_string(entry.item_id) +
            ",\"attachmentPoint\":" + std::to_string(static_cast<unsigned>(entry.attachment_point));
        if (entry.placement)
            worn += ",\"position\":" + number_array(entry.placement->position) +
                    ",\"rotation\":" + number_array(entry.placement->rotation);
        worn += "}";
    }
    worn.push_back(']');
    // Only a stated view is sent; zero draw distance means none was.
    std::string view;
    if (agent.draw_distance > 0.0F) {
        const std::array<double, 3> camera{
            static_cast<double>(agent.camera[0]),
            static_cast<double>(agent.camera[1]),
            static_cast<double>(agent.camera[2])};
        view = ",\"camera\":" + number_array(camera) +
            ",\"drawDistance\":" + std::to_string(agent.draw_distance);
    }
    // All-or-nothing: see has_appearance in the header.
    std::string appearance;
    if (agent.has_appearance()) {
        std::vector<std::byte> params;
        params.reserve(agent.visual_params.size());
        for (const auto value : agent.visual_params)
            params.push_back(static_cast<std::byte>(value));
        appearance = ",\"textureEntry\":" + quoted_string(session::base64(agent.texture_entry)) +
            ",\"visualParams\":" + quoted_string(session::base64(params)) +
            ",\"cofVersion\":" + std::to_string(agent.cof_version) +
            ",\"appearanceVersion\":" +
            std::to_string(static_cast<unsigned>(agent.appearance_version));
    }
    return std::string{"{\"agentId\":"} + quoted_string(agent.agent_id) +
        ",\"sessionId\":" + quoted_string(agent.session_id) +
        ",\"circuitCode\":" + std::to_string(agent.circuit_code) +
        ",\"homeRegionId\":" + quoted_string(agent.home_region_id) +
        ",\"facetGridX\":" + std::to_string(agent.facet_grid_x) +
        ",\"facetGridY\":" + std::to_string(agent.facet_grid_y) +
        ",\"position\":" + number_array(position) + view +
        ",\"worn\":" + worn + appearance + "}";
}

std::optional<ChildAgent> parse_child_agent_request(std::string_view document,
                                                   std::string* reason) {
    const auto refuse = [&](const char* because) {
        if (reason) *reason = because;
        return std::optional<ChildAgent>{};
    };
    ChildAgent agent;
    agent.agent_id = json_string_field(document, "agentId");
    agent.session_id = json_string_field(document, "sessionId");
    agent.home_region_id = json_string_field(document, "homeRegionId");
    const auto circuit_code = json_number_field(document, "circuitCode");
    const auto position = json_number_array<3>(document, "position");
    auto worn = json_worn_array(document, "worn");
    if (agent.agent_id.empty() || agent.session_id.empty() || agent.home_region_id.empty())
        return refuse("identity");
    // Absent or unreadable, not zero: zero is a real answer, see below.
    if (!circuit_code) return refuse("circuit_code");
    if (!position) return refuse("position");
    if (!worn) return refuse("worn");
    agent.worn = std::move(*worn);
    // Optional, and absent is a real answer: a source that predates facet-aware
    // offers says nothing, and nothing resolves to facet 0 — which is what a
    // single-facet region has and all this used to assume.
    if (const auto facet_grid_x = json_number_field(document, "facetGridX"))
        agent.facet_grid_x = static_cast<int>(*facet_grid_x);
    if (const auto facet_grid_y = json_number_field(document, "facetGridY"))
        agent.facet_grid_y = static_cast<int>(*facet_grid_y);
    // The appearance is optional as a whole and indivisible within itself. One
    // half of it is not a smaller appearance, it is a broken one, and it would
    // reach a viewer as an avatar wearing part of itself.
    const auto texture_entry = json_string_field(document, "textureEntry");
    const auto visual_params = json_string_field(document, "visualParams");
    if (texture_entry.empty() != visual_params.empty()) return refuse("appearance_half");
    if (!texture_entry.empty()) {
        const auto entry = llsd::decode_base64(texture_entry);
        const auto params = llsd::decode_base64(visual_params);
        const auto cof_version = json_number_field(document, "cofVersion");
        const auto appearance_version = json_number_field(document, "appearanceVersion");
        if (!entry || !params || entry->empty() || params->empty())
            return refuse("appearance_unreadable");
        if (!cof_version || !appearance_version) return refuse("appearance_versions");
        // The bounds encode_avatar_appearance itself enforces. Refused here
        // rather than there, where the only outcome available is an empty
        // message that nobody can trace back to this.
        if (entry->size() > 65535 || params->size() > 255) return refuse("appearance_oversized");
        if (*cof_version < 0.0 ||
            *cof_version > static_cast<double>((std::numeric_limits<std::uint32_t>::max)()))
            return refuse("cof_version");
        if (*appearance_version < 0.0 || *appearance_version > 1.0)
            return refuse("appearance_version");
        agent.texture_entry = *entry;
        agent.visual_params.reserve(params->size());
        for (const auto value : *params)
            agent.visual_params.push_back(static_cast<std::uint8_t>(value));
        agent.cof_version = static_cast<std::uint32_t>(*cof_version);
        agent.appearance_version = static_cast<std::uint8_t>(*appearance_version);
    }
    // Zero means "this avatar has no viewer circuit", which is what every
    // avatar on the client session transport has: circuit_code is an LLUDP
    // concept and those sessions never acquire one. It was refused here as
    // malformed, on the reasoning that an absent field becomes zero once it is
    // a number — but an absent field is already refused above, as unreadable
    // rather than as zero. So the check cost nothing against a viewer and
    // rejected every offer a client-only region ever made: two such regions
    // refused each other's child agents 400 in both directions, always,
    // reported 2026-08-24 and reproduced from the client's own logs.
    if (*circuit_code < 0.0 ||
        *circuit_code > static_cast<double>((std::numeric_limits<std::uint32_t>::max)()))
        return refuse("circuit_code_range");
    for (const auto value : *position)
        if (!std::isfinite(value)) return refuse("position_not_finite");
    agent.circuit_code = static_cast<std::uint32_t>(*circuit_code);
    agent.position = {
        static_cast<float>((*position)[0]),
        static_cast<float>((*position)[1]),
        static_cast<float>((*position)[2])};
    // The view is optional, as a source that predates it sends none, but a
    // camera without a draw distance (or the reverse) is not a smaller view.
    const auto camera = json_number_array<3>(document, "camera");
    const auto draw_distance = json_number_field(document, "drawDistance");
    if (camera.has_value() != draw_distance.has_value()) return refuse("view_half");
    if (camera) {
        for (const auto value : *camera)
            if (!std::isfinite(value)) return refuse("camera_not_finite");
        if (!std::isfinite(*draw_distance) || *draw_distance <= 0.0)
            return refuse("draw_distance");
        agent.camera = {static_cast<float>((*camera)[0]), static_cast<float>((*camera)[1]),
                        static_cast<float>((*camera)[2])};
        agent.draw_distance = static_cast<float>(*draw_distance);
    }
    // Whatever the request said about a seed is not carried: see the header.
    agent.seed.clear();
    return agent;
}

std::string encode_child_agent_acceptance(std::string_view seed, bool held) {
    return std::string{"{\"seed\":"} + quoted_string(std::string(seed)) +
        (held ? ",\"held\":true}" : "}");
}

std::string parse_child_agent_acceptance(std::string_view document) {
    return std::string{json_string_field(document, "seed")};
}

bool parse_child_agent_held(std::string_view document) {
    return document.find("\"held\":true") != std::string_view::npos;
}

std::string encode_child_agent_view(const ChildAgentView& view) {
    const auto widen = [](const std::array<float, 3>& values) {
        return std::array<double, 3>{static_cast<double>(values[0]),
                                     static_cast<double>(values[1]),
                                     static_cast<double>(values[2])};
    };
    return std::string{"{\"position\":"} + number_array(widen(view.position)) +
        ",\"camera\":" + number_array(widen(view.camera)) +
        ",\"drawDistance\":" + std::to_string(view.draw_distance) + "}";
}

std::optional<ChildAgentView> parse_child_agent_view(std::string_view document) {
    const auto position = json_number_array<3>(document, "position");
    const auto camera = json_number_array<3>(document, "camera");
    const auto draw_distance = json_number_field(document, "drawDistance");
    if (!position || !camera || !draw_distance) return std::nullopt;
    for (const auto value : *position)
        if (!std::isfinite(value)) return std::nullopt;
    for (const auto value : *camera)
        if (!std::isfinite(value)) return std::nullopt;
    if (!std::isfinite(*draw_distance) || *draw_distance <= 0.0) return std::nullopt;
    ChildAgentView view;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        view.position[axis] = static_cast<float>((*position)[axis]);
        view.camera[axis] = static_cast<float>((*camera)[axis]);
    }
    view.draw_distance = static_cast<float>(*draw_distance);
    return view;
}

bool child_view_changed(const ChildAgentView& sent, const ChildAgentView& current,
                        double camera_metres) {
    if (sent.draw_distance != current.draw_distance) return true;
    double squared = 0.0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const auto delta = static_cast<double>(current.camera[axis]) -
            static_cast<double>(sent.camera[axis]);
        squared += delta * delta;
    }
    return squared >= camera_metres * camera_metres;
}

InterestChanges child_interest_changes(std::span<const InterestCandidate> candidates,
                                       const std::unordered_set<std::uint32_t>& known,
                                       std::array<double, 3> camera, double draw_distance) {
    const auto in_range = [&](const InterestCandidate& candidate) {
        if (draw_distance <= 0.0) return true;
        double squared = 0.0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const auto delta = candidate.position[axis] - camera[axis];
            squared += delta * delta;
        }
        const auto reach = draw_distance + (std::max)(0.0, candidate.radius);
        return squared <= reach * reach;
    };
    // Independent subjects first, so that a dependant can ask whether what it
    // requires is shown.
    std::unordered_set<std::uint32_t> shown;
    for (const auto& candidate : candidates)
        if (candidate.requires_id == 0 && in_range(candidate)) shown.insert(candidate.id);
    std::vector<std::uint32_t> dependants_shown;
    for (const auto& candidate : candidates)
        if (candidate.requires_id != 0 && shown.contains(candidate.requires_id) &&
            in_range(candidate))
            dependants_shown.push_back(candidate.id);
    shown.insert(dependants_shown.begin(), dependants_shown.end());

    InterestChanges changes;
    for (const auto& candidate : candidates)
        if (candidate.requires_id == 0 && shown.contains(candidate.id) &&
            !known.contains(candidate.id))
            changes.entering.push_back(candidate.id);
    for (const auto& candidate : candidates)
        if (candidate.requires_id != 0 && shown.contains(candidate.id) &&
            !known.contains(candidate.id))
            changes.entering.push_back(candidate.id);
    // Leaving: dependants, then everything else, then what is not a candidate
    // any more. The last is sorted only so that the result does not depend on
    // the hash order of `known`.
    std::unordered_set<std::uint32_t> candidate_ids;
    for (const auto& candidate : candidates) candidate_ids.insert(candidate.id);
    for (const auto& candidate : candidates)
        if (candidate.requires_id != 0 && known.contains(candidate.id) &&
            !shown.contains(candidate.id))
            changes.leaving.push_back(candidate.id);
    for (const auto& candidate : candidates)
        if (candidate.requires_id == 0 && known.contains(candidate.id) &&
            !shown.contains(candidate.id))
            changes.leaving.push_back(candidate.id);
    std::vector<std::uint32_t> gone;
    for (const auto id : known)
        if (!candidate_ids.contains(id)) gone.push_back(id);
    std::sort(gone.begin(), gone.end());
    changes.leaving.insert(changes.leaving.end(), gone.begin(), gone.end());
    return changes;
}

const ChildAgent& ChildAgentRegistry::establish(
    ChildAgent agent, std::chrono::steady_clock::time_point now,
    std::chrono::seconds lifetime) {
    purge(now);
    const auto session_id = agent.session_id;
    const auto facet = agent.facet;
    const auto offered_seed = agent.seed;
    const auto existing = entries_.find(session_id);
    if (existing != entries_.end()) {
        // Everything the source told us may have moved on; the seed may not —
        // and "the seed" is per facet, because one session is a child on every
        // facet of this region that borders where it stands, and each of those
        // is a separate sim to the viewer. Keeping a single seed per record
        // answered the second facet with the first facet's URL.
        //
        // An offer that states no view leaves the one already held: views
        // arrive on their own call, and a re-sent offer saying nothing about
        // the camera has not said it moved.
        if (agent.draw_distance <= 0.0F) {
            agent.camera = existing->second.agent.camera;
            agent.draw_distance = existing->second.agent.draw_distance;
        }
        existing->second.agent = std::move(agent);
        existing->second.agent.seed =
            existing->second.seeds.try_emplace(facet, offered_seed).first->second;
        existing->second.expires_at = now + lifetime;
        return existing->second.agent;
    }
    auto& entry = entries_[session_id];
    entry.agent = std::move(agent);
    entry.agent.seed = entry.seeds.try_emplace(facet, offered_seed).first->second;
    entry.expires_at = now + lifetime;
    return entry.agent;
}

bool ChildAgentRegistry::renew(std::string_view session_id,
                               std::chrono::steady_clock::time_point now,
                               std::chrono::seconds lifetime) {
    if (session_id.empty()) return false;
    purge(now);
    const auto found = entries_.find(std::string(session_id));
    if (found == entries_.end()) return false;
    found->second.expires_at = now + lifetime;
    return true;
}

bool ChildAgentRegistry::update_view(std::string_view session_id, const ChildAgentView& view,
                                     std::chrono::steady_clock::time_point now,
                                     std::chrono::seconds lifetime) {
    if (session_id.empty()) return false;
    purge(now);
    const auto found = entries_.find(std::string(session_id));
    if (found == entries_.end()) return false;
    found->second.agent.position = view.position;
    found->second.agent.camera = view.camera;
    found->second.agent.draw_distance = view.draw_distance;
    found->second.expires_at = now + lifetime;
    return true;
}

const ChildAgent* ChildAgentRegistry::find(
    std::string_view session_id, std::chrono::steady_clock::time_point now) {
    if (session_id.empty()) return nullptr;
    purge(now);
    const auto found = entries_.find(std::string(session_id));
    return found == entries_.end() ? nullptr : &found->second.agent;
}

std::optional<ChildAgent> ChildAgentRegistry::promote(
    std::string_view session_id, std::chrono::steady_clock::time_point now) {
    if (session_id.empty()) return std::nullopt;
    purge(now);
    const auto found = entries_.find(std::string(session_id));
    if (found == entries_.end()) return std::nullopt;
    auto promoted = found->second.agent;
    entries_.erase(found);
    return promoted;
}

std::map<int, std::string> ChildAgentRegistry::seeds_of(
    std::string_view session_id, std::chrono::steady_clock::time_point now) {
    purge(now);
    const auto found = entries_.find(std::string(session_id));
    if (found == entries_.end()) return {};
    return found->second.seeds;
}

void ChildAgentRegistry::remove(std::string_view session_id) {
    if (session_id.empty()) return;
    entries_.erase(std::string(session_id));
}

std::vector<ChildAgent> ChildAgentRegistry::live(std::chrono::steady_clock::time_point now) {
    purge(now);
    std::vector<ChildAgent> children;
    children.reserve(entries_.size());
    for (const auto& [session_id, entry] : entries_) {
        static_cast<void>(session_id);
        children.push_back(entry.agent);
    }
    return children;
}

std::size_t ChildAgentRegistry::size(std::chrono::steady_clock::time_point now) {
    purge(now);
    return entries_.size();
}

void ChildAgentRegistry::purge(std::chrono::steady_clock::time_point now) {
    std::erase_if(entries_, [&](const auto& entry) {
        return entry.second.expires_at <= now;
    });
}

bool CapabilityArrivalGate::mark_seed_served(
    std::string_view session_id, std::string_view visit_id) {
    if (session_id.empty() || visit_id.empty()) return false;
    return served_seeds_.insert(key(session_id, visit_id)).second;
}

bool CapabilityArrivalGate::consume_seed(
    std::string_view session_id, std::string_view visit_id) {
    if (session_id.empty() || visit_id.empty()) return false;
    return served_seeds_.erase(key(session_id, visit_id)) != 0;
}

bool CapabilityArrivalGate::seed_served(
    std::string_view session_id, std::string_view visit_id) const {
    if (session_id.empty() || visit_id.empty()) return false;
    return served_seeds_.contains(key(session_id, visit_id));
}

void CapabilityArrivalGate::clear_session(std::string_view session_id) {
    if (session_id.empty()) return;
    const auto prefix = std::string(session_id) + '|';
    std::erase_if(served_seeds_, [&](const std::string& value) {
        return value.starts_with(prefix);
    });
}

std::size_t CapabilityArrivalGate::size() const {
    return served_seeds_.size();
}

std::string CapabilityArrivalGate::key(
    std::string_view session_id, std::string_view visit_id) {
    return std::string(session_id) + '|' + std::string(visit_id);
}

int facet_at_position(double x, double y, int columns, int rows, int facet_count) {
    const auto tile = [](double metres, int tiles) {
        if (tiles <= 1 || !(metres > 0.0)) return 0;
        return (std::min)(static_cast<int>(metres / 256.0), tiles - 1);
    };
    const auto columns_or_one = (std::max)(columns, 1);
    const auto facet = tile(y, rows) * columns_or_one + tile(x, columns_or_one);
    return (std::min)(facet, (std::max)(facet_count, 1) - 1);
}

bool region_borders(const std::vector<grid::RegionNeighbor>& neighbors,
                    std::string_view region_id) {
    if (region_id.empty()) return false;
    return std::any_of(neighbors.begin(), neighbors.end(),
                       [&](const grid::RegionNeighbor& neighbor) { return neighbor.id == region_id; });
}

std::optional<ChildRelease> parse_child_release_target(std::string_view target) {
    ChildRelease release;
    const auto query_at = target.find('?');
    release.session_id = std::string(target.substr(0, query_at));
    if (release.session_id.empty()) return std::nullopt;
    if (query_at == std::string_view::npos) return release;
    auto query = target.substr(query_at + 1);
    while (!query.empty()) {
        const auto amp = query.find('&');
        const auto pair = query.substr(0, amp);
        const auto eq = pair.find('=');
        if (eq != std::string_view::npos) {
            const auto name = pair.substr(0, eq);
            const auto value = std::string(pair.substr(eq + 1));
            if (name == "home") release.home_region_id = value;
            else if (name == "destination") release.destination_region_id = value;
        }
        if (amp == std::string_view::npos) break;
        query = query.substr(amp + 1);
    }
    return release;
}

std::string child_release_target(const ChildRelease& release) {
    if (release.home_region_id.empty()) return release.session_id;
    return release.session_id + "?home=" + release.home_region_id +
           "&destination=" + release.destination_region_id;
}

ChildReleaseAction decide_child_release(const ChildRelease& release, const ChildAgent* held,
                                        bool avatar_here, bool destination_borders_here) {
    if (release.home_region_id.empty()) return ChildReleaseAction::forget;
    if (held == nullptr || avatar_here) return ChildReleaseAction::ignore;
    if (held->home_region_id != release.home_region_id) return ChildReleaseAction::ignore;
    if (destination_borders_here) return ChildReleaseAction::keep;
    return ChildReleaseAction::close;
}

bool far_departure_closes(const ChildAgent* held, std::string_view destination_region_id,
                          bool avatar_here, const std::vector<grid::RegionNeighbor>& neighbors) {
    if (avatar_here || held == nullptr) return false;
    if (held->home_region_id != destination_region_id) return false;
    return !region_borders(neighbors, held->home_region_id);
}

} // namespace homeworldz::region
