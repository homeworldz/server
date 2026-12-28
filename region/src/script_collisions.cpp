#include "homeworldz/script_collisions.h"

#include <algorithm>

namespace homeworldz::region {

std::vector<TouchChange> CollisionTracker::advance(std::span<const Touch> seen, Clock::time_point now) {
    std::vector<TouchChange> changes;
    for (const auto& touch : seen) {
        if (touch.first == touch.second) continue;
        const auto pair = std::minmax(touch.first, touch.second);
        const auto [found, fresh] = held_.try_emplace({pair.first, pair.second}, Held{touch.point, now, now});
        if (fresh) {
            changes.push_back({pair.first, pair.second, touch.point, TouchPhase::began});
            continue;
        }
        found->second.point = touch.point;
        found->second.seen = now;
    }
    for (auto held = held_.begin(); held != held_.end();) {
        auto& [pair, state] = *held;
        if (now - state.seen >= linger) {
            changes.push_back({pair.first, pair.second, state.point, TouchPhase::ended});
            held = held_.erase(held);
            continue;
        }
        if (state.seen == now && now - state.told >= repeat) {
            state.told = now;
            changes.push_back({pair.first, pair.second, state.point, TouchPhase::continues});
        }
        ++held;
    }
    return changes;
}

bool collision_passes(const CollisionFilter& filter, std::string_view name, std::string_view id) {
    constexpr std::string_view nobody = "00000000-0000-0000-0000-000000000000";
    const bool any_name = filter.name.empty();
    const bool any_id = filter.id.empty() || filter.id == nobody;
    // A filter that names nothing fits everything, so accepting lets all
    // through and rejecting lets none.
    const bool fits = (any_name || filter.name == name) && (any_id || filter.id == id);
    return filter.accept ? fits : !fits;
}

} // namespace homeworldz::region
