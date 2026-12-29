#include "homeworldz/appearance_bake.h"

#include "homeworldz/bake.h"
#include "homeworldz/image.h"
#include "homeworldz/sha256.h"
#include "homeworldz/wearable.h"

#include <cstring>
#include <functional>
#include <future>
#include <string>

namespace homeworldz::viewer {
namespace {

std::vector<std::uint8_t> to_bytes_u8(const std::vector<std::byte>& in) {
    std::vector<std::uint8_t> out(in.size());
    if (!in.empty()) std::memcpy(out.data(), in.data(), in.size());
    return out;
}

std::vector<std::byte> to_bytes_std(const std::vector<std::uint8_t>& in) {
    std::vector<std::byte> out(in.size());
    if (!in.empty()) std::memcpy(out.data(), in.data(), in.size());
    return out;
}

// Derive a deterministic viewer UUID from content so identical bakes share an
// id (content-addressed at the handle level too).
Uuid content_uuid(const std::vector<std::byte>& content) {
    const std::string hex = crypto::sha256_hex(content);
    const std::string dashed = hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" +
                               hex.substr(12, 4) + "-" + hex.substr(16, 4) + "-" +
                               hex.substr(20, 12);
    return parse_uuid(dashed).value();
}

}  // namespace

std::optional<OutfitBake> bake_worn_outfit(const std::vector<Uuid>& wearable_asset_ids,
                                           const Uuid& default_id, const AssetBytesFetch& fetch,
                                           const MaskFetch& mask_fetch) {
    std::vector<Wearable> worn;
    for (const Uuid& id : wearable_asset_ids) {
        auto bytes = fetch(id);
        if (!bytes || bytes->empty()) continue;
        const std::string text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
        if (auto parsed = parse_wearable(text)) worn.push_back(std::move(*parsed));
    }
    if (worn.empty()) return std::nullopt;

    const TextureFetch texture_fetch = [&](const Uuid& id) -> std::optional<image::Image> {
        auto bytes = fetch(id);
        if (!bytes || bytes->empty()) return std::nullopt;
        return image::decode_j2c(to_bytes_u8(*bytes));
    };

    std::vector<Uuid> unfetchable_masks;
    std::map<BakeSlot, image::Image> baked =
        bake_outfit(worn, texture_fetch, mask_fetch, &unfetchable_masks);
    if (baked.empty()) return std::nullopt;

    OutfitBake result;
    result.unfetchable_masks = std::move(unfetchable_masks);
    result.faces.fill(default_id);
    // Each slot is independent of the others and encoding is most of the time,
    // all of it on the region's one loop, so the slots are encoded side by side.
    const auto encode_slot = [&](BakeSlot slot,
                                 image::Image& slot_image) -> std::optional<OutfitBake::BakedAsset> {
        double hidden = 0.0;
        if (slot_image.channels == 4 && slot_image.pixel_count() != 0) {
            std::size_t transparent = 0;
            for (std::size_t pixel = 0; pixel < slot_image.pixel_count(); ++pixel)
                if (slot_image.pixels[pixel * 4 + 3] == 0) ++transparent;
            hidden = static_cast<double>(transparent) /
                     static_cast<double>(slot_image.pixel_count());
        }
        // The clothing morph mask travels as a fifth channel, the layout a
        // viewer's own bake upload uses (red, green, blue, alpha, mask).
        if (const auto mask = clothing_morph_mask(worn, slot, mask_fetch);
            mask && slot_image.channels == 4 && mask->pixel_count() == slot_image.pixel_count()) {
            image::Image with_mask;
            with_mask.width = slot_image.width;
            with_mask.height = slot_image.height;
            with_mask.channels = 5;
            with_mask.pixels.resize(with_mask.expected_size());
            for (std::size_t pixel = 0; pixel < slot_image.pixel_count(); ++pixel) {
                for (std::size_t c = 0; c < 4; ++c)
                    with_mask.pixels[pixel * 5 + c] = slot_image.pixels[pixel * 4 + c];
                with_mask.pixels[pixel * 5 + 4] = mask->pixels[pixel];
            }
            slot_image = std::move(with_mask);
        }
        auto encoded = image::encode_j2c(slot_image);
        if (!encoded) return std::nullopt;
        std::vector<std::byte> j2c = to_bytes_std(*encoded);
        const Uuid id = content_uuid(j2c);
        const auto index = static_cast<std::uint8_t>(baked_texture_index(slot));
        return OutfitBake::BakedAsset{id, index, std::move(j2c), hidden};
    };
    std::vector<std::future<std::optional<OutfitBake::BakedAsset>>> encoding;
    for (auto& [slot, slot_image] : baked)
        encoding.push_back(std::async(std::launch::async, encode_slot, slot, std::ref(slot_image)));
    for (auto& slot : encoding) {
        auto asset = slot.get();
        if (!asset) continue;
        result.faces[asset->texture_index] = asset->id;
        result.assets.push_back(std::move(*asset));
    }
    if (result.assets.empty()) return std::nullopt;

    // Unbaked slots are left at default_id, which the caller sets to
    // IMG_DEFAULT_AVATAR — the sentinel the viewer treats as "no bake, never
    // rendered" (so an unworn skirt neither renders as a mesh nor blocks the
    // avatar from being considered fully baked).
    result.texture_entry = encode_avatar_texture_entry(result.faces, default_id);
    result.worn = std::move(worn);
    return result;
}

}  // namespace homeworldz::viewer
