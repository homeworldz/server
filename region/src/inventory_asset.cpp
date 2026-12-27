#include "homeworldz/inventory_asset.h"

#include <cstddef>
#include <iomanip>
#include <sstream>

namespace homeworldz::inventory {

std::optional<std::string> default_asset_content(
    const std::int32_t asset_type, const std::int32_t inventory_type,
    const std::string_view region_id, const scene::Vector3& position) {
    if (asset_type == 3 && inventory_type == 3) {
        std::ostringstream content;
        content << "Landmark version 2\nregion_id " << region_id
                << "\nlocal_pos " << std::fixed << std::setprecision(6)
                << position.x << ' ' << position.y << ' ' << position.z << "\n";
        return content.str();
    }
    if (asset_type == 7 && inventory_type == 7) {
        return "Linden text version 2\n"
               "{\n"
               "LLEmbeddedItems version 1\n"
               "{\n"
               "count 0\n"
               "}\n"
               "Text length 0\n"
               "\n"
               "}\n";
    }
    if (asset_type == 10 && inventory_type == 10) {
        return "default\n"
               "{\n"
               "    state_entry()\n"
               "    {\n"
               "        llSay(0, \"Hello, Avatar!\");\n"
               "    }\n"
               "}\n";
    }
    if (asset_type == 21 && inventory_type == 20) {
        // Gesture asset version, trigger key, modifier mask, trigger text,
        // replacement text, and an empty sequence.
        return "2\n0\n0\n\n\n0\n";
    }
    return std::nullopt;
}

std::optional<std::vector<std::string>> notecard_lines(const std::string_view asset) {
    if (asset.rfind("Linden text version", 0) != 0) return std::nullopt;
    // The text follows the embedded-items block, which closes with a brace.
    constexpr std::string_view marker = "Text length ";
    auto at = asset.find(std::string("}\n") + std::string(marker));
    at = at == std::string_view::npos ? asset.find(marker) : at + 2;
    if (at == std::string_view::npos) return std::nullopt;
    at += marker.size();
    std::size_t length = 0;
    const auto digits_from = at;
    while (at < asset.size() && asset[at] >= '0' && asset[at] <= '9') {
        if (length > asset.size()) return std::nullopt;
        length = length * 10 + static_cast<std::size_t>(asset[at++] - '0');
    }
    if (at == digits_from || at >= asset.size() || asset[at] != '\n') return std::nullopt;
    const auto text = asset.substr(at + 1, length);
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start < text.size()) {
        const auto end = text.find('\n', start);
        if (end == std::string_view::npos) {
            lines.emplace_back(text.substr(start));
            break;
        }
        lines.emplace_back(text.substr(start, end - start));
        start = end + 1;
    }
    return lines;
}

}  // namespace homeworldz::inventory
