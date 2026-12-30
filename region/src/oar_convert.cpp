// Turning a region archive into what a region stores. Nothing here writes.

#include "homeworldz/oar_restore.h"

#include "homeworldz/api_models.h"
#include "homeworldz/extra_params.h"
#include "homeworldz/llsd_xml.h"
#include "homeworldz/object_asset.h"
#include "homeworldz/physics_scene.h"
#include "homeworldz/sha256.h"
#include "homeworldz/texture_entry.h"
#include "homeworldz/viewer_capabilities.h"
#include "homeworldz/viewer_protocol.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <functional>
#include <set>
#include <span>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace homeworldz::oar {
namespace {

using api::json_string;

constexpr std::string_view no_id = "00000000-0000-0000-0000-000000000000";
// Raised when conversion writes different bytes for the same archive, since an
// asset's bytes never change under its id.
constexpr std::string_view conversion_version = "oar-2";
constexpr std::size_t maximum_name = 255;
constexpr std::size_t maximum_url = 1023;
// What is held in memory at once: everything but textures, sounds, animations
// and meshes, which are read again when they are stored.
constexpr std::uint64_t maximum_held = 2ull << 30;

enum AssetType : int {
    asset_landmark = 3, asset_clothing = 5, asset_object = 6, asset_notecard = 7,
    asset_script = 10, asset_bytecode = 11, asset_bodypart = 13, asset_gesture = 21,
    asset_simstate = 22, asset_settings = 56, asset_material = 57
};

[[noreturn]] void bad(const std::string& reason) { throw std::runtime_error(reason); }

std::string_view as_text(const std::vector<std::byte>& bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::string_view trim(std::string_view text) {
    constexpr std::string_view blank = " \t\r\n";
    const auto start = text.find_first_not_of(blank);
    if (start == std::string_view::npos) return {};
    return text.substr(start, text.find_last_not_of(blank) - start + 1);
}

std::string lower(std::string_view text) {
    std::string result(text);
    for (auto& c : result)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return result;
}

std::optional<std::string> uuid(std::string_view text) {
    const auto parsed = viewer::parse_uuid(trim(text));
    if (!parsed) return std::nullopt;
    return viewer::format_uuid(*parsed);
}

// A UUID made from what it stands for, so the same archive restored twice gives
// the same one. Version 8, which RFC 9562 sets aside for exactly this.
std::string derived_id(const std::string& name) {
    const auto digest = crypto::sha256_hex(std::as_bytes(std::span(name.data(), name.size())));
    std::string id = digest.substr(0, 8) + '-' + digest.substr(8, 4) + "-8" + digest.substr(13, 3) +
        "-a" + digest.substr(17, 3) + '-' + digest.substr(20, 12);
    return id;
}

// Ids every viewer has built in, or that stand for "none". They mean the same
// on every grid, so they are neither copied nor renamed.
bool viewer_builtin(std::string_view id) {
    static const std::unordered_set<std::string_view> ids{
        no_id,
        "5748decc-f629-461c-9a36-a35a221fe21f",  // blank
        "8dcd4a48-2d37-4909-9f78-f7a9eb4ef903",  // transparent
        "3a367d1c-bef1-6d43-7595-e88c1e3aadb3",  // invisible
        "d2114404-dd59-4a4d-8e6c-49359e91bbf0",  // the avatar default
        "5a9f4a74-30f2-821c-b88d-70499d3e7183",  // the wearer's bakes, by part
        "ae2de45c-d252-50b8-5c6e-19f39ce79317", "24daea5f-0539-cfcf-047f-fbc40b2786ba",
        "52cc6bb6-2ee5-e632-d3ad-50197b1dcb8a", "43529ce8-7faa-ad92-165a-bc4078371687",
        "09aac1fb-6bce-0bee-7d44-caac6dbb6c63", "ff62763f-d60a-9855-890b-0c96f8f8cd98",
        "8e915e25-31d1-cc95-ae08-d58a47488251", "9742065b-19b5-297c-858a-29711d539043",
        "03642e83-2bd1-4eb9-34b4-4c47ed586d2d", "edd51b77-fc10-ce7a-4b3d-011dfc349e4f"};
    return ids.contains(id);
}

// ---- Values ---------------------------------------------------------------

std::string_view text_of(const XmlNode& node, std::string_view child) {
    const auto* found = node.find(child);
    return found ? std::string_view(found->text) : std::string_view{};
}

double real(std::string_view text, double fallback) {
    text = trim(text);
    if (text.empty()) return fallback;
    if (text.front() == '+') text.remove_prefix(1);
    double value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error == std::errc::result_out_of_range) bad("a number is out of range");
    if (error != std::errc{} || end != text.data() + text.size()) bad("a number is malformed");
    if (!std::isfinite(value)) bad("a number is not finite");
    return std::clamp(value, -1.0e6, 1.0e6);
}

std::int64_t integer(std::string_view text, std::int64_t fallback) {
    text = trim(text);
    if (text.empty()) return fallback;
    std::int64_t value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) bad("a whole number is malformed");
    return value;
}

bool boolean(std::string_view text) {
    const auto value = lower(trim(text));
    return value == "true" || value == "1";
}

// The signed and unsigned bytes of a prim's shape are the same eight bits.
std::uint8_t shape_byte(const XmlNode& shape, std::string_view name, std::uint8_t fallback = 0) {
    const auto value = integer(text_of(shape, name), fallback);
    if (value < -128 || value > 255) bad("a shape value is out of range");
    return static_cast<std::uint8_t>(value);
}

std::uint16_t shape_word(const XmlNode& shape, std::string_view name) {
    const auto value = integer(text_of(shape, name), 0);
    if (value < 0 || value > 65535) bad("a shape value is out of range");
    return static_cast<std::uint16_t>(value);
}

scene::Vector3 vector_of(const XmlNode* node, scene::Vector3 fallback = {}) {
    if (!node) return fallback;
    return {real(text_of(*node, "X"), 0), real(text_of(*node, "Y"), 0), real(text_of(*node, "Z"), 0)};
}

// A rotation as the scene keeps it: x, y and z of a unit quaternion whose w is
// not negative.
scene::Vector3 rotation_of(const XmlNode* node) {
    if (!node) return {};
    std::array<double, 4> value{real(text_of(*node, "X"), 0), real(text_of(*node, "Y"), 0),
                                real(text_of(*node, "Z"), 0), real(text_of(*node, "W"), 1)};
    const auto length = std::sqrt(value[0] * value[0] + value[1] * value[1] +
                                  value[2] * value[2] + value[3] * value[3]);
    if (length < 1.0e-6) return {};
    const auto scale = value[3] < 0.0 ? -1.0 / length : 1.0 / length;
    return {value[0] * scale, value[1] * scale, value[2] * scale};
}

// <X><Guid>..</Guid></X>, <X><UUID>..</UUID></X> or the id itself. Nothing for
// an absent or empty element.
std::string raw_id(const XmlNode& node, std::string_view child) {
    const auto* found = node.find(child);
    if (!found) return {};
    if (const auto* guid = found->find("Guid")) return std::string(trim(guid->text));
    if (const auto* guid = found->find("UUID")) return std::string(trim(guid->text));
    return std::string(trim(found->text));
}

std::string id_of(const XmlNode& node, std::string_view child) {
    const auto text = raw_id(node, child);
    if (text.empty()) return std::string(no_id);
    const auto id = uuid(text);
    if (!id) bad(std::string(child) + " is not a UUID");
    return *id;
}

// A person or a group, which another grid may write in a form of its own.
std::string person_of(const XmlNode& node, std::string_view child) {
    return uuid(raw_id(node, child)).value_or(std::string(no_id));
}

std::vector<std::byte> binary_of(const XmlNode& node, std::string_view child) {
    const auto text = trim(text_of(node, child));
    if (text.empty()) return {};
    std::string packed;
    for (const char c : text)
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') packed.push_back(c);
    auto bytes = llsd::decode_base64(packed);
    if (!bytes) bad(std::string(child) + " is not base64");
    return std::move(*bytes);
}

// Text for a name, label or URL: no control characters, cut to what everything
// downstream accepts without splitting a character.
std::string label(std::string_view text, std::size_t limit) {
    std::string result;
    for (const char c : text)
        if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F) result.push_back(c);
    if (result.size() > limit) {
        auto end = limit;
        while (end > 0 && (static_cast<unsigned char>(result[end]) & 0xC0) == 0x80) --end;
        result.resize(end);
    }
    return result;
}

// Hover text keeps its line breaks.
std::string hover_label(std::string_view text) {
    std::string kept;
    for (const char c : text)
        if (static_cast<unsigned char>(c) >= 0x20 || c == '\n') kept.push_back(c);
    if (kept.size() > 254) {
        std::size_t end = 254;
        while (end > 0 && (static_cast<unsigned char>(kept[end]) & 0xC0) == 0x80) --end;
        kept.resize(end);
    }
    return kept;
}

std::uint64_t date_of(std::string_view text) {
    return static_cast<std::uint64_t>((std::max)(integer(text, 0), std::int64_t{0}));
}

// ---- Permissions ----------------------------------------------------------

struct Permissions {
    std::uint32_t base{}, owner{}, everyone{}, next{};
};

std::uint32_t mask_of(const XmlNode& node, std::string_view name) {
    const auto value = integer(text_of(node, name), 0);
    if (value < -(std::int64_t{1} << 31) || value > 0xFFFFFFFFll) bad("a permission mask is out of range");
    auto mask = static_cast<std::uint32_t>(value);
    // Old content says "everything" with every bit set, from before there was an
    // Export permission to give. It is not a grant of one.
    if ((mask & 0x7FF00000u) == 0x7FF00000u) mask &= ~scene::permission_export;
    return mask & scene::permission_creator;
}

Permissions permissions_of(const XmlNode& node, std::string_view base, std::string_view owner,
                           std::string_view everyone, std::string_view next) {
    Permissions result;
    result.base = mask_of(node, base);
    result.owner = mask_of(node, owner) & result.base;
    result.everyone = mask_of(node, everyone) & result.owner & ~scene::permission_modify;
    result.next = mask_of(node, next) & result.base;
    if ((result.next & scene::permission_all) != scene::permission_all)
        result.everyone &= ~scene::permission_export;
    return result;
}

// ---- The converter --------------------------------------------------------

struct Converter {
    const Options& options;
    Report& report;
    // Archive asset id to the id it has here.
    const std::unordered_map<std::string, std::string>& assets;
    std::string provenance;

    void drop(const std::string& what) { ++report.dropped[what]; }
    void adjust(const std::string& what) { ++report.adjusted[what]; }

    // Inventory refuses an item with no name, so what has none could never be
    // taken.
    std::string named(std::string_view text, std::string_view otherwise) {
        auto name = label(text, maximum_name);
        if (!trim(name).empty()) return name;
        adjust("a missing name filled in");
        return std::string(otherwise);
    }

    std::string person(const std::string& id) const {
        const auto found = options.people.find(id);
        return found == options.people.end() ? std::string(no_id) : found->second;
    }

    // Who made something: as its archive says, if the grid has an account by
    // that id, and unknown if not.
    std::string creator(const XmlNode& node) {
        const auto id = person_of(node, "CreatorID");
        if (id == no_id) return id;
        if (const auto known = person(id); known != no_id) return known;
        auto& creator = report.creators[id];
        ++creator.things;
        if (creator.creator_data.empty())
            creator.creator_data = label(trim(text_of(node, "CreatorData")), 1024);
        return options.creators.contains(id) ? id : std::string(no_id);
    }

    // The id an asset has here. One the archive does not hold keeps its own: it
    // may be a texture every grid has, and otherwise it is no more missing than
    // it was.
    std::string asset(const std::string& id) {
        if (viewer_builtin(id)) return id;
        if (const auto found = assets.find(id); found != assets.end()) return found->second;
        ++report.missing_assets[id];
        return id;
    }

    // Every id of the archive written out in a script, notecard, gesture or
    // wearable. Lengths do not change, which a notecard depends on.
    std::vector<std::byte> rewrite_text(std::vector<std::byte> bytes) const {
        const auto text = as_text(bytes);
        for (std::size_t at = 0; at + 36 <= text.size(); ++at) {
            if (text[at + 8] != '-' || text[at + 13] != '-' || text[at + 18] != '-' ||
                text[at + 23] != '-')
                continue;
            const auto id = uuid(text.substr(at, 36));
            if (!id) continue;
            if (const auto found = assets.find(*id); found != assets.end())
                std::memcpy(bytes.data() + at, found->second.data(), 36);
            at += 35;
        }
        return bytes;
    }

    void rewrite_raw_id(std::vector<std::byte>& bytes, std::size_t offset) {
        viewer::Uuid raw{};
        std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(offset), 16, raw.begin());
        const auto mapped = viewer::parse_uuid(asset(viewer::format_uuid(raw)));
        std::copy_n(mapped->begin(), 16, bytes.begin() + static_cast<std::ptrdiff_t>(offset));
    }

    std::vector<std::byte> texture_entry_of(const XmlNode& shape) {
        auto bytes = binary_of(shape, "TextureEntry");
        if (bytes.empty()) return {};
        auto entry = bytes.size() >= 16 ? texture_entry::parse(bytes) : std::nullopt;
        if (!entry) {
            adjust("a malformed texture entry replaced with the default");
            return {};
        }
        auto& textures = (*entry)[texture_entry::texture];
        rewrite_raw_id(textures.fallback, 0);
        for (auto& [faces, value] : textures.exceptions) rewrite_raw_id(value, 0);
        const auto& materials = (*entry)[texture_entry::material_id];
        const auto set = [](const std::vector<std::byte>& id) {
            return std::any_of(id.begin(), id.end(), [](std::byte b) { return b != std::byte{}; });
        };
        if (set(materials.fallback) ||
            std::any_of(materials.exceptions.begin(), materials.exceptions.end(),
                        [&](const auto& exception) { return set(exception.second); }))
            drop("normal and specular maps on faces");
        auto written = texture_entry::encode(*entry);
        if (written.size() > 4096) {
            adjust("a malformed texture entry replaced with the default");
            return {};
        }
        return written;
    }

    // The parameters that follow a prim's shape: how many, then each one's type,
    // size and bytes.
    void extra_parameters(const XmlNode& shape, scene::Entity& prim, std::set<std::string>& lost) {
        const auto bytes = binary_of(shape, "ExtraParams");
        if (bytes.empty()) return;
        const auto byte = [&](std::size_t at) { return std::to_integer<std::uint32_t>(bytes[at]); };
        std::size_t at = 1;
        for (auto count = byte(0); count > 0; --count) {
            if (bytes.size() - at < 6) break;
            const auto type = byte(at) | byte(at + 1) << 8;
            const auto size = byte(at + 2) | byte(at + 3) << 8 | byte(at + 4) << 16 | byte(at + 5) << 24;
            at += 6;
            if (size > bytes.size() - at) break;
            const auto block = std::span(bytes).subspan(at, size);
            if (auto* place = extra_params::place_for(prim, type)) {
                if (extra_params::well_formed(type, block)) place->assign(block.begin(), block.end());
            }
            else if (type == 0x40) lost.insert("projected light");
            else if (type == 0x80) lost.insert("glTF materials on faces");
            else if (type == 0x90) lost.insert("reflection probe");
            else if ((type == 0x30 || type == 0x60) && size >= 17 && prim.sculpt_id.empty()) {
                viewer::Uuid raw{};
                std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(at), 16, raw.begin());
                prim.sculpt_id = viewer::format_uuid(raw);
                prim.sculpt_type = static_cast<std::uint8_t>(byte(at + 16));
            }
            at += size;
        }
    }

    void shape_of(const XmlNode& part, scene::Entity& prim, std::set<std::string>& lost) {
        const auto* shape = part.find("Shape");
        if (!shape) bad("a prim has no shape");
        if (const auto code = integer(text_of(*shape, "PCode"), 9); code != 9) {
            if (code < 0 || code > 255 || !scene::is_plant(static_cast<std::uint8_t>(code)))
                bad("it is not a prim");
            prim.plant = static_cast<std::uint8_t>(code);
            prim.species = shape_byte(*shape, "State");
        }
        prim.path_curve = shape_byte(*shape, "PathCurve", 0x10);
        prim.path_begin = shape_word(*shape, "PathBegin");
        prim.path_end = shape_word(*shape, "PathEnd");
        prim.path_scale_x = shape_byte(*shape, "PathScaleX", 100);
        prim.path_scale_y = shape_byte(*shape, "PathScaleY", 100);
        prim.path_shear_x = shape_byte(*shape, "PathShearX");
        prim.path_shear_y = shape_byte(*shape, "PathShearY");
        prim.path_twist = shape_byte(*shape, "PathTwist");
        prim.path_twist_begin = shape_byte(*shape, "PathTwistBegin");
        prim.path_radius_offset = shape_byte(*shape, "PathRadiusOffset");
        prim.path_taper_x = shape_byte(*shape, "PathTaperX");
        prim.path_taper_y = shape_byte(*shape, "PathTaperY");
        prim.path_revolutions = shape_byte(*shape, "PathRevolutions");
        prim.path_skew = shape_byte(*shape, "PathSkew");
        prim.profile_curve = shape_byte(*shape, "ProfileCurve", 0x01);
        prim.profile_begin = shape_word(*shape, "ProfileBegin");
        prim.profile_end = shape_word(*shape, "ProfileEnd");
        prim.profile_hollow = shape_word(*shape, "ProfileHollow");
        if (boolean(text_of(*shape, "SculptEntry"))) {
            if (auto id = id_of(*shape, "SculptTexture"); id != no_id) {
                prim.sculpt_id = std::move(id);
                prim.sculpt_type = shape_byte(*shape, "SculptType");
            }
        }
        extra_parameters(*shape, prim, lost);
        if (!prim.sculpt_id.empty())
            prim.sculpt_id = prim.sculpt_id == no_id ? std::string{} : asset(prim.sculpt_id);
        // Beside ExtraParams, the same values are written out one by one.
        const auto number = [&](std::string_view name) { return real(text_of(*shape, name), 0.0); };
        if (prim.flexible.empty() && boolean(text_of(*shape, "FlexiEntry"))) {
            prim.flexible = extra_params::pack(extra_params::Flexible{
                static_cast<int>(std::clamp<std::int64_t>(integer(text_of(*shape, "FlexiSoftness"), 0), 0, 3)),
                number("FlexiTension"), number("FlexiDrag"), number("FlexiGravity"), number("FlexiWind"),
                {number("FlexiForceX"), number("FlexiForceY"), number("FlexiForceZ")}});
        }
        if (prim.light.empty() && boolean(text_of(*shape, "LightEntry"))) {
            const auto part = [&](std::string_view name) {
                return static_cast<std::uint8_t>(std::lround(std::clamp(number(name), 0.0, 1.0) * 255.0));
            };
            prim.light = extra_params::pack(extra_params::Light{
                {part("LightColorR"), part("LightColorG"), part("LightColorB"), part("LightIntensity")},
                number("LightRadius"), number("LightCutoff"), number("LightFalloff")});
        }
        if (boolean(text_of(*shape, "ProjectionEntry"))) lost.insert("projected light");
        if (const auto* media = shape->find("Media");
            media && (!trim(media->text).empty() || !media->children.empty()))
            lost.insert("media on faces");
        if (binary_of(*shape, "RenderMaterialsBytes").size() > 16)
            lost.insert("normal and specular maps on faces");
        prim.texture_entry = texture_entry_of(*shape);

        auto size = vector_of(part.find("Scale") ? part.find("Scale") : shape->find("Scale"),
                              {0.5, 0.5, 0.5});
        for (auto* axis : {&size.x, &size.y, &size.z}) {
            const auto fitted = std::clamp(*axis, 0.001, 4096.0);
            if (fitted != *axis) adjust("a prim's size brought into range");
            *axis = fitted;
        }
        prim.scale = size;

        const auto kind = lower(trim(text_of(part, "PhysicsShapeType").empty()
                                         ? text_of(*shape, "PreferredPhysicsShape")
                                         : text_of(part, "PhysicsShapeType")));
        prim.physics_shape_type = kind == "1" || kind == "none" ? 1
            : kind == "2" || kind == "convexhull" || kind == "convex" ? 2 : 0;
    }

    void effects_of(const XmlNode& part, scene::Entity& prim, const std::string& original,
                    std::set<std::string>& lost) {
        const auto spin = part.find("AngularVelocity") ? part.find("AngularVelocity")
                                                       : part.find("RotationalVelocity");
        // On a physical object this is a tumble it was caught in, not a script's.
        if (!prim.physical) prim.omega = vector_of(spin);

        prim.texture_animation = binary_of(part, "TextureAnimation");
        if (!prim.texture_animation.empty() && prim.texture_animation.size() != 16) {
            prim.texture_animation.clear();
            adjust("a malformed texture animation left out");
        }

        // Two forms: the original 86 bytes, and one that begins with the length
        // of its first half. The picture and the target sit 36 bytes into that
        // half.
        auto particles = binary_of(part, "ParticleSystem");
        if (!particles.empty()) {
            const bool sized = particles.size() >= 94 && particles.size() <= 255 &&
                particles[0] == std::byte{68} && particles[1] == std::byte{} &&
                particles[2] == std::byte{} && particles[3] == std::byte{};
            if (particles.size() != 86 && !sized) {
                adjust("a malformed particle system left out");
            } else {
                const std::size_t picture = sized ? 40 : 36;
                rewrite_raw_id(particles, picture);
                viewer::Uuid target{};
                std::copy_n(particles.begin() + static_cast<std::ptrdiff_t>(picture + 16), 16,
                            target.begin());
                if (viewer::format_uuid(target) == original) {
                    const auto self = viewer::parse_uuid(prim.object_id);
                    if (self)
                        std::copy_n(self->begin(), 16,
                                    particles.begin() + static_cast<std::ptrdiff_t>(picture + 16));
                }
                prim.particle_system = std::move(particles);
            }
        }

        if (const auto sound = id_of(part, "Sound"); sound != no_id) {
            const auto flags = integer(part.find("SoundFlags") ? text_of(part, "SoundFlags")
                                                               : text_of(part, "SoundOptions"), 0);
            prim.sound_id = asset(sound);
            prim.sound_flags = static_cast<std::uint8_t>(flags & 0xFF);
            prim.sound_gain = std::clamp(real(text_of(part, "SoundGain"), 1.0), 0.0, 1.0);
            prim.sound_radius = std::clamp(real(text_of(part, "SoundRadius"), 0.0), 0.0, 1000.0);
        }

        prim.hover_text = hover_label(text_of(part, "Text"));
        prim.hover_color = hover_colour(part);
        prim.sit_text = label(text_of(part, "SitName"), maximum_name);
        prim.touch_text = label(text_of(part, "TouchName"), maximum_name);
        prim.sit_target_position = vector_of(part.find("SitTargetPosition"));
        prim.sit_target_rotation = rotation_of(part.find("SitTargetOrientation"));
        prim.pass_touches = boolean(text_of(part, "PassTouches")) ? 1 : 0;
        prim.pass_collisions = boolean(text_of(part, "PassCollisions"));
        prim.click_action = static_cast<std::uint8_t>(integer(text_of(part, "ClickAction"), 0) & 0xFF);
        prim.camera_eye_offset = vector_of(part.find("CameraEyeOffset"));
        prim.camera_at_offset = vector_of(part.find("CameraAtOffset"));

        const auto present = [&](std::string_view name) {
            const auto* node = part.find(name);
            return node && (!trim(node->text).empty() || !node->children.empty());
        };
        if (present("MediaUrl")) lost.insert("media address");
        if (present("KeyframeAnimation") || present("KeyframeMotion"))
            lost.insert("keyframed motion under way");
        if (present("DynAttrs")) lost.insert("OpenSim dynamic attributes");
        if (present("LinksetData")) lost.insert("linkset data");
        if (person_of(part, "CollisionSound") != no_id) lost.insert("collision sound");
        if (trim(text_of(part, "ScriptAccessPin")) != "" && trim(text_of(part, "ScriptAccessPin")) != "0")
            lost.insert("script access pin");
        if (trim(text_of(part, "ObjectSaleType")) != "" && trim(text_of(part, "ObjectSaleType")) != "0")
            lost.insert("for sale");
        if (person_of(part, "GroupID") != no_id) lost.insert("group");
        const auto stand = vector_of(part.find("StandTargetPosition"));
        if (stand.x != 0.0 || stand.y != 0.0 || stand.z != 0.0) lost.insert("stand target");
        if (const auto* prices = part.find("PayPrice"))
            for (const auto& price : prices->children)
                if (trim(price.text) != "-2") {
                    lost.insert("pay prices");
                    break;
                }
    }

    // Halcyon writes one string, "ARGBColor:a:r:g:b" or "NamedColor:name", with
    // the alpha a viewer is sent, which counts how transparent the text is.
    // OpenSim writes an element for each part, with alpha as opacity.
    std::array<std::uint8_t, 4> hover_colour(const XmlNode& part) {
        const auto channel = [](std::string_view text, std::int64_t fallback) {
            return static_cast<std::uint8_t>(std::clamp(real(text, static_cast<double>(fallback)),
                                                        0.0, 255.0));
        };
        if (const auto text = trim(text_of(part, "XmlColorType")); text.starts_with("ARGBColor:")) {
            std::array<std::uint8_t, 4> argb{};
            auto rest = text.substr(10);
            for (auto& value : argb) {
                const auto colon = rest.find(':');
                value = channel(rest.substr(0, colon), 0);
                rest = colon == std::string_view::npos ? std::string_view{} : rest.substr(colon + 1);
            }
            return {argb[1], argb[2], argb[3], static_cast<std::uint8_t>(255 - argb[0])};
        }
        const auto* colour = part.find("Color") ? part.find("Color") : part.find("TextColor");
        if (!colour) return {0, 0, 0, 255};
        return {channel(text_of(*colour, "R"), 0), channel(text_of(*colour, "G"), 0),
                channel(text_of(*colour, "B"), 0), channel(text_of(*colour, "A"), 255)};
    }

    struct Flags { bool physical{}, phantom{}, temporary{}, takes_drops{}; };

    // Numbers, or the names of the flags with spaces or commas between.
    static Flags flags_of(const XmlNode& part) {
        Flags result;
        const auto apply = [&](std::uint64_t bits) {
            result.physical |= (bits & 0x1) != 0;
            result.phantom |= (bits & 0x400) != 0;
            result.takes_drops |= (bits & 0x10000) != 0;
            result.temporary |= (bits & 0x60000000) != 0;
        };
        const auto text = trim(text_of(part, "Flags").empty() ? text_of(part, "ObjectFlags")
                                                              : text_of(part, "Flags"));
        if (!text.empty() && ((text.front() >= '0' && text.front() <= '9') || text.front() == '-')) {
            apply(static_cast<std::uint64_t>(integer(text, 0)));
            return result;
        }
        std::string word;
        for (std::size_t at = 0; at <= text.size(); ++at) {
            if (at < text.size() && text[at] != ' ' && text[at] != ',') {
                word.push_back(text[at]);
                continue;
            }
            if (word == "Physics") apply(0x1);
            else if (word == "Phantom") apply(0x400);
            else if (word == "AllowInventoryDrop") apply(0x10000);
            else if (word == "Temporary" || word == "TemporaryOnRez") apply(0x40000000);
            word.clear();
        }
        return result;
    }

    void contents_of(const XmlNode& part, scene::Entity& prim, const std::string& where,
                     const std::function<std::string(const std::string&)>& new_id) {
        const auto* inventory = part.find("TaskInventory");
        if (!inventory) return;
        for (const auto& node : inventory->children) {
            const auto name = named(text_of(node, "Name"), "Unnamed");
            const auto leave_out = [&](const std::string& why) {
                report.skipped.push_back("item \"" + name + "\" in " + where + ": " + why);
            };
            try {
                scene::TaskInventoryItem item;
                const auto original = id_of(node, "ItemID");
                const auto asset_id = id_of(node, "AssetID");
                const auto type = integer(text_of(node, "Type"), -1);
                auto kind = integer(text_of(node, "InvType"), -1);
                if (type < 0 || type > 127) {
                    leave_out("its type is not one a region stores");
                    continue;
                }
                if (type == asset_script && kind < 0) kind = 10;
                if (kind < 0 || kind > 127) kind = type;
                // An item gives whoever opens it the bytes of the asset it names.
                // Named by an archive that does not hold them, that could be
                // anything on this grid, somebody's script included.
                const auto held = assets.find(asset_id);
                if (held == assets.end()) {
                    ++report.missing_assets[asset_id];
                    leave_out("its asset is not in the archive, or is of a kind left out");
                    continue;
                }
                item.item_id = new_id(original);
                item.asset_id = held->second;
                item.asset_type = static_cast<std::int8_t>(type);
                item.inventory_type = static_cast<std::int8_t>(kind);
                item.creator_id = creator(node);
                item.owner_id = options.owner_id;
                item.last_owner_id = options.owner_id;
                item.group_id = no_id;
                item.name = name;
                item.description = label(text_of(node, "Description"), maximum_name);
                item.flags = static_cast<std::uint32_t>(integer(text_of(node, "Flags"), 0));
                const auto permissions = permissions_of(
                    node, "BasePermissions", "CurrentPermissions", "EveryonePermissions",
                    "NextPermissions");
                item.base_permissions = permissions.base;
                item.current_permissions = permissions.owner;
                item.everyone_permissions = permissions.everyone;
                item.next_permissions = permissions.next;
                item.creation_date = date_of(text_of(node, "CreationDate"));
                ++report.items;
                if (type == asset_script) ++report.scripts;
                remember("item", item.item_id, original, node);
                prim.task_inventory.push_back(std::move(item));
            } catch (const std::exception& error) {
                leave_out(error.what());
            }
        }
    }

    void remember(std::string_view what, const std::string& id, const std::string& original,
                  const XmlNode& node) {
        provenance += (provenance.empty() ? "\n" : ",\n") + std::string("{\"") + std::string(what) +
            "\":" + json_string(id) + ",\"was\":" + json_string(original) + ",\"creator\":" +
            json_string(person_of(node, "CreatorID"));
        // A creator of a grid other than the archive's, as "address;name".
        if (const auto data = trim(text_of(node, "CreatorData")); !data.empty())
            provenance += ",\"creatorData\":" + json_string(label(data, 1024));
        provenance += ",\"owner\":" + json_string(person_of(node, "OwnerID")) + ",\"lastOwner\":" +
            json_string(person_of(node, "LastOwnerID")) + ",\"group\":" +
            json_string(person_of(node, "GroupID")) + '}';
    }

    scene::Entity prim_of(const XmlNode& part,
                          const std::function<std::string(const std::string&)>& new_id) {
        scene::Entity prim;
        std::set<std::string> lost;
        const auto original = id_of(part, "UUID");
        prim.object_id = new_id(original);
        prim.name = named(text_of(part, "Name"), "Primitive");
        prim.description = label(text_of(part, "Description"), maximum_name);
        prim.owner_id = options.owner_id;
        prim.creator_id = creator(part);
        prim.creation_date = date_of(text_of(part, "CreationDate"));
        const auto material = integer(text_of(part, "Material"), 3);
        prim.material = static_cast<std::uint8_t>(material >= 0 && material <= 7 ? material : 3);
        const auto stuff = physics::material_properties(prim.material);
        const auto within = [&](std::string_view name, double fallback, double low, double high) {
            return std::clamp(real(text_of(part, name), fallback), low, high);
        };
        prim.physics_density = within("Density", stuff.density, 1.0, 22587.0);
        prim.physics_friction = within("Friction", stuff.friction, 0.0, 255.0);
        prim.physics_restitution = within(part.find("Bounce") ? "Bounce" : "Restitution",
                                          stuff.restitution, 0.0, 1.0);
        prim.physics_gravity_multiplier = within("GravityModifier", 1.0, -1.0, 28.0);
        const auto permissions =
            permissions_of(part, "BaseMask", "OwnerMask", "EveryoneMask", "NextOwnerMask");
        prim.base_permissions = permissions.base;
        prim.owner_permissions = permissions.owner;
        prim.everyone_permissions = permissions.everyone;
        prim.next_owner_permissions = permissions.next;
        const auto flags = flags_of(part);
        prim.physical = flags.physical;
        prim.phantom = flags.phantom;
        prim.temporary = flags.temporary;
        if (flags.takes_drops) lost.insert("open to anyone's inventory drops");
        prim.volume_detect = boolean(text_of(part, "VolumeDetectActive"));
        shape_of(part, prim, lost);
        effects_of(part, prim, original, lost);
        prim.task_inventory_serial = static_cast<std::uint16_t>(
            std::clamp<std::int64_t>(integer(text_of(part, "InventorySerial"), 0), 0, 65535));
        contents_of(part, prim, '"' + prim.name + "\" (" + original + ')', new_id);
        remember("object", prim.object_id, original, part);
        for (const auto& what : lost) drop(what);
        ++report.prims;
        return prim;
    }

    // A linkset, root first, children placed both in the world and against their
    // root. Reads both layouts: the later puts each SceneObjectPart directly
    // under the group and OtherParts, the earlier wraps them in RootPart and
    // Part.
    std::vector<scene::Entity> linkset_of(
        const XmlNode& group, const std::function<std::string(const std::string&)>& new_id) {
        if (group.name != "SceneObjectGroup")
            bad(group.name == "CoalescedObject" ? "several objects taken as one item are not supported"
                                                : "it is not an object");
        const auto* root = group.find("SceneObjectPart");
        if (const auto* wrapped = group.find("RootPart"); !root && wrapped)
            root = wrapped->find("SceneObjectPart");
        if (!root) bad("it has no root prim");
        std::vector<const XmlNode*> others;
        if (const auto* parts = group.find("OtherParts"))
            for (const auto& part : parts->children) {
                const auto* inner = part.name == "SceneObjectPart" ? &part : part.find("SceneObjectPart");
                if (!inner) bad("a linked prim is missing");
                others.push_back(inner);
            }
        std::stable_sort(others.begin(), others.end(), [](const auto* left, const auto* right) {
            return integer(text_of(*left, "LinkNum"), 0) < integer(text_of(*right, "LinkNum"), 0);
        });

        std::vector<scene::Entity> result;
        result.push_back(prim_of(*root, new_id));
        auto& first = result.front();
        if (first.temporary) bad("it is temporary, and a region does not keep those");
        first.position = vector_of(root->find("GroupPosition"));
        first.rotation = rotation_of(root->find("RotationOffset"));
        if (first.volume_detect) first.phantom = true;
        result.reserve(others.size() + 1);
        for (const auto* part : others) {
            auto child = prim_of(*part, new_id);
            child.temporary = false;
            child.physical = result.front().physical;
            child.phantom = result.front().phantom;
            child.volume_detect = false;
            child.local_position = vector_of(part->find("OffsetPosition"));
            child.local_rotation = rotation_of(part->find("RotationOffset"));
            scene::update_linked_world_transform(child, result.front());
            result.push_back(std::move(child));
        }
        if (const auto* states = group.find("GroupScriptStates"); states && !states->children.empty())
            drop("saved script states");
        ++report.objects;
        return result;
    }
};

// Adds what one object had to say to the whole. What stands inside an object in
// somebody's contents is not counted as standing in the region.
void absorb(Report& into, const Report& from, bool standing) {
    if (standing) {
        into.objects += from.objects;
        into.prims += from.prims;
        into.items += from.items;
        into.scripts += from.scripts;
    }
    into.skipped.insert(into.skipped.end(), from.skipped.begin(), from.skipped.end());
    for (const auto& [what, count] : from.dropped) into.dropped[what] += count;
    for (const auto& [what, count] : from.adjusted) into.adjusted[what] += count;
    for (const auto& [id, count] : from.missing_assets) into.missing_assets[id] += count;
    for (const auto& [id, creator] : from.creators) {
        auto& known = into.creators[id];
        known.things += creator.things;
        if (known.creator_data.empty()) known.creator_data = creator.creator_data;
    }
}

// ---- The archive's files --------------------------------------------------

// The type an asset's file name ends in: "<uuid>_texture.jp2".
int asset_type_of(std::string_view name) {
    const auto dot = name.rfind('.');
    const auto bar = name.rfind('_', dot);
    if (dot == std::string_view::npos || bar == std::string_view::npos) return -1;
    const auto kind = lower(name.substr(bar + 1, dot - bar - 1));
    const auto extension = lower(name.substr(dot + 1));
    if (kind == "texture") return extension == "tga" ? 12 : 0;
    if (kind == "image") return extension == "jpg" ? 19 : 18;
    if (kind == "sound") return extension == "wav" ? 17 : 1;
    static const std::map<std::string, int, std::less<>> types{
        {"callingcard", 2}, {"landmark", 3}, {"clothing", 5}, {"object", 6}, {"notecard", 7},
        {"script", 10}, {"bytecode", 11}, {"bodypart", 13}, {"animation", 20}, {"gesture", 21},
        {"simstate", 22}, {"mesh", 49}, {"settings", 56}, {"material", 57}};
    const auto found = types.find(kind);
    return found == types.end() ? -1 : found->second;
}

// Whether an asset's own bytes name other assets, so they are rewritten.
bool names_assets(int type) {
    return type == asset_clothing || type == asset_bodypart || type == asset_object ||
           type == asset_notecard || type == asset_script || type == asset_gesture ||
           type == asset_settings || type == asset_material;
}

struct Files {
    std::vector<ArchiveEntry> held; // everything but assets
    struct Asset {
        std::string entry, original_id, sha256;
        int type{};
        std::vector<std::byte> content; // only for one that names others
    };
    std::vector<Asset> assets;
};

Files read_files(const std::filesystem::path& archive, const Options& options, Report& report) {
    Files files;
    std::unordered_map<std::string, std::string> seen; // asset id to hash
    std::uint64_t held = 0;
    const auto hold = [&](const std::vector<std::byte>& data) {
        held += data.size();
        if (held > maximum_held) bad("archive: holds more objects and scripts than the limit");
    };
    read_archive(archive, options.limits, [&](ArchiveEntry& entry) {
        if (!entry.name.starts_with("assets/")) {
            hold(entry.data);
            files.held.push_back(std::move(entry));
            return;
        }
        const auto name = std::string_view(entry.name).substr(7);
        const auto id = uuid(name.substr(0, 36));
        const auto type = asset_type_of(name);
        if (!id || type < 0 || type == asset_bytecode || type == asset_simstate) {
            report.skipped.push_back("asset file " + label(entry.name, 200) + ": " +
                (type == asset_bytecode || type == asset_simstate
                     ? "compiled scripts and their states belong to the old server"
                     : "not an asset type a region stores"));
            return;
        }
        if (entry.data.empty()) {
            report.skipped.push_back("asset file " + label(entry.name, 200) + ": it is empty");
            return;
        }
        Files::Asset asset{entry.name, *id, crypto::sha256_hex(entry.data), type, {}};
        if (const auto [found, fresh] = seen.emplace(*id, asset.sha256); !fresh) {
            if (found->second != asset.sha256) bad("archive: two different assets have the id " + *id);
            return;
        }
        if (viewer_builtin(*id)) return;
        if (names_assets(type)) {
            hold(entry.data);
            asset.content = std::move(entry.data);
        }
        files.assets.push_back(std::move(asset));
    });
    return files;
}

// Where the region's own files are: at the top, or under regions/<directory>/
// in an archive of several.
std::string region_root(const Files& files, const XmlNode* control, const Options& options,
                        const XmlNode*& information) {
    information = control ? control->find("region_info") : nullptr;
    std::set<std::string> directories;
    for (const auto& entry : files.held)
        if (entry.name.starts_with("regions/"))
            if (const auto end = entry.name.find('/', 8); end != std::string::npos)
                directories.insert(entry.name.substr(8, end - 8));
    if (directories.empty()) {
        if (!options.archive_region.empty())
            bad("the archive holds one region, so there is none to choose");
        return {};
    }
    // archive.xml lays its regions out in rows, as they stand on the map.
    std::vector<const XmlNode*> described;
    if (const auto* regions = control ? control->find("regions") : nullptr)
        for (const auto& row : regions->children)
            for (const auto& region : row.children)
                if (region.find("dir")) described.push_back(&region);
    std::string chosen;
    if (options.archive_region.empty()) {
        if (directories.size() > 1) {
            std::string names;
            for (const auto& directory : directories) names += "\n  " + label(directory, 200);
            bad("the archive holds several regions; choose one with --region:" + names);
        }
        chosen = *directories.begin();
    } else {
        for (const auto* region : described)
            if (lower(trim(text_of(*region, "id"))) == lower(options.archive_region))
                chosen = std::string(trim(text_of(*region, "dir")));
        if (chosen.empty()) chosen = options.archive_region;
        if (!directories.contains(chosen))
            bad("the archive has no region \"" + label(options.archive_region, 200) + '"');
    }
    for (const auto* region : described)
        if (trim(text_of(*region, "dir")) == chosen) information = region;
    return "regions/" + chosen + '/';
}

std::pair<int, int> region_size(const Options& options, const XmlNode* information) {
    std::pair<int, int> size{256, 256};
    if (options.size) size = *options.size;
    else if (information)
        if (const auto text = trim(text_of(*information, "size_in_meters")); !text.empty()) {
            const auto comma = text.find(',');
            if (comma == std::string_view::npos) bad("the archive's region size is malformed");
            const auto x = integer(text.substr(0, comma), 0);
            const auto y = integer(text.substr(comma + 1), 0);
            size = {static_cast<int>(std::clamp<std::int64_t>(x, 0, 65536)),
                    static_cast<int>(std::clamp<std::int64_t>(y, 0, 65536))};
        }
    const auto valid = [](int edge) { return edge >= 256 && edge <= 4096 && edge % 256 == 0; };
    if (!valid(size.first) || !valid(size.second))
        bad("a region cannot be " + std::to_string(size.first) + 'x' + std::to_string(size.second) +
            " m; each side is a multiple of 256, up to 4096");
    return size;
}

std::unique_ptr<terrain::Heightmap> terrain_of(const ArchiveEntry& entry, int size_x, int size_y,
                                               Report& report) {
    const auto width = static_cast<std::size_t>(size_x), height = static_cast<std::size_t>(size_y);
    auto map = std::make_unique<terrain::Heightmap>(width, height);
    const bool floats = entry.name.ends_with(".r32");
    // .r32 is one float a metre, from the south-west corner. .raw is Second
    // Life's thirteen bytes a metre from the north-west, whose first two are the
    // height and a multiplier in 128ths.
    if (entry.data.size() != width * height * (floats ? 4 : 13))
        bad("the archive's terrain is not " + std::to_string(size_x) + 'x' + std::to_string(size_y) +
            " m; give the region's real size with --size, or leave the ground out with --no-terrain");
    std::size_t clamped = 0;
    for (std::size_t y = 0; y < height; ++y)
        for (std::size_t x = 0; x < width; ++x) {
            float value{};
            if (floats) {
                std::uint32_t bits = 0;
                const auto at = (y * width + x) * 4;
                for (std::size_t index = 0; index < 4; ++index)
                    bits |= std::to_integer<std::uint32_t>(entry.data[at + index]) << (8 * index);
                value = std::bit_cast<float>(bits);
                if (!std::isfinite(value)) bad("the archive's terrain has a height that is not a number");
            } else {
                const auto at = ((height - 1 - y) * width + x) * 13;
                value = static_cast<float>(std::to_integer<int>(entry.data[at]) *
                                           std::to_integer<int>(entry.data[at + 1])) / 128.0F;
            }
            const auto fitted = std::clamp(value, 0.0F, 4096.0F);
            if (fitted != value) ++clamped;
            (*map)[y * width + x] = fitted;
        }
    if (clamped != 0) report.adjusted["a ground height brought between 0 and 4096 m"] += clamped;
    return map;
}

// "<x, y, z>" in one element, or X, Y and Z in three.
parcel::Vector3 parcel_vector(const XmlNode& land, std::string_view name) {
    const auto* node = land.find(name);
    if (!node) return {};
    if (node->find("X")) {
        const auto value = vector_of(node);
        return {static_cast<float>(value.x), static_cast<float>(value.y), static_cast<float>(value.z)};
    }
    auto text = trim(node->text);
    if (text.empty()) return {};
    if (text.front() == '<') text.remove_prefix(1);
    if (!text.empty() && text.back() == '>') text.remove_suffix(1);
    std::array<float, 3> value{};
    for (auto& part : value) {
        const auto comma = text.find(',');
        part = static_cast<float>(real(text.substr(0, comma), 0));
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
    }
    return {value[0], value[1], value[2]};
}

std::int32_t int32_of(const XmlNode& node, std::string_view name, std::int32_t low = 0) {
    return static_cast<std::int32_t>(
        std::clamp<std::int64_t>(integer(text_of(node, name), low), low, 0x7FFFFFFF));
}

parcel::Parcel parcel_of(const XmlNode& land, Converter& converter, std::size_t bitmap_bytes) {
    if (land.name != "LandData") bad("it is not a parcel");
    parcel::Parcel result;
    const auto original = id_of(land, "GlobalID");
    result.global_id = viewer::random_uuid();
    result.name = label(text_of(land, "Name"), maximum_name);
    result.description = label(text_of(land, "Description"), maximum_name);
    result.owner_id = converter.options.owner_id;
    auto flags = static_cast<std::uint32_t>(integer(text_of(land, "Flags"), parcel::default_parcel_flags));
    // A sale and a pass name a price in the old grid's money, and a sale may be
    // to one person who is not here: kept, it would be an offer to everybody.
    constexpr std::uint32_t offers = parcel::flag_for_sale | parcel::flag_for_sale_objects |
        parcel::flag_sell_parcel_objects | parcel::flag_use_pass_list;
    if ((flags & offers) != 0) converter.drop("a parcel's sale or paid passes");
    result.flags = flags & ~offers;
    if (person_of(land, "GroupID") != no_id) converter.drop("a parcel's group");
    result.category = static_cast<std::int8_t>(std::clamp(int32_of(land, "Category"), 0, 127));
    const auto picture = id_of(land, "SnapshotID"), media = id_of(land, "MediaID");
    if (picture != no_id) result.snapshot_id = converter.asset(picture);
    if (media != no_id) result.media_id = converter.asset(media);
    result.media_url = label(text_of(land, "MediaURL"), maximum_url);
    result.music_url = label(text_of(land, "MusicURL"), maximum_url);
    const auto scale = lower(trim(text_of(land, "MediaAutoScale")));
    result.media_auto_scale = !scale.empty() && scale != "0" && scale != "false";
    result.user_location = parcel_vector(land, "UserLocation");
    result.user_look_at = parcel_vector(land, "UserLookAt");
    result.other_clean_time = int32_of(land, "OtherCleanTime");
    result.claim_date = int32_of(land, "ClaimDate");
    result.landing_type = static_cast<std::uint8_t>(
        std::clamp(integer(text_of(land, "LandingType"), 2), std::int64_t{0}, std::int64_t{2}));
    const auto bitmap = binary_of(land, "Bitmap");
    if (bitmap.size() != bitmap_bytes)
        bad("the archive's parcels are not this region's size; leave them out with --no-parcels");
    for (const auto byte : bitmap) result.bitmap.push_back(std::to_integer<std::uint8_t>(byte));
    if (const auto* list = land.find("ParcelAccessList"))
        for (const auto& entry : list->children) {
            const auto agent = converter.person(person_of(entry, "AgentID"));
            if (agent == no_id) {
                converter.drop("a parcel's access or ban entry for somebody unknown here");
                continue;
            }
            // Newer archives write a date for an entry that expires; it is kept
            // without one, as the older ones have it.
            const auto kind = lower(trim(text_of(entry, "AccessList")));
            const auto access = kind == "ban" || kind == "2" ? parcel::access_ban : parcel::access_allowed;
            result.access.push_back({agent, 0, access});
        }
    converter.provenance += (converter.provenance.empty() ? "\n" : ",\n") + std::string("{\"parcel\":") +
        json_string(result.global_id) + ",\"was\":" + json_string(original) + ",\"owner\":" +
        json_string(person_of(land, "OwnerID")) + ",\"group\":" + json_string(person_of(land, "GroupID")) + '}';
    return result;
}

// Every piece of ground ends up in one parcel: the first that claims it, or a
// new one of the owner's where none does.
void settle_parcels(std::vector<parcel::Parcel>& parcels, int cells_x, int cells_y,
                    const std::string& owner, Report& report) {
    std::vector<std::uint8_t> taken(parcels.front().bitmap.size());
    std::size_t overlaps = 0;
    for (auto& parcel : parcels)
        for (std::size_t index = 0; index < taken.size(); ++index) {
            overlaps += static_cast<std::size_t>(std::popcount(
                static_cast<unsigned>(parcel.bitmap[index] & taken[index])));
            parcel.bitmap[index] = static_cast<std::uint8_t>(parcel.bitmap[index] & ~taken[index]);
            taken[index] |= parcel.bitmap[index];
        }
    if (overlaps != 0) report.adjusted["a 4 m square claimed by two parcels given to the first"] += overlaps;
    std::erase_if(parcels, [](const auto& parcel) {
        return std::all_of(parcel.bitmap.begin(), parcel.bitmap.end(), [](auto byte) { return byte == 0; });
    });
    auto rest = parcel::ParcelSet::full_bitmap(cells_x, cells_y);
    bool any = false;
    for (std::size_t index = 0; index < rest.size(); ++index) {
        rest[index] = static_cast<std::uint8_t>(rest[index] & ~taken[index]);
        any = any || rest[index] != 0;
    }
    if (any) {
        parcel::Parcel spare;
        spare.global_id = viewer::random_uuid();
        spare.owner_id = owner;
        spare.bitmap = std::move(rest);
        parcels.push_back(std::move(spare));
        ++report.adjusted["a parcel made for ground no parcel covered"];
    }
    std::int32_t next = parcel::first_local_id;
    for (auto& parcel : parcels) parcel.local_id = next++;
}

void settings_of(const XmlNode& root, Converter& converter, Plan& plan) {
    if (root.name != "RegionSettings") bad("the region settings are malformed");
    if (const auto* ground = root.find("GroundTextures")) {
        terrain::Settings layers;
        // Textures every region package carries, which archives name as defaults.
        static const std::set<std::string> packaged{
            "b8d3965a-ad78-bf43-699b-bff8eca6c975", "abb783e6-3e93-26c0-248a-247666855da3",
            "179cdabd-398a-9b6b-1391-4dc333ba321f", "beb169c7-11ea-fff2-efe5-0f24dc881df2"};
        for (std::size_t index = 0; index < 4; ++index) {
            const auto id = id_of(*ground, "Texture" + std::to_string(index + 1));
            if (const auto held = converter.assets.find(id); held != converter.assets.end())
                layers.assets[index] = held->second;
            else if (packaged.contains(id))
                layers.assets[index] = id;
            else if (id != no_id)
                converter.adjust("a ground texture the archive does not hold replaced with the default");
        }
        constexpr std::array<std::string_view, 4> corners{"SW", "NW", "SE", "NE"};
        for (std::size_t index = 0; index < 4; ++index) {
            layers.start[index] = static_cast<float>(real(
                text_of(*ground, "ElevationLow" + std::string(corners[index])), layers.start[index]));
            layers.range[index] = static_cast<float>(real(
                text_of(*ground, "ElevationHigh" + std::string(corners[index])), layers.range[index]));
        }
        plan.layers = layers;
    }
    if (const auto* ground = root.find("Terrain")) {
        storage::RegionStorage::RegionSettings settings;
        settings.water_height = std::clamp(real(text_of(*ground, "WaterHeight"), 20.0), 0.0, 4096.0);
        settings.terrain_raise = std::clamp(real(text_of(*ground, "TerrainRaiseLimit"), 100.0), 0.0, 4096.0);
        settings.terrain_lower = std::clamp(real(text_of(*ground, "TerrainLowerLimit"), -100.0), -4096.0, 0.0);
        settings.use_estate_sun = !ground->find("UseEstateSun") || boolean(text_of(*ground, "UseEstateSun"));
        settings.fixed_sun = boolean(text_of(*ground, "FixedSun"));
        settings.sun_hour = std::clamp(real(text_of(*ground, "SunPosition"), 0.0), 0.0, 30.0);
        plan.settings = settings;
    }
    if (root.find("General")) converter.drop("region rules (damage, resale, pushing, agent limit, maturity)");
    if (root.find("Telehub")) converter.drop("telehub");
}

// Halcyon's list of the people an archive names: "uuid name" to a line.
constexpr std::string_view people_file = "userlist.txt";

void name_people(std::string_view text, std::map<std::string, Creator>& creators) {
    while (!text.empty()) {
        const auto end = (std::min)(text.find('\n'), text.size());
        const auto line = trim(text.substr(0, end));
        text.remove_prefix((std::min)(end + 1, text.size()));
        if (line.size() < 38) continue;
        const auto id = uuid(line.substr(0, 36));
        if (!id) continue;
        if (const auto found = creators.find(*id); found != creators.end())
            found->second.name = label(trim(line.substr(36)), maximum_name);
    }
}

} // namespace

std::string creators_json(const std::filesystem::path& archive, const Report& report) {
    std::string list;
    for (const auto& [id, creator] : report.creators)
        list += (list.empty() ? "\n{\"id\":" : ",\n{\"id\":") + json_string(id) + ",\"name\":" +
            json_string(creator.name) + ",\"creatorData\":" + json_string(creator.creator_data) +
            ",\"things\":" + std::to_string(creator.things) + '}';
    return "{\"archive\":" + json_string(archive.filename().string()) + ",\"creators\":[" + list + "]}\n";
}

Plan read_oar(const std::filesystem::path& archive, const Options& options) {
    if (const auto owner = uuid(options.owner_id); !owner || *owner == no_id || *owner != options.owner_id)
        bad("the owner must be a user's UUID, in lower case");
    Plan plan;
    auto& report = plan.report;
    auto files = read_files(archive, options, report);

    std::optional<XmlNode> control;
    for (const auto& entry : files.held)
        if (entry.name == "archive.xml") control = parse_xml(as_text(entry.data));
    if (!control) bad("there is no archive.xml, so this is not a region archive");
    if (control->name != "archive") bad("archive.xml is not a region archive's");
    if (std::any_of(files.held.begin(), files.held.end(),
                    [](const auto& entry) { return entry.name.starts_with("inventory/"); }))
        bad("this is an inventory archive (IAR), not a region archive");
    const XmlNode* information = nullptr;
    const auto root = region_root(files, &*control, options, information);
    std::tie(plan.size_x, plan.size_y) = region_size(options, information);

    std::unordered_map<std::string, std::string> asset_ids;
    Converter converter{options, report, asset_ids, {}};

    // Every asset's id is settled before anything is converted, since they name
    // each other. One whose bytes are kept takes an id from those bytes, so two
    // archives with the same texture agree. One that is rewritten also depends
    // on everything that decides how, so an id never stands for two contents.
    std::string recipe = std::string(conversion_version) + '|' + options.owner_id;
    for (const auto& [theirs, ours] : options.people) recipe += '|' + theirs + '=' + ours;
    for (const auto& known : options.creators) recipe += '|' + known;
    std::vector<std::string> names;
    for (const auto& asset : files.assets) names.push_back(asset.original_id + asset.sha256);
    std::sort(names.begin(), names.end());
    for (const auto& name : names) recipe += '|' + name;
    const auto recipe_id = derived_id(recipe);
    for (const auto& asset : files.assets)
        asset_ids[asset.original_id] = derived_id(
            asset.original_id + asset.sha256 + (names_assets(asset.type) ? recipe_id : std::string{}));

    const auto object_asset = [&](Converter& with, const Files::Asset& asset) {
        const auto new_id = [&](const std::string& id) {
            return derived_id("in|" + recipe_id + asset.original_id + id);
        };
        const auto text = as_text(asset.content);
        if (trim(text).empty() || (trim(text).front() != '<' && !text.starts_with("\xEF\xBB\xBF")))
            bad("it is in Halcyon's binary form, which is not supported");
        const auto parts = with.linkset_of(parse_xml(text), new_id);
        std::vector<const scene::Entity*> children;
        for (std::size_t index = 1; index < parts.size(); ++index) children.push_back(&parts[index]);
        const auto written = asset::serialize_linkset_asset(parts.front(), children);
        const auto bytes = std::as_bytes(std::span(written.data(), written.size()));
        if (!asset::parse_linkset_asset(bytes)) bad("it is larger than an object in inventory can be");
        return std::vector<std::byte>(bytes.begin(), bytes.end());
    };
    // Objects that cannot be converted go first, so that nothing is left naming
    // them. Whether one can does not depend on the others.
    std::erase_if(files.assets, [&](const Files::Asset& asset) {
        if (asset.type != asset_object) return false;
        Report ignored;
        Converter trial{options, ignored, asset_ids, {}};
        try {
            static_cast<void>(object_asset(trial, asset));
            return false;
        } catch (const std::exception& error) {
            report.skipped.push_back("object in contents, asset " + asset.original_id + ": " + error.what());
            asset_ids.erase(asset.original_id);
            return true;
        }
    });
    std::string asset_provenance;
    for (auto& asset : files.assets) {
        PlannedAsset planned;
        planned.original_id = asset.original_id;
        planned.id = asset_ids.at(asset.original_id);
        planned.type = asset.type;
        if (names_assets(asset.type)) {
            if (asset.type == asset_object) {
                // The prims and items inside are not counted as the region's.
                Report inside;
                Converter within{options, inside, asset_ids, {}};
                planned.content = object_asset(within, asset);
                converter.provenance += (converter.provenance.empty() || within.provenance.empty() ? "" : ",") +
                    within.provenance;
                absorb(report, inside, false);
            } else {
                planned.content = converter.rewrite_text(std::move(asset.content));
            }
            planned.sha256 = crypto::sha256_hex(planned.content);
        } else {
            planned.entry = asset.entry;
            planned.sha256 = asset.sha256;
        }
        if (asset.type == asset_landmark) converter.adjust("a landmark still points at the old grid");
        asset_provenance += (asset_provenance.empty() ? "\n" : ",\n") + std::string("{\"asset\":") +
            json_string(planned.id) + ",\"was\":" + json_string(asset.original_id) + '}';
        plan.assets.push_back(std::move(planned));
    }
    report.assets = plan.assets.size();

    const auto fresh_id = [](const std::string&) { return viewer::random_uuid(); };
    const ArchiveEntry* terrain_file = nullptr;
    for (auto& entry : files.held) {
        if (!root.empty() && !entry.name.starts_with(root)) continue;
        const auto name = std::string_view(entry.name).substr(root.size());
        if (name.starts_with("objects/") && name.ends_with(".xml")) {
            Report told;
            Converter one{options, told, asset_ids, {}};
            try {
                const auto parts = one.linkset_of(parse_xml(as_text(entry.data)), fresh_id);
                const auto& at = parts.front().position;
                if (at.x < 0.0 || at.y < 0.0 || at.x >= plan.size_x || at.y >= plan.size_y)
                    bad("it stands outside the region, at " + std::to_string(at.x) + ", " +
                        std::to_string(at.y));
                const auto first = plan.entities.size() + 1;
                for (auto part : parts) {
                    part.id = plan.entities.size() + 1;
                    if (part.id != first) part.parent_id = first;
                    plan.entities.push_back(std::move(part));
                }
                absorb(report, told, true);
                converter.provenance += (converter.provenance.empty() ? "" : ",") + one.provenance;
            } catch (const std::exception& error) {
                report.skipped.push_back("object " + label(name.substr(8), 200) + ": " + error.what());
            }
            entry.data = {};
        } else if (name.starts_with("terrains/")) {
            if (name.ends_with(".r32") || (name.ends_with(".raw") && !terrain_file)) terrain_file = &entry;
        } else if (name.starts_with("landdata/") && name.ends_with(".xml")) {
            if (options.merge || !options.parcels) continue;
            const auto cells = static_cast<std::size_t>(plan.size_x / 4) *
                static_cast<std::size_t>(plan.size_y / 4);
            // A region stores a parcel's outline in at most this much.
            if (cells / 8 > 65535) {
                report.skipped.push_back("parcel " + label(name, 200) + ": the region is too large to store it");
                continue;
            }
            plan.parcels.push_back(parcel_of(parse_xml(as_text(entry.data)), converter, cells / 8));
        } else if (name.starts_with("settings/") && name.ends_with(".xml")) {
            if (!options.merge && options.settings)
                settings_of(parse_xml(as_text(entry.data)), converter, plan);
        } else if (name != "archive.xml" && name != people_file) {
            report.skipped.push_back("file " + label(entry.name, 200) + ": not a part this tool reads");
        }
    }
    for (const auto& entry : files.held)
        if (entry.name == people_file) name_people(as_text(entry.data), report.creators);
    if (!plan.parcels.empty())
        settle_parcels(plan.parcels, plan.size_x / 4, plan.size_y / 4, options.owner_id, report);
    report.parcels = plan.parcels.size();
    if (terrain_file && !options.merge && options.terrain)
        plan.terrain = terrain_of(*terrain_file, plan.size_x, plan.size_y, report);

    plan.provenance = "{\"archive\":" + json_string(archive.filename().string()) + ",\"owner\":" +
        json_string(options.owner_id) + ",\"things\":[" + converter.provenance + "],\"assets\":[" +
        asset_provenance + "]}\n";
    return plan;
}

} // namespace homeworldz::oar
