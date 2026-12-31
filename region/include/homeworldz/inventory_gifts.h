#pragma once

#include "homeworldz/grid_client.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace homeworldz::region {

// Puts what scripts give into people's inventories, from threads that are not
// the region's. The grid keeps an item only once it has the item's assets, and
// it asks this region for the ones it lacks: a region waiting for the grid's
// answer cannot give them, so neither moves until the call is given up on.
class InventoryGiver {
public:
    using Connect = std::function<std::shared_ptr<grid::Transport>()>;
    struct Gift {
        std::uint64_t id{};
        std::string recipient;
        // A new folder of this name at the top of their inventory, or, when
        // empty, the folder for the item's type.
        std::string folder_name;
        std::vector<grid::InventoryItem> items;
    };
    struct Outcome {
        std::uint64_t id{};
        std::string recipient;
        std::string folder_id;
        std::string parent_id; // of a new folder
        // What arrived, with the folder it is in. The rest is in refused.
        std::vector<grid::InventoryItem> given;
        std::vector<std::string> refused;
        std::string error;
    };

    explicit InventoryGiver(Connect connect);
    ~InventoryGiver() { stop(); }
    InventoryGiver(const InventoryGiver&) = delete;
    InventoryGiver& operator=(const InventoryGiver&) = delete;

    void give(Gift gift);
    std::vector<Outcome> take();
    // Finishes the gifts being made. Those not begun are refused, for take().
    void stop();

private:
    void serve();
    Outcome make(Gift gift) const;

    Connect connect_;
    std::deque<Gift> gifts_;
    std::vector<Outcome> outcomes_;
    std::mutex mutex_;
    std::condition_variable ready_;
    bool stopping_{};
    std::vector<std::thread> workers_;
};

} // namespace homeworldz::region
