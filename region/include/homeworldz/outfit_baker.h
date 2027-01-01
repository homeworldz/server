#pragma once

#include "homeworldz/federated_asset.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace homeworldz::region {

// What a wearer looks like, ready to be sent.
struct WornAppearance {
    std::vector<std::byte> texture_entry;
    std::vector<std::uint8_t> visual_params;
    std::size_t slots{};
    // The Current Outfit folder's version as it was read for this bake; none
    // when the folder could not be read.
    std::optional<std::uint32_t> cof_version;
};

// Bakes what a wearer has on (ADR 0029) and stores the result. Every step can
// wait on the grid or on the image coder, so it is not for the region's loop.
class OutfitBaker {
public:
    // `appearance_version` is 1 where the region claims server-side baking.
    OutfitBaker(storage::RegionStorage& storage, grid::Client* grid,
                std::string region_public_endpoint, std::string service_token,
                std::filesystem::path mask_directory, std::uint8_t appearance_version,
                LogLine log);

    // None when neither the wearer's outfit nor the default one can be baked.
    std::optional<WornAppearance> bake(std::string_view user_id);
    // The same for wearables named outright, as a bot's are.
    std::optional<WornAppearance> bake_wearables(const std::vector<std::string>& wearable_asset_ids);

private:
    const WornAppearance* outfit(const std::vector<std::string>& wearable_asset_ids,
                                 std::string_view what);
    const WornAppearance* default_outfit();
    const WornAppearance* worn_outfit(std::string_view user_id,
                                      std::optional<std::uint32_t>& cof_version);

    storage::RegionStorage& storage_;
    grid::Client* grid_;
    std::string region_public_endpoint_;
    std::filesystem::path mask_directory_;
    std::uint8_t appearance_version_;
    LogLine log_;
    FederatedAssets assets_;
    std::map<std::string, std::optional<WornAppearance>> baked_;
};

// Bakes outfits on a thread of its own, one at a time and in the order asked,
// so that a region goes on simulating while someone arrives in clothes it has
// not seen.
class OutfitBakeQueue {
public:
    // `wearables` is empty for what the user has on.
    using Bake = std::function<std::optional<WornAppearance>(
        const std::string& user_id, const std::vector<std::string>& wearables)>;

    struct Result {
        std::uint64_t id{};
        std::optional<WornAppearance> appearance;
        // Written by the loop, so a line cannot land in the middle of one of its.
        std::vector<std::pair<bool, std::string>> log;
    };

    // `open` runs on the queue's own thread, and what it returns owns the
    // connections the bakes use. One that throws is tried again for the next bake.
    explicit OutfitBakeQueue(std::function<Bake(LogLine)> open);
    // Waits for the bake in hand and forgets the rest.
    ~OutfitBakeQueue();
    OutfitBakeQueue(const OutfitBakeQueue&) = delete;
    OutfitBakeQueue& operator=(const OutfitBakeQueue&) = delete;

    std::uint64_t submit(std::string user_id, std::vector<std::string> wearables = {});
    // Every submitted bake comes back here once, in order, failed ones too.
    std::vector<Result> take_completed();

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace homeworldz::region
