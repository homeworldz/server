#include "homeworldz/script_urls.h"

#include <cctype>

namespace homeworldz::region {
namespace {

bool is_uuid(std::string_view text) {
    if (text.size() != 36) return false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? text[i] != '-' : !std::isxdigit(static_cast<unsigned char>(text[i]))) return false;
    }
    return true;
}

} // namespace

std::optional<ScriptUrlTarget> parse_script_url_path(std::string_view path) {
    if (!path.starts_with(script_url_prefix)) return std::nullopt;
    path.remove_prefix(script_url_prefix.size());
    ScriptUrlTarget target;
    if (const auto question = path.find('?'); question != std::string_view::npos) {
        target.query = path.substr(question + 1);
        path = path.substr(0, question);
    }
    const auto slash = path.find('/');
    const auto id = path.substr(0, slash);
    if (!is_uuid(id)) return std::nullopt;
    target.id = id;
    if (slash != std::string_view::npos) target.path_info = path.substr(slash);
    return target;
}

std::string script_url_id(std::string_view url) {
    const auto at = url.find(script_url_prefix);
    if (at == std::string_view::npos) return {};
    const auto target = parse_script_url_path(url.substr(at));
    return target ? target->id : std::string{};
}

std::map<std::string, std::string> script_request_headers(std::string_view request) {
    std::map<std::string, std::string> headers;
    const auto end = request.find("\r\n\r\n");
    auto lines = request.substr(0, end);
    // The request line is not a header.
    const auto first = lines.find("\r\n");
    lines = first == std::string_view::npos ? std::string_view{} : lines.substr(first + 2);
    while (!lines.empty()) {
        const auto next = lines.find("\r\n");
        const auto line = lines.substr(0, next);
        lines = next == std::string_view::npos ? std::string_view{} : lines.substr(next + 2);
        const auto colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0) continue;
        std::string name;
        for (const char character : line.substr(0, colon))
            name += static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
        auto value = line.substr(colon + 1);
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
        headers.emplace(std::move(name), std::string(value.substr(0, 255)));
    }
    return headers;
}

std::string_view script_content_type(std::int32_t type) {
    switch (type) {
    case 1: return "text/html";
    case 2: return "application/xml";
    case 3: return "application/xhtml+xml";
    case 4: return "application/atom+xml";
    case 5: return "application/json";
    case 6: return "application/llsd+xml";
    case 7: return "application/x-www-form-urlencoded";
    case 8: return "application/rss+xml";
    default: return "text/plain; charset=utf-8";
    }
}

std::string script_request_body(std::string_view body, std::size_t limit) {
    if (body.size() <= limit) return std::string(body);
    std::size_t cut = limit;
    while (cut > 0 && (static_cast<unsigned char>(body[cut]) & 0xC0) == 0x80) --cut;
    return std::string(body.substr(0, cut));
}

bool ScriptUrls::grant(std::string id, std::string object_id, std::string item_id) {
    if (urls_.size() >= limit_) return false;
    return urls_.emplace(std::move(id), Owner{std::move(object_id), std::move(item_id)}).second;
}

const ScriptUrls::Owner* ScriptUrls::find(std::string_view id) const {
    const auto found = urls_.find(std::string(id));
    return found == urls_.end() ? nullptr : &found->second;
}

bool ScriptUrls::release(std::string_view id, std::string_view object_id, std::string_view item_id) {
    const auto found = urls_.find(std::string(id));
    if (found == urls_.end() || found->second.object_id != object_id || found->second.item_id != item_id)
        return false;
    urls_.erase(found);
    return true;
}

void ScriptUrls::release(std::string_view id) { urls_.erase(std::string(id)); }

std::vector<std::string> ScriptUrls::release_script(std::string_view object_id, std::string_view item_id) {
    std::vector<std::string> released;
    for (auto url = urls_.begin(); url != urls_.end();) {
        if (url->second.object_id == object_id && url->second.item_id == item_id) {
            released.push_back(url->first);
            url = urls_.erase(url);
        } else {
            ++url;
        }
    }
    return released;
}

} // namespace homeworldz::region
