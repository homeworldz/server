#pragma once

#include "homeworldz/scene.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace homeworldz::inventory {

// Creates the initial asset body for viewer-created inventory types that do not
// begin with a separate upload transaction.
std::optional<std::string> default_asset_content(
    std::int32_t asset_type, std::int32_t inventory_type,
    std::string_view region_id, const scene::Vector3& position);

// The lines of a notecard asset's text, as llGetNotecardLine counts them: the
// text after "Text length N", split at each newline, without an empty line
// for a newline that ends the text. Nothing when the bytes are not a
// notecard.
std::optional<std::vector<std::string>> notecard_lines(std::string_view asset);

}  // namespace homeworldz::inventory
