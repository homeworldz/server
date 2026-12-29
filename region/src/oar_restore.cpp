// Putting a converted archive into a stopped region, and taking it out again.
//
// The new state is built in full in a staging copy beside the old, read back,
// and only then exchanged. The region's database stays locked throughout, so a
// region started meanwhile stops with "database is locked" rather than loading
// something half replaced.

#include "homeworldz/oar_restore.h"

#include "homeworldz/sha256.h"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iterator>
#include <span>
#include <stdexcept>
#include <unordered_map>

namespace homeworldz::oar {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view unfinished_name = "oar-unfinished";
constexpr std::string_view stage_name = "oar-stage";
constexpr std::string_view backup_prefix = "oar-backup-";
constexpr std::string_view unknown_creator = "00000000-0000-0000-0000-000000000000";

// The files that hold a region's state beside its database and its assets.
const std::array<fs::path, 4> state_files{
    fs::path("scene") / "snapshot.json", "terrain.f32", "revert.f32", "terrain.rev"};

[[noreturn]] void fail(const std::string& reason) { throw std::runtime_error(reason); }

// UTF-8, which is what SQLite takes a path in; string() is the ANSI code page
// on Windows.
std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

// The region's database, held so that nothing else can open it. A region keeps
// a shared lock on its own for as long as it runs, which is what makes this
// fail then.
class LockedDatabase {
public:
    explicit LockedDatabase(const fs::path& path) {
        if (sqlite3_open_v2(utf8(path).c_str(), &database_, SQLITE_OPEN_READWRITE, nullptr) != SQLITE_OK) {
            const std::string error = database_ ? sqlite3_errmsg(database_) : "out of memory";
            sqlite3_close(database_);
            fail("cannot open " + path.string() + ": " + error);
        }
        // In WAL mode the exclusive lock is taken by the first read after this;
        // in any other, by the transaction.
        const auto result = sqlite3_exec(database_,
            "PRAGMA locking_mode=EXCLUSIVE; SELECT count(*) FROM sqlite_master; BEGIN EXCLUSIVE; COMMIT",
            nullptr, nullptr, nullptr);
        if (result == SQLITE_OK) return;
        const std::string error = sqlite3_errmsg(database_);
        sqlite3_close(database_);
        database_ = nullptr;
        if (result == SQLITE_BUSY || result == SQLITE_LOCKED) throw Busy{};
        fail("cannot lock " + path.string() + ": " + error);
    }
    ~LockedDatabase() { sqlite3_close(database_); }
    LockedDatabase(const LockedDatabase&) = delete;
    LockedDatabase& operator=(const LockedDatabase&) = delete;

    struct Busy : std::runtime_error {
        Busy() : std::runtime_error("the region is running; stop it first") {}
    };

    void execute(const std::string& sql) {
        if (sqlite3_exec(database_, sql.c_str(), nullptr, nullptr, nullptr) != SQLITE_OK)
            fail(std::string("region database: ") + sqlite3_errmsg(database_));
    }

    void attach(const fs::path& path) {
        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(database_, "ATTACH ? AS other", -1, &statement, nullptr) != SQLITE_OK)
            fail(std::string("region database: ") + sqlite3_errmsg(database_));
        sqlite3_bind_text(statement, 1, utf8(path).c_str(), -1, SQLITE_TRANSIENT);
        const auto result = sqlite3_step(statement);
        sqlite3_finalize(statement);
        if (result != SQLITE_DONE) fail(std::string("region database: ") + sqlite3_errmsg(database_));
    }

    void remove_asset(const std::string& id) {
        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(database_, "DELETE FROM asset_mappings WHERE viewer_id = ?", -1,
                               &statement, nullptr) != SQLITE_OK)
            fail(std::string("region database: ") + sqlite3_errmsg(database_));
        sqlite3_bind_text(statement, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        const auto result = sqlite3_step(statement);
        sqlite3_finalize(statement);
        if (result != SQLITE_DONE) fail(std::string("region database: ") + sqlite3_errmsg(database_));
    }

    void copy_to(const fs::path& path) {
        sqlite3* target = nullptr;
        if (sqlite3_open(utf8(path).c_str(), &target) != SQLITE_OK) {
            sqlite3_close(target);
            fail("cannot create " + path.string());
        }
        auto* copy = sqlite3_backup_init(target, "main", database_, "main");
        const bool complete = copy && sqlite3_backup_step(copy, -1) == SQLITE_DONE;
        const bool finished = copy && sqlite3_backup_finish(copy) == SQLITE_OK;
        const bool closed = sqlite3_close(target) == SQLITE_OK;
        if (!complete || !finished || !closed) fail("cannot copy the region database to " + path.string());
    }

private:
    sqlite3* database_{};
};

// Takes the scene and everything set for it from the attached database.
void take_state(LockedDatabase& database) {
    for (const std::string table : {"parcel_access", "parcels", "region_settings", "terrain_settings",
                                    "script_states", "scene_metadata"})
        database.execute("DELETE FROM main." + table + "; INSERT INTO main." + table +
                         " SELECT * FROM other." + table);
}

void copy_state_files(const fs::path& from, const fs::path& to) {
    for (const auto& file : state_files)
        if (fs::exists(from / file)) {
            fs::create_directories((to / file).parent_path());
            fs::copy_file(from / file, to / file, fs::copy_options::overwrite_existing);
        }
}

// Each file whole or not at all: copied beside its place, then renamed over it.
void replace_state_files(const fs::path& from, const fs::path& to) {
    for (const auto& file : state_files) {
        if (!fs::exists(from / file)) {
            fs::remove(to / file);
            continue;
        }
        fs::create_directories((to / file).parent_path());
        auto temporary = to / file;
        temporary += ".oar-tmp";
        fs::copy_file(from / file, temporary, fs::copy_options::overwrite_existing);
        fs::rename(temporary, to / file);
    }
}

void write_text(const fs::path& path, std::string_view text) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.flush();
    if (!output) fail("cannot write " + path.string());
}

std::string read_text(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

fs::path new_backup_directory(const fs::path& data_path) {
    const auto now = std::time(nullptr);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    std::array<char, 32> stamp{};
    std::strftime(stamp.data(), stamp.size(), "%Y%m%d-%H%M%S", &utc);
    const auto name = std::string(backup_prefix) + stamp.data();
    auto path = data_path / name;
    for (int again = 2; fs::exists(path); ++again)
        path = data_path / (name + '-' + (again < 10 ? "0" : "") + std::to_string(again));
    return path;
}

void refuse_unfinished(const fs::path& data_path) {
    if (fs::exists(data_path / unfinished_name))
        fail("an earlier restore was interrupted while it was being put in place; run --undo first");
}

// Builds the region's new state in `stage`, a copy of the old.
void build(storage::RegionStorage& stage, const fs::path& stage_path, const fs::path& archive,
           const Options& options, const Plan& plan) {
    scene::Scene old;
    stage.load_snapshot(old);
    const auto prims = std::count_if(old.entities().begin(), old.entities().end(),
                                     [](const auto& entry) { return !entry.second.object_id.empty(); });
    if (prims != 0 && !options.merge && !options.replace)
        fail("the region already holds " + std::to_string(prims) +
             " prims; use --replace to put the archive in their place or --merge to add to them");
    if (!options.size && fs::exists(stage_path / "terrain.f32") &&
        fs::file_size(stage_path / "terrain.f32") !=
            static_cast<std::uintmax_t>(plan.size_x) * static_cast<std::uintmax_t>(plan.size_y) * 4)
        fail("the region's ground is not " + std::to_string(plan.size_x) + 'x' +
             std::to_string(plan.size_y) + " m, the archive's size; give the region's size with --size");

    std::unordered_map<std::string, const PlannedAsset*> unread;
    const std::string creator(unknown_creator);
    // The ids are made from the content, so one already here is the same asset.
    const auto store = [&](const PlannedAsset& asset, std::span<const std::byte> content) {
        if (const auto held = stage.find_asset(asset.id); held && held->sha256 == asset.sha256) return;
        stage.store_asset(asset.id, creator, content);
    };
    for (const auto& asset : plan.assets) {
        if (asset.entry.empty()) store(asset, asset.content);
        else unread.emplace(asset.entry, &asset);
    }
    if (!unread.empty())
        read_archive(archive, options.limits, [&](ArchiveEntry& entry) {
            const auto found = unread.find(entry.name);
            if (found == unread.end()) return;
            if (crypto::sha256_hex(entry.data) != found->second->sha256)
                fail("the archive changed while it was being read");
            store(*found->second, entry.data);
            unread.erase(found);
        });
    if (!unread.empty()) fail("the archive changed while it was being read");

    std::vector<scene::Entity> entities;
    scene::EntityId last = 0;
    // What has no object id is somebody's avatar, kept for where they last
    // stood. An archive has nothing to say about those.
    for (const auto& [id, entity] : old.entities())
        if (options.merge || entity.object_id.empty()) {
            entities.push_back(entity);
            last = (std::max)(last, id);
        }
    for (auto entity : plan.entities) {
        entity.id += last;
        if (entity.parent_id != 0) entity.parent_id += last;
        entities.push_back(std::move(entity));
    }
    const auto expected = entities.size();
    scene::Scene scene;
    scene.restore(old.revision() + 1, std::move(entities));
    stage.save_snapshot(scene);
    if (!options.merge) {
        stage.save_script_states({});
        if (!plan.parcels.empty()) stage.save_parcels(plan.parcels);
        if (plan.layers) stage.save_terrain_settings(plan.layers->assets, plan.layers->start, plan.layers->range);
        if (plan.settings) stage.save_region_settings(*plan.settings);
        if (plan.terrain) {
            // The baseline too, so that the edit limits and the revert brush
            // work from the restored ground and not from what stood here before.
            if (!terrain::save_state(stage_path / "terrain.f32", *plan.terrain) ||
                !terrain::save_state(stage_path / "revert.f32", *plan.terrain) ||
                !terrain::load_state(stage_path / "terrain.f32", plan.terrain->width(), plan.terrain->height()))
                fail("the restored ground could not be written");
            std::uint64_t revision = 0;
            std::ifstream(stage_path / "terrain.rev") >> revision;
            write_text(stage_path / "terrain.rev", std::to_string(revision + 1) + '\n');
        }
    }
    // Read back as the region will read it at its next start.
    scene::Scene check;
    if (!stage.load_snapshot(check) || check.size() != expected)
        fail("the restored scene did not read back whole");
    static_cast<void>(stage.load_parcels());
}

void put_back(LockedDatabase& database, const fs::path& data_path, const fs::path& backup) {
    database.attach(backup / "region.db");
    database.execute("BEGIN IMMEDIATE");
    take_state(database);
    std::ifstream added(backup / "added-assets.txt");
    for (std::string id; std::getline(added, id);) database.remove_asset(id);
    replace_state_files(backup, data_path);
    database.execute("COMMIT");
    database.execute("DETACH other");
}

} // namespace

bool region_running(const fs::path& data_path) {
    if (!fs::exists(data_path / "region.db")) return false;
    try {
        LockedDatabase database(data_path / "region.db");
        return false;
    } catch (const LockedDatabase::Busy&) {
        return true;
    }
}

std::size_t scene_size(const fs::path& data_path) {
    if (!fs::exists(data_path / "region.db")) return 0;
    const storage::RegionStorage region(data_path);
    scene::Scene scene;
    region.load_snapshot(scene);
    return static_cast<std::size_t>(
        std::count_if(scene.entities().begin(), scene.entities().end(),
                      [](const auto& entry) { return !entry.second.object_id.empty(); }));
}

fs::path restore(const fs::path& data_path, const fs::path& archive, const Options& options,
                 const Plan& plan) {
    if (options.merge && options.replace) fail("choose one of --merge and --replace");
    // A region that has never started has no database yet.
    if (!fs::exists(data_path / "region.db")) storage::RegionStorage created(data_path);
    LockedDatabase database(data_path / "region.db");
    refuse_unfinished(data_path);

    const auto stage = data_path / stage_name;
    fs::remove_all(stage); // what an interrupted run left
    struct Cleaner {
        fs::path path;
        ~Cleaner() {
            std::error_code ignored;
            fs::remove_all(path, ignored);
        }
    } cleaner{stage};
    fs::create_directories(stage);
    database.copy_to(stage / "region.db");
    copy_state_files(data_path, stage);
    std::string added;
    {
        storage::RegionStorage staged(stage);
        for (const auto& asset : plan.assets)
            if (!staged.find_asset(asset.id)) added += asset.id + '\n';
        build(staged, stage, archive, options, plan);
    }

    const auto backup = new_backup_directory(data_path);
    fs::create_directories(backup);
    database.copy_to(backup / "region.db");
    copy_state_files(data_path, backup);
    write_text(backup / "added-assets.txt", added);
    write_text(backup / "provenance.json", plan.provenance);

    try {
        // Assets are named by their content, so adding them changes nothing that is
        // here already, and one left behind by a failure is only unused.
        for (const auto& entry : fs::recursive_directory_iterator(stage / "assets")) {
            if (!entry.is_regular_file()) continue;
            const auto target = data_path / "assets" / fs::relative(entry.path(), stage / "assets");
            if (fs::exists(target)) continue;
            fs::create_directories(target.parent_path());
            fs::rename(entry.path(), target);
        }

        write_text(data_path / unfinished_name, utf8(backup.filename()));
        database.attach(stage / "region.db");
        database.execute("BEGIN IMMEDIATE");
        take_state(database);
        database.execute("INSERT OR IGNORE INTO main.asset_mappings SELECT * FROM other.asset_mappings");
        replace_state_files(stage, data_path);
        database.execute("COMMIT");
    } catch (...) {
        // Nothing is committed, so only the files need putting back. If that
        // fails too the copy and the marker stay, and --undo finishes the job.
        for (const auto* undoing : {"ROLLBACK", "DETACH other"})
            try {
                database.execute(undoing);
            } catch (const std::exception&) { // there was none to undo
            }
        replace_state_files(backup, data_path);
        fs::remove(data_path / unfinished_name);
        fs::remove_all(backup);
        throw;
    }
    fs::remove(data_path / unfinished_name);
    database.execute("DETACH other");
    return backup;
}

fs::path undo(const fs::path& data_path) {
    if (!fs::exists(data_path / "region.db")) fail("there is no region in " + data_path.string());
    LockedDatabase database(data_path / "region.db");
    fs::path backup;
    if (fs::exists(data_path / unfinished_name)) {
        backup = data_path / fs::path(read_text(data_path / unfinished_name)).filename();
    } else {
        for (const auto& entry : fs::directory_iterator(data_path))
            if (entry.is_directory() && entry.path().filename().string().starts_with(backup_prefix) &&
                (backup.empty() || entry.path().filename() > backup.filename()))
                backup = entry.path();
    }
    if (backup.empty() || !fs::exists(backup / "region.db")) fail("there is no restore to undo");
    write_text(data_path / unfinished_name, utf8(backup.filename()));
    put_back(database, data_path, backup);
    // Renamed, so that undoing again goes to the one before.
    const auto used = data_path / ("oar-undone-" + backup.filename().string().substr(backup_prefix.size()));
    fs::rename(backup, used);
    fs::remove(data_path / unfinished_name);
    return used;
}

} // namespace homeworldz::oar
