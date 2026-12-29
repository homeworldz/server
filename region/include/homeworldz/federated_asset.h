#pragma once

#include "homeworldz/grid_client.h"
#include "homeworldz/region_storage.h"

#include <chrono>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace homeworldz::region {

// Takes one finished log line; `problem` sends it to the error stream.
using LogLine = std::function<void(bool problem, const std::string& line)>;

// Reads an asset from this region's store or, failing that, from another region
// or the grid's vault, keeping a verified copy here.
//
// It holds a sqlite connection and a grid connection by reference, so one of
// these belongs to one thread: a second thread opens its own.
class FederatedAssets {
public:
    // `grid` may be null, and then only what this region holds can be read.
    FederatedAssets(storage::RegionStorage& storage, grid::Client* grid,
                    std::string region_public_endpoint, std::string service_token, LogLine log);

    // Throws when the asset cannot be had.
    std::vector<std::byte> read(std::string_view asset_id);

private:
    void note_missing(const std::string& asset_id, std::string_view why);

    storage::RegionStorage& storage_;
    grid::Client* grid_;
    std::string region_public_endpoint_;
    std::string service_token_;
    LogLine log_;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> missing_;
};

}  // namespace homeworldz::region
