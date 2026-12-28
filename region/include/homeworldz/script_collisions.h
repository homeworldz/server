#pragma once

// What the collision events are raised from: the pairs of things the physics
// step found touching, followed from tick to tick so that a pair's first
// touch, its going on and its end are each told once.
//
// Everything here is the bookkeeping alone. Which scripts hear of a pair, and
// what they are told about the other party, is the region's part.

#include "homeworldz/scene.h"

#include <chrono>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace homeworldz::region {

// Two entities touching, or one entity and the land, which is entity 0.
struct Touch {
    scene::EntityId first{};
    scene::EntityId second{};
    scene::Vector3 point;
};

enum class TouchPhase { began, continues, ended };

struct TouchChange {
    scene::EntityId first{};
    scene::EntityId second{};
    scene::Vector3 point;
    TouchPhase phase{TouchPhase::began};
};

class CollisionTracker {
public:
    using Clock = std::chrono::steady_clock;
    // A pair that goes on touching is told again this often, not every step:
    // a script's queue is short and a step is 22 ms.
    static constexpr std::chrono::milliseconds repeat{100};
    // A pair is over when it has not been seen touching for this long. The
    // solver stops reporting a pair for a step here and there, and for good
    // once both bodies have come to rest.
    static constexpr std::chrono::milliseconds linger{200};

    // The touches since the last call, in any order and with repeats; what
    // changed comes back with each pair's lower entity first.
    std::vector<TouchChange> advance(std::span<const Touch> seen, Clock::time_point now);
    std::size_t size() const { return held_.size(); }

private:
    struct Held {
        scene::Vector3 point;
        Clock::time_point seen;
        Clock::time_point told;
    };
    std::map<std::pair<scene::EntityId, scene::EntityId>, Held> held_;
};

// llCollisionFilter: with `accept`, only what fits the name and key is told;
// without it, what fits is not. An empty name or key fits anything.
struct CollisionFilter {
    std::string name;
    std::string id;
    bool accept{true};
};
bool collision_passes(const CollisionFilter& filter, std::string_view name, std::string_view id);

} // namespace homeworldz::region
