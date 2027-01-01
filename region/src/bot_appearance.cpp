#include "homeworldz/bot_appearance.h"

#include "homeworldz/llsd_xml.h"

#include <algorithm>

namespace homeworldz::region {
namespace {

// The asset an entry names; empty for none, which a card writes as zeros.
std::string asset_of(const llsd::Value& entry) {
    const auto* asset = entry.find("asset");
    if (!asset || asset->type != llsd::Value::Type::uuid ||
        asset->text == "00000000-0000-0000-0000-000000000000")
        return {};
    return asset->text;
}

}  // namespace

std::optional<AppearanceCard> parse_appearance_card(std::string_view notecard) {
    constexpr std::string_view closing = "</llsd>";
    const auto from = notecard.find("<llsd>");
    const auto to = notecard.find(closing, from == std::string_view::npos ? 0 : from);
    if (from == std::string_view::npos || to == std::string_view::npos) return std::nullopt;
    const auto look = llsd::parse_xml(notecard.substr(from, to + closing.size() - from));
    if (!look) return std::nullopt;
    AppearanceCard card;
    // A list for each type of wearable, of the layers worn.
    if (const auto* types = look->find("wearables"))
        for (const auto& layers : types->elements)
            for (const auto& layer : layers.elements)
                if (auto asset = asset_of(layer); !asset.empty())
                    card.wearables.push_back(std::move(asset));
    if (const auto* attachments = look->find("attachments"))
        for (const auto& worn : attachments->elements) {
            const auto* point = worn.find("point");
            auto asset = asset_of(worn);
            if (point && !asset.empty())
                card.attachments.push_back(
                    {static_cast<std::uint8_t>(point->as_integer() & 0x7f), std::move(asset)});
        }
    if (card.wearables.empty()) return std::nullopt;
    return card;
}

bool bot_name_allowed(std::string_view first, std::string_view last) {
    const auto plain = [](std::string_view name) {
        return name.size() <= 63 && std::none_of(name.begin(), name.end(), [](char character) {
            return static_cast<unsigned char>(character) < 0x20 || character == 0x7f;
        });
    };
    return !first.empty() && first.find(' ') == std::string_view::npos && plain(first) && plain(last);
}

}  // namespace homeworldz::region
