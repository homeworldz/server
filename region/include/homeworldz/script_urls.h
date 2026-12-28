#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace homeworldz::region {

// The addresses scripts are given to be reached at from outside
// (llRequestURL). Each is the region's own endpoint followed by
// /script-url/ and an id nobody could guess, and belongs to the one script
// that asked for it. They are not kept across a restart: a script asks again,
// as it must in Second Life.

inline constexpr std::string_view script_url_prefix = "/script-url/";

struct ScriptUrlTarget {
    std::string id;
    // What follows the id in the path, with its leading slash, and what
    // follows a question mark, without it. Either may be empty.
    std::string path_info;
    std::string query;
};

// The parts of a request path that names a script's URL; nullopt for any
// other path, and for one whose id is not a UUID.
std::optional<ScriptUrlTarget> parse_script_url_path(std::string_view path);

// The id in a URL a script was given, for llReleaseURL; empty when it is not
// one.
std::string script_url_id(std::string_view url);

// A request's headers for llGetHTTPHeader: names in lower case, each value
// cut to 255 bytes, the first of a repeated name kept.
std::map<std::string, std::string> script_request_headers(std::string_view request);

// The media type a CONTENT_TYPE_* constant stands for; text for any other.
std::string_view script_content_type(std::int32_t type);

// A request body as a script is handed it: no more than the limit, and never
// ending part-way through a character.
std::string script_request_body(std::string_view body, std::size_t limit = 2048);

class ScriptUrls {
public:
    struct Owner {
        std::string object_id;
        std::string item_id;
    };

    explicit ScriptUrls(std::size_t limit) : limit_(limit) {}

    std::size_t free() const { return limit_ > urls_.size() ? limit_ - urls_.size() : 0; }
    // False when none are free or the id is already given out.
    bool grant(std::string id, std::string object_id, std::string item_id);
    const Owner* find(std::string_view id) const;
    // Only the script a URL was given to may give it back.
    bool release(std::string_view id, std::string_view object_id, std::string_view item_id);
    void release(std::string_view id);
    // Every URL one script holds, as when it starts over; the ids are
    // answered so whoever waits at them can be let go.
    std::vector<std::string> release_script(std::string_view object_id, std::string_view item_id);

private:
    std::size_t limit_;
    std::unordered_map<std::string, Owner> urls_;
};

} // namespace homeworldz::region
