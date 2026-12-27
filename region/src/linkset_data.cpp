#include "homeworldz/linkset_data.h"

#include <regex>

namespace homeworldz::region {
namespace {

std::size_t cost(const std::string& name, const scene::LinksetDatum& datum) {
    return name.size() + datum.value.size() + (datum.pass.empty() ? 0 : 32);
}

// Nothing matches a pattern that is not a regular expression.
std::optional<std::regex> compiled(const std::string& pattern) {
    try {
        return std::regex(pattern, std::regex::ECMAScript);
    } catch (const std::regex_error&) {
        return std::nullopt;
    }
}

void put(std::vector<std::byte>& out, const std::string& text) {
    const auto size = static_cast<std::uint32_t>(text.size());
    for (int byte = 0; byte < 4; ++byte) out.push_back(static_cast<std::byte>((size >> (8 * byte)) & 0xFF));
    out.insert(out.end(), reinterpret_cast<const std::byte*>(text.data()),
               reinterpret_cast<const std::byte*>(text.data()) + text.size());
}

bool take(const std::vector<std::byte>& in, std::size_t& at, std::string& text) {
    if (in.size() - at < 4) return false;
    std::uint32_t size = 0;
    for (int byte = 0; byte < 4; ++byte)
        size |= static_cast<std::uint32_t>(in[at + static_cast<std::size_t>(byte)]) << (8 * byte);
    at += 4;
    if (in.size() - at < size) return false;
    text.assign(reinterpret_cast<const char*>(in.data()) + at, size);
    at += size;
    return true;
}

} // namespace

std::size_t linkset_data_used(const scene::LinksetData& data) {
    std::size_t used = 0;
    for (const auto& [name, datum] : data) used += cost(name, datum);
    return used;
}

std::int32_t linkset_data_write(scene::LinksetData& data, const std::string& name,
                                const std::string& value, const std::string& pass) {
    if (name.empty()) return linkset_data_no_key;
    if (value.empty()) return linkset_data_delete(data, name, pass);
    const auto found = data.find(name);
    std::size_t held = 0;
    if (found != data.end()) {
        if (found->second.pass != pass) return linkset_data_protected;
        if (found->second.value == value) return linkset_data_no_update;
        held = cost(name, found->second);
    }
    const scene::LinksetDatum datum{value, pass};
    if (linkset_data_used(data) - held + cost(name, datum) > linkset_data_capacity)
        return linkset_data_no_memory;
    data.insert_or_assign(name, datum);
    return linkset_data_ok;
}

std::string linkset_data_read(const scene::LinksetData& data, const std::string& name,
                              const std::string& pass) {
    const auto found = data.find(name);
    return found != data.end() && found->second.pass == pass ? found->second.value : std::string{};
}

std::int32_t linkset_data_delete(scene::LinksetData& data, const std::string& name,
                                 const std::string& pass) {
    const auto found = data.find(name);
    if (found == data.end()) return linkset_data_not_found;
    if (found->second.pass != pass) return linkset_data_protected;
    data.erase(found);
    return linkset_data_ok;
}

std::vector<std::string> linkset_data_keys(const scene::LinksetData& data, std::int32_t start,
                                           std::int32_t count, const std::string* pattern) {
    std::vector<std::string> names;
    std::optional<std::regex> wanted;
    if (pattern && !(wanted = compiled(*pattern))) return names;
    for (const auto& [name, datum] : data) {
        static_cast<void>(datum);
        if (!wanted || std::regex_search(name, *wanted)) names.push_back(name);
    }
    if (start < 0) start = 0;
    if (static_cast<std::size_t>(start) >= names.size()) return {};
    names.erase(names.begin(), names.begin() + start);
    if (count >= 1 && static_cast<std::size_t>(count) < names.size())
        names.resize(static_cast<std::size_t>(count));
    return names;
}

std::vector<std::string> linkset_data_delete_found(scene::LinksetData& data,
                                                   const std::string& pattern,
                                                   const std::string& pass, std::int32_t& kept) {
    kept = 0;
    std::vector<std::string> gone;
    const auto wanted = compiled(pattern);
    if (!wanted) return gone;
    for (auto entry = data.begin(); entry != data.end();) {
        if (!std::regex_search(entry->first, *wanted)) {
            ++entry;
        } else if (entry->second.pass != pass) {
            ++kept;
            ++entry;
        } else {
            gone.push_back(entry->first);
            entry = data.erase(entry);
        }
    }
    return gone;
}

std::vector<std::byte> pack_linkset_data(const scene::LinksetData& data) {
    std::vector<std::byte> out;
    for (const auto& [name, datum] : data) {
        put(out, name);
        put(out, datum.value);
        put(out, datum.pass);
    }
    return out;
}

scene::LinksetData unpack_linkset_data(const std::vector<std::byte>& bytes) {
    scene::LinksetData data;
    std::size_t at = 0;
    while (at < bytes.size()) {
        std::string name;
        scene::LinksetDatum datum;
        if (!take(bytes, at, name) || !take(bytes, at, datum.value) || !take(bytes, at, datum.pass))
            return {};
        data.insert_or_assign(std::move(name), std::move(datum));
    }
    return data;
}

} // namespace homeworldz::region
