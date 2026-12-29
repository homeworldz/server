#pragma once

// Restoring an OpenSim or Halcyon region archive (OAR) into a stopped region.
//
// In two halves. read_oar() turns the whole archive into a Plan and touches
// nothing; restore() then puts the plan into a region's data directory, all of
// it or none. See docs/ARCHIVES.md for what is kept and what is not.

#include "homeworldz/oar_archive.h"
#include "homeworldz/parcel.h"
#include "homeworldz/region_storage.h"
#include "homeworldz/scene.h"
#include "homeworldz/terrain_edit.h"
#include "homeworldz/terrain_layers.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace homeworldz::oar {

struct Options {
    // Who owns everything restored: a user of this grid.
    std::string owner_id;
    // People of the old grid who are known here, archive id to grid id. Used
    // for creators and for parcel access lists.
    std::map<std::string, std::string> people;
    // Creators the grid has given an account under the archive's own id. Any
    // other is unknown.
    std::set<std::string> creators;
    // The region's size in metres. Taken from the archive when not given.
    std::optional<std::pair<int, int>> size;
    // Which region of an archive that holds several: its directory or its id.
    std::string archive_region;
    // Add the objects to what the region holds, and leave its ground, parcels
    // and settings alone.
    bool merge{};
    // Replace what the region holds. Without either, only an empty region is
    // restored into.
    bool replace{};
    bool terrain{true};
    bool parcels{true};
    bool settings{true};
    ArchiveLimits limits;
};

// An asset of the archive under the id it gets here.
struct PlannedAsset {
    std::string original_id;
    std::string id;
    int type{};
    std::string sha256;
    // The archive entry the bytes are read from again when they are stored
    // unchanged. Empty for one that was rewritten, whose bytes are here.
    std::string entry;
    std::vector<std::byte> content;
};

// Somebody the archive says made things in it.
struct Creator {
    std::string name;         // from the archive's list of people, if it has one
    std::string creator_data; // "address;name", for one of another grid
    std::size_t things{};     // prims and items, inside objects too
};

struct Report {
    std::size_t objects{};       // linksets
    std::size_t prims{};
    std::size_t items{};         // in prims' contents
    std::size_t scripts{};
    std::size_t assets{};
    std::size_t parcels{};
    // Whole things left out, each with why.
    std::vector<std::string> skipped;
    // Properties there is no place for, and how many prims or items had them.
    std::map<std::string, std::size_t> dropped;
    // Changes made to fit, and how often.
    std::map<std::string, std::size_t> adjusted;
    // Asset ids something refers to that the archive does not hold.
    std::map<std::string, std::size_t> missing_assets;
    // Everybody named as a creator and not given in Options::people.
    std::map<std::string, Creator> creators;
};

struct Plan {
    int size_x{256};
    int size_y{256};
    std::vector<scene::Entity> entities; // ids from 1, roots before children
    std::vector<PlannedAsset> assets;
    std::vector<parcel::Parcel> parcels;
    std::unique_ptr<terrain::Heightmap> terrain;
    std::optional<terrain::Settings> layers;
    std::optional<storage::RegionStorage::RegionSettings> settings;
    // Where everything came from: the archive's own ids, owners and creators,
    // as JSON. Written beside the region, never read by it.
    std::string provenance;
    Report report;
};

// Throws std::runtime_error, saying why, on an archive that cannot be used.
// One bad object does not make it so: that is left out and reported.
Plan read_oar(const std::filesystem::path& archive, const Options& options);

// The creators the archive names, for the grid's restored-creators to read.
std::string creators_json(const std::filesystem::path& archive, const Report& report);

// Whether a region has this data directory open.
bool region_running(const std::filesystem::path& data_path);
// Objects standing in the region, counting each prim. The region must be stopped.
std::size_t scene_size(const std::filesystem::path& data_path);

// Puts the plan into the data directory and returns the directory the previous
// state was copied to. Throws with the region as it was when anything fails.
std::filesystem::path restore(const std::filesystem::path& data_path,
                              const std::filesystem::path& archive, const Options& options,
                              const Plan& plan);

// Puts back what the last restore() replaced; returns the copy it used.
std::filesystem::path undo(const std::filesystem::path& data_path);

} // namespace homeworldz::oar
