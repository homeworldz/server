#include "homeworldz/script_collisions.h"

#include <iostream>

namespace region = homeworldz::region;

int main() {
    int failures = 0;
    const auto check = [&](bool passed, const char* what) {
        if (passed) return;
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    };
    using Phase = region::TouchPhase;
    using std::chrono::milliseconds;
    region::CollisionTracker tracker;
    const auto start = region::CollisionTracker::Clock::time_point{} + std::chrono::hours(1);
    const auto count = [](const std::vector<region::TouchChange>& changes, Phase phase) {
        std::size_t found = 0;
        for (const auto& change : changes) found += change.phase == phase ? 1 : 0;
        return found;
    };

    // A first touch is told once, however many times the step reported it
    // and whichever way round, with the lower entity first.
    const std::vector<region::Touch> crate_on_floor{{7, 3, {1, 2, 3}}, {3, 7, {1, 2, 3}}, {7, 7, {}}};
    auto changes = tracker.advance(crate_on_floor, start);
    check(changes.size() == 1 && changes[0].phase == Phase::began && changes[0].first == 3 &&
          changes[0].second == 7 && changes[0].point.z == 3, "a pair begins once, lower entity first");

    // Going on, it is told again only when a tenth of a second has passed.
    changes = tracker.advance(crate_on_floor, start + milliseconds(22));
    check(changes.empty(), "a pair still touching the next step says nothing yet");
    changes = tracker.advance(crate_on_floor, start + milliseconds(110));
    check(changes.size() == 1 && changes[0].phase == Phase::continues, "and says it goes on after a tenth of a second");
    changes = tracker.advance(crate_on_floor, start + milliseconds(132));
    check(changes.empty(), "then not again at once");

    // A step or two without it is not its end; a fifth of a second is.
    changes = tracker.advance({}, start + milliseconds(154));
    check(changes.empty() && tracker.size() == 1, "a step without the pair does not end it");
    changes = tracker.advance(crate_on_floor, start + milliseconds(176));
    check(count(changes, Phase::began) == 0, "nor does its return begin it again");
    changes = tracker.advance({}, start + milliseconds(300));
    check(changes.empty(), "it lingers until a fifth of a second has gone");
    changes = tracker.advance({}, start + milliseconds(380));
    check(changes.size() == 1 && changes[0].phase == Phase::ended && changes[0].first == 3 &&
          changes[0].second == 7 && tracker.size() == 0, "then ends, once");
    changes = tracker.advance(crate_on_floor, start + milliseconds(400));
    check(count(changes, Phase::began) == 1, "and touching again begins anew");

    // The land is entity 0 and pairs like any other; pairs are kept apart.
    const std::vector<region::Touch> two{{7, 0, {5, 5, 20}}, {7, 3, {}}};
    changes = tracker.advance(two, start + milliseconds(420));
    check(count(changes, Phase::began) == 1 && changes[0].first == 0 && changes[0].second == 7,
          "the land is a party like any other");

    // llCollisionFilter.
    const std::string_view crate = "8f0c0b4e-0000-4000-8000-000000000001";
    check(region::collision_passes({}, "Crate", crate), "no filter lets everything through");
    check(region::collision_passes({"Crate", "", true}, "Crate", crate) &&
          !region::collision_passes({"Crate", "", true}, "Barrel", crate), "accepting by name");
    check(!region::collision_passes({"Crate", "", false}, "Crate", crate) &&
          region::collision_passes({"Crate", "", false}, "Barrel", crate), "rejecting by name");
    check(region::collision_passes({"", std::string(crate), true}, "Anything", crate) &&
          !region::collision_passes({"", std::string(crate), true}, "Anything",
                                    "8f0c0b4e-0000-4000-8000-000000000002"), "accepting by key");
    check(!region::collision_passes({"Crate", std::string(crate), true}, "Barrel", crate),
          "name and key must both fit");
    check(!region::collision_passes({"", "00000000-0000-0000-0000-000000000000", false}, "Crate", crate),
          "rejecting everything");

    if (failures == 0) std::cout << "script collisions: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
