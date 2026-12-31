#include "homeworldz/inventory_gifts.h"

#include "homeworldz/viewer_capabilities.h"

#include <exception>
#include <utility>

namespace homeworldz::region {

InventoryGiver::InventoryGiver(Connect connect) : connect_(std::move(connect)) {
    constexpr int workers = 4;
    for (int index = 0; index < workers; ++index) workers_.emplace_back([this] { serve(); });
}

void InventoryGiver::give(Gift gift) {
    {
        const std::lock_guard guard(mutex_);
        gifts_.push_back(std::move(gift));
    }
    ready_.notify_one();
}

std::vector<InventoryGiver::Outcome> InventoryGiver::take() {
    const std::lock_guard guard(mutex_);
    return std::exchange(outcomes_, {});
}

void InventoryGiver::stop() {
    {
        const std::lock_guard guard(mutex_);
        stopping_ = true;
    }
    ready_.notify_all();
    for (auto& worker : workers_)
        if (worker.joinable()) worker.join();
    const std::lock_guard guard(mutex_);
    for (auto& gift : gifts_) {
        Outcome outcome{gift.id, gift.recipient, {}, {}, {}, {}, "the region is stopping"};
        for (const auto& item : gift.items) outcome.refused.push_back(item.name);
        outcomes_.push_back(std::move(outcome));
    }
    gifts_.clear();
}

void InventoryGiver::serve() {
    for (;;) {
        Gift gift;
        {
            std::unique_lock guard(mutex_);
            ready_.wait(guard, [&] { return stopping_ || !gifts_.empty(); });
            if (stopping_) return;
            gift = std::move(gifts_.front());
            gifts_.pop_front();
        }
        auto outcome = make(std::move(gift));
        const std::lock_guard guard(mutex_);
        outcomes_.push_back(std::move(outcome));
    }
}

InventoryGiver::Outcome InventoryGiver::make(Gift gift) const {
    Outcome outcome{gift.id, gift.recipient, {}, {}, {}, {}, {}};
    try {
        grid::Client client(connect_());
        constexpr int top_folder = 8;
        const auto folder = client.find_system_inventory_folder(
            gift.recipient, !gift.folder_name.empty() || gift.items.empty()
                                ? top_folder : gift.items.front().asset_type);
        if (!folder) {
            outcome.error = "the grid gave no folder to put it in";
        } else if (gift.folder_name.empty()) {
            outcome.folder_id = *folder;
        } else {
            const auto made = viewer::random_uuid();
            if (client.create_inventory_folder(gift.recipient, made, *folder, gift.folder_name, -1)) {
                outcome.folder_id = made;
                outcome.parent_id = *folder;
            } else {
                outcome.error = "the grid refused the folder";
            }
        }
    } catch (const std::exception& error) {
        outcome.folder_id.clear();
        outcome.error = error.what();
    }
    // One that cannot be given does not keep the rest back.
    for (auto& item : gift.items) {
        bool given = false;
        if (!outcome.folder_id.empty()) {
            item.owner_id = gift.recipient;
            item.folder_id = outcome.folder_id;
            try {
                grid::Client client(connect_());
                given = client.create_inventory_item(gift.recipient, item);
                if (!given) outcome.error = "the grid refused an item";
            } catch (const std::exception& error) {
                outcome.error = error.what();
            }
        }
        if (given) outcome.given.push_back(std::move(item));
        else outcome.refused.push_back(item.name);
    }
    return outcome;
}

} // namespace homeworldz::region
