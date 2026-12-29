// homeworldz-oar: restores a region archive into a stopped region's data
// directory. docs/ARCHIVES.md is the guide.

#include "homeworldz/oar_restore.h"
#include "homeworldz/viewer_protocol.h"

#include <algorithm>
#include <charconv>
#include <exception>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

constexpr std::string_view usage =
    "Restores an OpenSim or Halcyon region archive (OAR) into a stopped region.\n"
    "\n"
    "  homeworldz-oar --data <directory> --owner <user-uuid> [options] <archive.oar>\n"
    "  homeworldz-oar --data <directory> --undo\n"
    "  homeworldz-oar --owner <user-uuid> --list-creators <file> <archive.oar>\n"
    "\n"
    "  --data <directory>    the region's data directory (region.data_path)\n"
    "  --owner <uuid>        the user of this grid who will own everything restored\n"
    "  --dry-run             say what would be restored and left out; write nothing\n"
    "  --replace             put the archive in place of the objects now there\n"
    "  --merge               add its objects; leave ground, parcels and settings alone\n"
    "  --size <X>x<Y>        the region's size in metres, if not the archive's\n"
    "  --region <name>       which region of an archive that holds several\n"
    "  --person <old>=<new>  somebody of the old grid who has an account here;\n"
    "                        may be repeated\n"
    "  --list-creators <file> write who made things in it, for restored-creators to\n"
    "                        read; restore nothing\n"
    "  --creators <file>     the creators the grid has admitted, as restored-creators\n"
    "                        wrote them; without it they are recorded as unknown\n"
    "  --no-terrain          leave the ground as it is\n"
    "  --no-parcels          leave the parcels as they are\n"
    "  --no-settings         leave the region settings as they are\n"
    "  --all                 list everything left out, not the first of each\n"
    "  --undo                put back what the last restore replaced\n";

std::string user_id(std::string_view text) {
    const auto id = homeworldz::viewer::parse_uuid(text);
    if (!id) throw std::invalid_argument('"' + std::string(text) + "\" is not a UUID");
    return homeworldz::viewer::format_uuid(*id);
}

std::set<std::string> admitted(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot read " + path.string());
    std::set<std::string> ids;
    for (std::string line; std::getline(input, line);)
        if (!line.empty() && line != "\r") ids.insert(user_id(std::string_view(line).substr(0, 36)));
    return ids;
}

int edge(std::string_view text) {
    int value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size())
        throw std::invalid_argument("--size takes two numbers, such as 512x256");
    return value;
}

void print(const homeworldz::oar::Plan& plan, const homeworldz::oar::Options& options, bool all) {
    const auto& report = plan.report;
    std::cout << "Region:      " << plan.size_x << 'x' << plan.size_y << " m\n"
              << "Objects:     " << report.objects << " (" << report.prims << " prims)\n"
              << "In contents: " << report.items << " items, " << report.scripts << " of them scripts\n"
              << "Assets:      " << report.assets << '\n';
    if (options.merge)
        std::cout << "Ground, parcels and settings: left alone\n";
    else
        std::cout << "Parcels:     " << report.parcels << '\n'
                  << "Ground:      " << (plan.terrain ? "restored" : "left alone") << '\n'
                  << "Settings:    " << (plan.settings || plan.layers ? "restored" : "left alone") << '\n';
    const auto counted = [](std::string_view title, const std::map<std::string, std::size_t>& things) {
        if (things.empty()) return;
        std::cout << '\n' << title << '\n';
        for (const auto& [what, count] : things) std::cout << "  " << count << "  " << what << '\n';
    };
    counted("Not kept, for want of a place to keep it (how many had it):", report.dropped);
    counted("Changed to fit:", report.adjusted);
    const auto unknown = std::count_if(report.creators.begin(), report.creators.end(), [&](const auto& entry) {
        return !options.creators.contains(entry.first);
    });
    if (unknown != 0)
        std::cout << "\nCreators who will be recorded as unknown: " << unknown
                  << "\n(--list-creators is the first step to naming them)\n";
    constexpr std::size_t shown = 20;
    if (!report.skipped.empty()) {
        std::cout << "\nLeft out: " << report.skipped.size() << '\n';
        for (std::size_t index = 0; index < report.skipped.size() && (all || index < shown); ++index)
            std::cout << "  " << report.skipped[index] << '\n';
        if (!all && report.skipped.size() > shown) std::cout << "  ... and more; --all lists them\n";
    }
    if (!report.missing_assets.empty()) {
        std::cout << "\nAssets referred to that the archive does not hold: "
                  << report.missing_assets.size()
                  << "\n(some may be ones every viewer or grid has)\n";
        if (all)
            for (const auto& [id, count] : report.missing_assets)
                std::cout << "  " << id << "  " << count << '\n';
    }
    std::cout << std::endl;
}

} // namespace

int main(int argc, char** argv) {
    namespace oar = homeworldz::oar;
    try {
        oar::Options options;
        std::optional<std::filesystem::path> data, archive, creators_to;
        bool dry_run = false, all = false, undo = false;
        for (int index = 1; index < argc; ++index) {
            const std::string_view argument = argv[index];
            const auto value = [&]() -> std::string_view {
                if (index + 1 >= argc) throw std::invalid_argument(std::string(argument) + " needs a value");
                return argv[++index];
            };
            if (argument == "--help" || argument == "-h") {
                std::cout << usage;
                return 0;
            }
            if (argument == "--data") data = std::filesystem::path(value());
            else if (argument == "--owner") options.owner_id = user_id(value());
            else if (argument == "--region") options.archive_region = value();
            else if (argument == "--dry-run") dry_run = true;
            else if (argument == "--replace") options.replace = true;
            else if (argument == "--merge") options.merge = true;
            else if (argument == "--no-terrain") options.terrain = false;
            else if (argument == "--no-parcels") options.parcels = false;
            else if (argument == "--no-settings") options.settings = false;
            else if (argument == "--all") all = true;
            else if (argument == "--undo") undo = true;
            else if (argument == "--size") {
                const auto text = value();
                const auto by = text.find('x');
                if (by == std::string_view::npos)
                    throw std::invalid_argument("--size takes two numbers, such as 512x256");
                options.size = {edge(text.substr(0, by)), edge(text.substr(by + 1))};
            } else if (argument == "--person") {
                const auto text = value();
                const auto equals = text.find('=');
                if (equals == std::string_view::npos)
                    throw std::invalid_argument("--person takes <old-uuid>=<new-uuid>");
                options.people[user_id(text.substr(0, equals))] = user_id(text.substr(equals + 1));
            } else if (argument == "--creators") {
                options.creators = admitted(value());
            } else if (argument == "--list-creators") {
                creators_to = std::filesystem::path(value());
            } else if (argument.starts_with("-") || archive) {
                throw std::invalid_argument("what is \"" + std::string(argument) + "\"? See --help");
            } else {
                archive = std::filesystem::path(argument);
            }
        }
        if (creators_to) {
            if (!archive || options.owner_id.empty())
                throw std::invalid_argument("an archive and --owner are needed; see --help");
            const auto plan = oar::read_oar(*archive, options);
            std::ofstream output(*creators_to, std::ios::binary | std::ios::trunc);
            output << oar::creators_json(*archive, plan.report);
            output.close();
            if (!output) throw std::runtime_error("cannot write " + creators_to->string());
            std::cout << plan.report.creators.size() << " creators listed in " << creators_to->string()
                      << std::endl;
            return 0;
        }
        if (!data) throw std::invalid_argument("--data is needed; see --help");
        if (undo) {
            const auto used = oar::undo(*data);
            std::cout << "The region is as it was before the restore. The copy used is now "
                      << used.string() << std::endl;
            return 0;
        }
        if (!archive || options.owner_id.empty())
            throw std::invalid_argument("an archive and --owner are needed; see --help");
        if (options.merge && options.replace)
            throw std::invalid_argument("choose one of --merge and --replace");
        // Before a long read, not after it. restore() asks again.
        const bool running = oar::region_running(*data);
        if (running && !dry_run) throw std::runtime_error("the region is running; stop it first");

        const auto plan = oar::read_oar(*archive, options);
        print(plan, options, all);
        if (dry_run) {
            if (running)
                std::cout << "The region is running; stop it before restoring.\n";
            else if (const auto there = oar::scene_size(*data); there != 0 && !options.merge && !options.replace)
                std::cout << "The region already holds " << there
                          << " prims; --replace or --merge will be needed.\n";
            std::cout << "Dry run: nothing was written." << std::endl;
            return 0;
        }
        const auto backup = oar::restore(*data, *archive, options, plan);
        std::cout << "Restored. The region's previous state, and a list of where everything came from, are in\n"
                  << backup.string() << "\n--undo puts it back." << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "homeworldz-oar: " << error.what() << std::endl;
        return 1;
    }
}
