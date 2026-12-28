#pragma once

#include "homeworldz/falcon_runtime.h"
#include "homeworldz/grid_client.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

// The region's side of what it and the grid say to each other about objects'
// names and messages (docs/adr/0041-object-messaging-and-names.md).
namespace homeworldz::region {

// The outcome of a call on the grid, as FalconRuntime::grid_answer takes it.
struct GridAnswer {
    std::int32_t result{};
    std::string key;
};

// Makes one call. Throws, or gives nothing, when there was no usable answer.
std::optional<GridAnswer> call_grid(grid::Transport& transport, std::string_view region_id,
                                    const script::FalconGridCall& call);
// Tells the grid that objects, and the names they hold, are in another region.
// The status it answered with.
int move_object_names(grid::Transport& transport, std::string_view region_id,
                       std::string_view destination_region_id,
                       std::span<const std::string> object_ids);
// Tells the grid every name held here. Gives those it says are not here.
std::optional<std::vector<script::FalconGridName>> sync_object_names(
    grid::Transport& transport, std::string_view region_id,
    const std::vector<script::FalconGridName>& names);

// Makes the calls above from threads that are not the region's, which takes
// what came of them with take(). Everything about names goes from one thread,
// in the order it was given: a name released and registered again must reach
// the grid that way round. Messages and lookups wait for each other's regions,
// so several go at once.
class GridCallQueue {
public:
    using Connect = std::function<std::shared_ptr<grid::Transport>()>;
    struct Outcome {
        // Empty for a sync.
        std::optional<script::FalconGridCall> call;
        GridAnswer answer;
        // A sync: what the grid says is not here, or nothing if it did not say.
        std::optional<std::vector<script::FalconGridName>> lost;
    };

    GridCallQueue(Connect connect, std::string region_id,
                  std::chrono::milliseconds retry_after = std::chrono::seconds(5));
    ~GridCallQueue() { stop(); }
    GridCallQueue(const GridCallQueue&) = delete;
    GridCallQueue& operator=(const GridCallQueue&) = delete;

    void call(script::FalconGridCall call);
    void move(std::string destination_region_id, std::vector<std::string> object_ids);
    void sync(std::vector<script::FalconGridName> names);
    std::vector<Outcome> take();
    void stop();

private:
    struct Move {
        std::string region_id;
        std::vector<std::string> object_ids;
    };
    struct Job {
        std::optional<script::FalconGridCall> call;
        std::optional<Move> move;
        std::vector<script::FalconGridName> names;
        std::chrono::steady_clock::time_point asked;
    };

    void push(std::deque<Job>& queue, Job job);
    void serve(std::deque<Job>& queue);
    // False when it is to be tried again.
    bool run(const Job& job);
    void finish(Outcome outcome);

    Connect connect_;
    std::string region_id_;
    std::chrono::milliseconds retry_after_;
    std::deque<Job> names_;
    std::deque<Job> messages_;
    std::vector<Outcome> outcomes_;
    std::mutex mutex_;
    std::condition_variable ready_;
    bool stopping_{};
    std::vector<std::thread> workers_;
};

// What the grid sends a region: a message for an object, or word that a name
// has gone to an object elsewhere (to_owner and to_name).
struct ObjectDelivery {
    bool lost_name{};
    script::FalconMessage message;
};
std::optional<ObjectDelivery> parse_object_delivery(std::string_view body);
std::string encode_object_delivery_answer(const script::FalconDelivery& delivery);

// Tells the grid's deliveries from anyone else's. Regions share a service
// token, so that alone would let any of them name any sender. The grid signs
// with a digest of this region's own access key, which no other region has.
class ObjectDeliveryGuard {
public:
    ObjectDeliveryGuard(std::string_view access_key, std::chrono::system_clock::time_point started);

    // Whether a delivery is the grid's, is recent, and has not been here
    // before. One accepted is refused from then on.
    bool accept(std::string_view id, std::string_view time, std::string_view signature,
                std::string_view body, std::chrono::system_clock::time_point now);

private:
    std::string key_;
    std::int64_t started_{};
    std::unordered_set<std::string> seen_;
    std::deque<std::pair<std::int64_t, std::string>> order_;
};

} // namespace homeworldz::region
