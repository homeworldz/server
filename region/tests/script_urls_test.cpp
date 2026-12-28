#include "homeworldz/script_urls.h"

#include <string>

int main() {
    using namespace homeworldz::region;
    const std::string id = "0f8fad5b-d9cb-469f-a165-70867728950e";

    // A path names a URL by the id after the prefix; what follows is kept
    // for the script to read.
    const auto bare = parse_script_url_path("/script-url/" + id);
    if (!bare || bare->id != id || !bare->path_info.empty() || !bare->query.empty()) return 1;
    const auto full = parse_script_url_path("/script-url/" + id + "/a/b?x=1&y=2");
    if (!full || full->id != id || full->path_info != "/a/b" || full->query != "x=1&y=2") return 2;
    const auto asked = parse_script_url_path("/script-url/" + id + "?q");
    if (!asked || asked->id != id || !asked->path_info.empty() || asked->query != "q") return 3;
    if (parse_script_url_path("/caps/seed/" + id) || parse_script_url_path("/script-url/") ||
        parse_script_url_path("/script-url/not-a-uuid") ||
        parse_script_url_path("/script-url/" + id.substr(0, 35) + "g"))
        return 4;

    if (script_url_id("https://region.example:9000/script-url/" + id) != id ||
        script_url_id("http://h/script-url/" + id + "/x?y") != id ||
        !script_url_id("http://h/other/" + id).empty() || !script_url_id("").empty())
        return 5;

    // Header names are lowered, values trimmed and cut, and the request line
    // and the body are not headers.
    const std::string request = "POST /script-url/" + id + " HTTP/1.1\r\nHost: region.example\r\n"
        "User-Agent:  probe/1.0 \r\nX-Long: " + std::string(300, 'a') + "\r\nX-Twice: one\r\n"
        "x-twice: two\r\nnocolon\r\n\r\nBody: not-a-header\r\n";
    const auto headers = script_request_headers(request);
    if (headers.size() != 4 || headers.at("host") != "region.example" ||
        headers.at("user-agent") != "probe/1.0" || headers.at("x-long").size() != 255 ||
        headers.at("x-twice") != "one" || headers.contains("body"))
        return 6;
    if (!script_request_headers("GET / HTTP/1.1\r\n\r\n").empty()) return 7;

    if (script_content_type(0) != "text/plain; charset=utf-8" || script_content_type(1) != "text/html" ||
        script_content_type(5) != "application/json" || script_content_type(99) != "text/plain; charset=utf-8")
        return 8;

    // A body is cut at the limit, never inside a character.
    if (script_request_body("abc") != "abc" || script_request_body("abcdef", 4) != "abcd" ||
        script_request_body("ab\xC3\xA9" "d", 3) != "ab" || script_request_body("ab\xC3\xA9" "d", 4) != "ab\xC3\xA9")
        return 9;

    // The table gives out no more than its limit, and a URL comes back only
    // from the script that holds it.
    ScriptUrls urls(2);
    if (urls.free() != 2 || !urls.grant("a", "object", "item") || urls.grant("a", "object", "other") ||
        !urls.grant("b", "object", "other") || urls.grant("c", "object", "item") || urls.free() != 0)
        return 10;
    const auto* owner = urls.find("a");
    if (!owner || owner->object_id != "object" || owner->item_id != "item" || urls.find("c")) return 11;
    if (urls.release("a", "object", "other") || urls.release("a", "elsewhere", "item") || urls.free() != 0 ||
        !urls.release("a", "object", "item") || urls.release("a", "object", "item") || urls.free() != 1)
        return 12;
    urls.release("b");
    if (urls.free() != 2 || urls.find("b")) return 13;
    // A script starting over gives back all it holds and nothing else.
    if (!urls.grant("d", "object", "item") || !urls.grant("e", "object", "other")) return 15;
    const auto gone = urls.release_script("object", "item");
    if (gone.size() != 1 || gone.front() != "d" || urls.find("d") || !urls.find("e") ||
        !urls.release_script("object", "item").empty())
        return 16;
    ScriptUrls none(0);
    if (none.free() != 0 || none.grant("a", "object", "item")) return 14;
    return 0;
}
