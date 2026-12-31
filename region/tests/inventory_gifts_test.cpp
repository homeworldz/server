#undef NDEBUG
#include "homeworldz/inventory_gifts.h"

#include <cassert>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

using namespace homeworldz;
using region::InventoryGiver;

namespace {

// A grid that has what it needs for every item but "missing", and that answers
// for "slow" only when told to.
struct Grid {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::string> asked;
    bool answer_slow{};
    bool no_folder{};
};

class FakeTransport final : public grid::Transport {
public:
    explicit FakeTransport(Grid& grid) : grid_(grid) {}
    grid::HttpResponse send(std::string_view method, std::string_view path, std::string_view body) override {
        std::unique_lock guard(grid_.mutex);
        grid_.asked.push_back(std::string(method) + ' ' + std::string(path));
        grid_.changed.notify_all();
        if (path.find("/system-folders/") != std::string_view::npos)
            return grid_.no_folder ? grid::HttpResponse{404, "{}"}
                                   : grid::HttpResponse{200, R"({"id":"top-folder","version":1})"};
        if (body.find("\"name\":\"slow\"") != std::string_view::npos)
            grid_.changed.wait(guard, [&] { return grid_.answer_slow; });
        if (body.find("\"name\":\"silent\"") != std::string_view::npos)
            throw std::runtime_error("no response from the grid");
        return {body.find("\"name\":\"missing\"") != std::string_view::npos ? 409 : 201, "{}"};
    }

private:
    Grid& grid_;
};

grid::InventoryItem item(std::string name) {
    grid::InventoryItem one;
    one.item_id = "item-" + name;
    one.asset_id = "asset-" + name;
    one.asset_type = 6;
    one.name = std::move(name);
    return one;
}

InventoryGiver::Outcome wait_for(InventoryGiver& giver) {
    for (int tries = 0; tries < 1000; ++tries) {
        auto outcomes = giver.take();
        if (!outcomes.empty()) {
            assert(outcomes.size() == 1);
            return outcomes.front();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    assert(false);
    return {};
}

} // namespace

int main() {
    const std::string person = "11111111-1111-4111-8111-111111111111";
    Grid grid;
    InventoryGiver giver([&] { return std::make_shared<FakeTransport>(grid); });
    // One item, to the folder for its type.
    {
        giver.give({1, person, "", {item("hat")}});
        const auto outcome = wait_for(giver);
        assert(outcome.id == 1 && outcome.recipient == person && outcome.error.empty());
        assert(outcome.folder_id == "top-folder" && outcome.parent_id.empty());
        assert(outcome.given.size() == 1 && outcome.refused.empty());
        assert(outcome.given[0].folder_id == "top-folder" && outcome.given[0].owner_id == person);
        assert(grid.asked.front().ends_with("/system-folders/6"));
    }
    // A folder. What the grid will not take, or does not answer for, does not
    // keep back the rest.
    {
        grid.asked.clear();
        giver.give({2, person, "Gifts", {item("missing"), item("hat"), item("silent"), item("coat")}});
        const auto outcome = wait_for(giver);
        assert(grid.asked.front().ends_with("/system-folders/8"));
        assert(outcome.parent_id == "top-folder" && outcome.folder_id != "top-folder");
        assert(outcome.given.size() == 2 && outcome.given[1].name == "coat");
        assert(outcome.given[1].folder_id == outcome.folder_id);
        assert((outcome.refused == std::vector<std::string>{"missing", "silent"}));
        assert(!outcome.error.empty());
    }
    // Whoever gives does not wait, nor do other gifts.
    {
        giver.give({3, person, "", {item("slow")}});
        giver.give({4, person, "", {item("hat")}});
        assert(wait_for(giver).id == 4);
        assert(giver.take().empty());
        {
            const std::lock_guard guard(grid.mutex);
            grid.answer_slow = true;
        }
        grid.changed.notify_all();
        assert(wait_for(giver).id == 3);
    }
    {
        grid.no_folder = true;
        giver.give({5, person, "Gifts", {item("hat")}});
        const auto outcome = wait_for(giver);
        assert(outcome.given.empty() && outcome.refused.size() == 1 && !outcome.error.empty());
        grid.no_folder = false;
    }
    // Stopping finishes what was begun and says so of what was not.
    {
        grid.answer_slow = false;
        grid.asked.clear();
        for (std::uint64_t id = 10; id < 16; ++id) giver.give({id, person, "", {item("slow")}});
        {
            std::unique_lock guard(grid.mutex);
            grid.changed.wait(guard, [&] { return grid.asked.size() == 8; }); // four at a time
        }
        std::thread stopping([&] { giver.stop(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        {
            const std::lock_guard guard(grid.mutex);
            grid.answer_slow = true;
        }
        grid.changed.notify_all();
        stopping.join();
        std::size_t given = 0, refused = 0;
        for (const auto& outcome : giver.take()) {
            given += outcome.given.size();
            refused += outcome.refused.size();
        }
        assert(given == 4 && refused == 2);
    }
    return 0;
}
