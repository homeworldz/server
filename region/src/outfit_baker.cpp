#include "homeworldz/outfit_baker.h"

#include "homeworldz/api_models.h"
#include "homeworldz/appearance_bake.h"
#include "homeworldz/viewer_protocol.h"
#include "homeworldz/visual_params.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <exception>
#include <fstream>
#include <mutex>
#include <span>
#include <thread>

namespace homeworldz::region {

OutfitBaker::OutfitBaker(storage::RegionStorage& storage, grid::Client* grid,
                         std::string region_public_endpoint, std::string service_token,
                         std::filesystem::path mask_directory, std::uint8_t appearance_version,
                         LogLine log)
    : storage_(storage), grid_(grid), region_public_endpoint_(std::move(region_public_endpoint)),
      mask_directory_(std::move(mask_directory)), appearance_version_(appearance_version),
      log_(std::move(log)),
      assets_(storage, grid, region_public_endpoint_, std::move(service_token), log_) {}

std::optional<WornAppearance> OutfitBaker::bake(std::string_view user_id) {
    std::optional<std::uint32_t> cof_version;
    const auto* found = worn_outfit(user_id, cof_version);
    if (!found) return std::nullopt;
    auto result = *found;
    result.cof_version = cof_version;
    return result;
}

std::optional<WornAppearance> OutfitBaker::bake_wearables(
    const std::vector<std::string>& wearable_asset_ids) {
    const auto* found = outfit(wearable_asset_ids, "named");
    if (!found) found = default_outfit();
    if (!found) return std::nullopt;
    auto result = *found;
    // No outfit folder is behind it, and the look never changes.
    result.cof_version = 1;
    return result;
}

// A bake belongs to an outfit, not to a wearer: two avatars in the same
// clothes composite to identical images, and the default outfit is just the
// outfit most of them are in. Keyed by the worn asset ids, sorted so the
// same outfit read in a different order is still the same outfit.
//
// A bake that failed is remembered as failed. It is the price of not
// re-fetching every wearable and texture of a broken outfit on each
// arrival; the cost is that a bake lost to an unreachable grid stays lost
// until this region restarts. Both halves of that are deliberate.
const WornAppearance* OutfitBaker::outfit(const std::vector<std::string>& wearable_asset_ids,
                                          std::string_view what) {
    // Unbaked bake slots fall back to this face. It must be IMG_DEFAULT_AVATAR
    // — the viewer's "no bake here, never rendered" sentinel — so slots we do
    // not produce (e.g. the skirt when no skirt is worn) render nothing and do
    // not block the avatar from being treated as fully baked. (IMG_WHITE draws
    // a solid mesh; IMG_INVISIBLE is treated as an unfinished bake -> cloud.)
    static const auto default_face =
        viewer::parse_uuid("c228d1cf-4b5d-4ba8-84f4-899a0796aa97").value();
    auto sorted = wearable_asset_ids;
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
    std::string key;
    for (const auto& id : sorted) key += id + ',';
    if (const auto found = baked_.find(key); found != baked_.end())
        return found->second ? &*found->second : nullptr;
    const auto started = std::chrono::steady_clock::now();
    std::vector<viewer::Uuid> wearable_ids;
    // The order given is kept: it is the order the wearer's outfit lists,
    // and compositing reads it.
    for (const auto& id : wearable_asset_ids)
        if (const auto parsed = viewer::parse_uuid(id)) wearable_ids.push_back(*parsed);
    const auto fetch_asset =
        [this](const viewer::Uuid& id) -> std::optional<std::vector<std::byte>> {
        try {
            auto bytes = assets_.read(viewer::format_uuid(id));
            if (bytes.empty()) return std::nullopt;
            return bytes;
        } catch (const std::exception&) {
            return std::nullopt;
        }
    };
    // Called from several threads at once, one for each slot being encoded.
    const auto fetch_mask =
        [this](std::string_view name) -> std::optional<std::vector<std::uint8_t>> {
        std::ifstream input(mask_directory_ / (std::string(name) + ".tga"),
                            std::ios::binary | std::ios::ate);
        if (!input) return std::nullopt;
        const auto length = static_cast<std::streamsize>(input.tellg());
        if (length <= 0) return std::nullopt;
        input.seekg(0);
        std::vector<std::uint8_t> out(static_cast<std::size_t>(length));
        input.read(reinterpret_cast<char*>(out.data()), length);
        if (!input) return std::nullopt;
        return out;
    };
    const auto bake = viewer::bake_worn_outfit(wearable_ids, default_face, fetch_asset, fetch_mask);
    if (!bake) {
        baked_.emplace(key, std::nullopt);
        log_(true, "{\"level\":\"warning\",\"message\":\"server outfit bake failed\",\"outfit\":" +
                       api::json_string(what) + ",\"wearables\":" +
                       std::to_string(wearable_ids.size()) + "}");
        return nullptr;
    }
    const std::string system_creator = "00000000-0000-0000-0000-000000000000";
    for (const auto& asset : bake->assets) {
        try {
            const auto content = std::span<const std::byte>(asset.j2c.data(), asset.j2c.size());
            const auto record =
                storage_.store_asset(viewer::format_uuid(asset.id), system_creator, content);
            // Registered as a bake and written through to the vault: a
            // bake belongs to the avatar, not to the region that happened
            // to make it, and the grid's appearance service (ADR 0029)
            // serves bakes from the vault alone. A write-through that
            // fails is logged here because to a viewer it is one grey slot
            // and nothing else.
            if (grid_ && (!grid_->register_asset(record.viewer_id, record.creator_id,
                                                 record.sha256, record.size,
                                                 region_public_endpoint_, true, true) ||
                          !grid_->store_vault_asset(record.viewer_id, content)))
                log_(true, "{\"level\":\"warning\",\"message\":\"baked texture not vaulted\","
                           "\"assetId\":" + api::json_string(record.viewer_id) + "}");
        } catch (const std::exception& error) {
            log_(true, "{\"level\":\"warning\",\"message\":\"store baked texture failed\",\"error\":" +
                           api::json_string(error.what()) + "}");
        }
    }
    WornAppearance result;
    // The version follows the region's claim. Version 1 without the claim
    // was a grey statue (Spicy watching Jim, 2026-08-22): a viewer told v1
    // fetched from an appearance service it was never given, failed all
    // five slots, latched the avatar as server-baked and discarded every
    // later legacy message as stale. Unclaimed, a watcher fetches the
    // baked ids as ordinary textures. The byte and visual param 11000 must
    // move together; the encoder writes both from appearance_version.
    result.visual_params = viewer::build_visual_params(bake->worn, appearance_version_);
    result.texture_entry = bake->texture_entry;
    result.slots = bake->assets.size();
    // A mask the bake could not fetch means a body region the wearer asked
    // to hide is still showing. The bake otherwise succeeds, so without
    // this the only evidence is the avatar looking wrong to everyone but
    // its owner.
    for (const auto& mask : bake->unfetchable_masks)
        log_(false, "{\"level\":\"warning\",\"message\":\"alpha mask could not be fetched, "
                    "body region left showing\",\"textureId\":" +
                        api::json_string(viewer::format_uuid(mask)) + "}");
    // How much of each slot the bake left transparent, so an alpha layer
    // that masked nothing is visible here rather than only on the avatar.
    std::string hidden;
    for (const auto& asset : bake->assets) {
        if (!hidden.empty()) hidden += ',';
        hidden += '"' + std::to_string(asset.texture_index) + "\":" +
                  std::to_string(asset.hidden_fraction);
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started);
    log_(false, "{\"level\":\"info\",\"message\":\"server outfit bake ready\",\"outfit\":" +
                    api::json_string(what) + ",\"slots\":" + std::to_string(result.slots) +
                    ",\"visualParams\":" + std::to_string(result.visual_params.size()) +
                    ",\"unfetchableMasks\":" + std::to_string(bake->unfetchable_masks.size()) +
                    ",\"milliseconds\":" + std::to_string(elapsed.count()) +
                    ",\"hiddenBySlot\":{" + hidden + "}}");
    return &*baked_.insert_or_assign(key, std::move(result)).first->second;
}

const WornAppearance* OutfitBaker::default_outfit() {
    return outfit({"66c41e39-38f9-f75a-024e-585989bfab73",   // Default Shape
                   "00000000-0000-1111-9999-000000000202",   // Default Skin
                   "d342e6c0-b9d2-11dc-95ff-0800200c9a66",   // Default Hair
                   "4bb6fa4d-1cd2-498a-a84c-95c1a0e745a7",   // Default Eyes
                   "00000000-38f9-1111-024e-222222111110",   // Default Shirt
                   "00000000-38f9-1111-024e-222222111120"},  // Default Pants
                  "default");
}

// What the wearer actually has on, from the Current Outfit folder. This is
// the only path by which anything a wearer chose — an Alpha wearable over a
// mesh body, most of all — reaches a server-side bake: the default outfit
// is fixed and contains none of it.
//
// Clothing (asset type 5) and body parts (13) only. The COF also holds
// links to worn objects, and a bake has nothing to do with an attachment.
//
// Falls back to the default outfit, and says which of the two reasons it
// is: a grid that would not answer is not a wearer who owns nothing, and
// reading the first as the second is how an outfit silently disappears.
const WornAppearance* OutfitBaker::worn_outfit(std::string_view user_id,
                                               std::optional<std::uint32_t>& cof_version) {
    if (!grid_) return default_outfit();
    const auto current_outfit = grid_->system_inventory_folder(user_id, 46);
    if (!current_outfit) {
        log_(true, "{\"level\":\"warning\",\"message\":\"current outfit folder could not be "
                   "read, wearing the default outfit\",\"userId\":" +
                       api::json_string(user_id) + "}");
        return default_outfit();
    }
    cof_version = current_outfit->version;
    const auto contents = grid_->list_inventory_folder_items(user_id, current_outfit->id);
    if (!contents) {
        log_(true, "{\"level\":\"warning\",\"message\":\"current outfit could not be listed, "
                   "wearing the default outfit\",\"userId\":" +
                       api::json_string(user_id) + "}");
        return default_outfit();
    }
    std::vector<std::string> wearable_asset_ids;
    std::size_t broken = 0;
    for (const auto& entry : *contents) {
        if (entry.asset_type != 5 && entry.asset_type != 13) {
            // A link the grid could not resolve arrives with no asset and
            // no type. Counted, because a wearer missing a garment is owed
            // a reason that names the item.
            if (entry.asset_id.empty()) {
                ++broken;
                log_(true, "{\"level\":\"warning\",\"message\":\"worn item could not be "
                           "resolved and is not baked\",\"userId\":" +
                               api::json_string(user_id) + ",\"itemId\":" +
                               api::json_string(entry.item_id) + ",\"name\":" +
                               api::json_string(entry.name) + "}");
            }
            continue;
        }
        wearable_asset_ids.push_back(entry.asset_id);
    }
    if (wearable_asset_ids.empty()) {
        // An outfit of nothing wearable is not a bake. The grid links the
        // default wearables into a new account's COF, so this is an empty
        // folder or an outfit of attachments alone.
        log_(false, "{\"level\":\"info\",\"message\":\"no wearables in the current outfit, "
                    "wearing the default outfit\",\"userId\":" +
                        api::json_string(user_id) + ",\"entries\":" +
                        std::to_string(contents->size()) + ",\"unresolved\":" +
                        std::to_string(broken) + "}");
        return default_outfit();
    }
    if (const auto* baked = outfit(wearable_asset_ids, "worn")) return baked;
    return default_outfit();
}

struct OutfitBakeQueue::State {
    struct Job {
        std::uint64_t id{};
        std::string user_id;
        std::vector<std::string> wearables;
    };

    std::function<Bake(LogLine)> open;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Job> queue;
    std::vector<Result> completed;
    std::uint64_t next_id{1};
    bool stopping{};
    std::thread worker;

    void run() {
        // Used by this thread alone, and handed over with each result.
        std::vector<std::pair<bool, std::string>> log;
        const LogLine note = [&log](bool problem, const std::string& line) {
            log.emplace_back(problem, line);
        };
        Bake bake;
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [this] { return stopping || !queue.empty(); });
                if (stopping) return;
                job = std::move(queue.front());
                queue.pop_front();
            }
            Result result;
            result.id = job.id;
            try {
                if (!bake) bake = open(note);
                result.appearance = bake(job.user_id, job.wearables);
            } catch (const std::exception& error) {
                note(true, "{\"level\":\"error\",\"message\":\"outfit bake failed\",\"userId\":" +
                               api::json_string(job.user_id) + ",\"error\":" +
                               api::json_string(error.what()) + "}");
            }
            result.log = std::exchange(log, {});
            std::lock_guard lock(mutex);
            completed.push_back(std::move(result));
        }
    }
};

OutfitBakeQueue::OutfitBakeQueue(std::function<Bake(LogLine)> open)
    : state_(std::make_unique<State>()) {
    state_->open = std::move(open);
    state_->worker = std::thread([state = state_.get()] { state->run(); });
}

OutfitBakeQueue::~OutfitBakeQueue() {
    {
        std::lock_guard lock(state_->mutex);
        state_->stopping = true;
    }
    state_->wake.notify_all();
    state_->worker.join();
}

std::uint64_t OutfitBakeQueue::submit(std::string user_id,
                                      std::vector<std::string> wearables) {
    std::uint64_t id = 0;
    {
        std::lock_guard lock(state_->mutex);
        id = state_->next_id++;
        state_->queue.push_back({id, std::move(user_id), std::move(wearables)});
    }
    state_->wake.notify_one();
    return id;
}

std::vector<OutfitBakeQueue::Result> OutfitBakeQueue::take_completed() {
    std::lock_guard lock(state_->mutex);
    return std::exchange(state_->completed, {});
}

}  // namespace homeworldz::region
