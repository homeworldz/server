#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace homeworldz::region {

// An avatar's look as OpenSimulator writes it to a notecard for osNpcCreate:
// what it wears, by asset. The card's finished bakes and visual parameters
// are not read, as both are made again from the wearables.
struct AppearanceCard {
    struct Attachment {
        std::uint8_t point{};
        std::string asset_id;
    };
    std::vector<std::string> wearables;
    std::vector<Attachment> attachments;
};

// Nothing when the notecard holds no appearance, or one that wears nothing.
std::optional<AppearanceCard> parse_appearance_card(std::string_view notecard);

// Whether scripts may give a bot this name: 63 bytes at most of each part, a
// first name without spaces, and nothing a viewer would read as more than a name.
bool bot_name_allowed(std::string_view first, std::string_view last);

}  // namespace homeworldz::region
