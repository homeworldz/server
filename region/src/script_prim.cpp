#include "homeworldz/script_prim.h"

#include "homeworldz/extra_params.h"
#include "homeworldz/mesh_publish.h"
#include "homeworldz/texture_entry.h"
#include "homeworldz/viewer_protocol.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace homeworldz::region {
namespace {

using script::Type;
using script::Value;
namespace te = texture_entry;

constexpr double two_pi = 6.283185307179586;

// The shapes a prim's curves spell, numbered as PRIM_TYPE numbers them.
enum Shape { box, cylinder, prism, sphere, torus, tube, ring, sculpt };

Shape shape_of(const scene::Entity& prim) {
    if (prim.sculpt_type != 0 || !prim.sculpt_id.empty()) return sculpt;
    const auto profile = prim.profile_curve & 0x0F;
    if ((prim.path_curve & 0xF0) == scene::path_line || scene::is_flexible(prim)) {
        if (profile == 0) return cylinder;
        if (profile == 3) return prism;
        return box;
    }
    if (profile == 5) return sphere;
    if (profile == 0) return torus;
    if (profile == 3) return ring;
    return tube;
}

// A texture entry with every field there to edit, on its proper default.
te::Entry entry_of(const scene::Entity& prim) {
    auto entry = te::parse(prim.texture_entry);
    if (!entry || !(*entry)[te::texture].present)
        entry = te::parse(mesh::blank_prim_texture_entry());
    if (!entry) entry.emplace();
    for (std::size_t field = 0; field < te::field_count; ++field) {
        auto& values = (*entry)[field];
        if (values.present && values.fallback.size() == te::field_widths[field]) continue;
        values.fallback.assign(te::field_widths[field], std::byte{});
        if (field == te::scale_s || field == te::scale_t) {
            const float one = 1.0F;
            std::memcpy(values.fallback.data(), &one, sizeof one);
        }
        values.present = true;
    }
    return *entry;
}

bool face_exists(const scene::Entity& prim, std::int32_t face) {
    return face == all_sides || (face >= 0 && face < prim_face_count(prim));
}

// Change one face's value for a field, or with ALL_SIDES every value the
// field holds, so that what else each face says in the same bytes is kept.
template <typename Modify>
void edit(te::Entry& entry, te::Field field, std::int32_t face, Modify&& modify) {
    auto& values = entry[field];
    if (face == all_sides) {
        modify(values.fallback);
        for (auto& [mask, value] : values.exceptions) {
            static_cast<void>(mask);
            modify(value);
        }
        return;
    }
    auto value = te::face_value(entry, field, static_cast<unsigned>(face));
    modify(value);
    te::set_face(entry, field, static_cast<unsigned>(face), value);
}

float read_float(const std::vector<std::byte>& bytes) {
    float value = 0.0F;
    if (bytes.size() == sizeof value) std::memcpy(&value, bytes.data(), sizeof value);
    return value;
}
void write_float(std::vector<std::byte>& bytes, double value) {
    const auto narrow = static_cast<float>(value);
    bytes.resize(sizeof narrow);
    std::memcpy(bytes.data(), &narrow, sizeof narrow);
}
std::int16_t read_short(const std::vector<std::byte>& bytes) {
    std::int16_t value = 0;
    if (bytes.size() == sizeof value) std::memcpy(&value, bytes.data(), sizeof value);
    return value;
}
void write_short(std::vector<std::byte>& bytes, double value) {
    const auto whole = static_cast<std::int16_t>(std::lround((std::clamp)(value, -32767.0, 32767.0)));
    bytes.resize(sizeof whole);
    std::memcpy(bytes.data(), &whole, sizeof whole);
}
std::uint8_t byte_of(const std::vector<std::byte>& bytes, std::size_t at = 0) {
    return at < bytes.size() ? static_cast<std::uint8_t>(bytes[at]) : std::uint8_t{};
}
std::uint8_t unit_byte(double value) {
    return static_cast<std::uint8_t>(std::lround((std::clamp)(value, 0.0, 1.0) * 255.0));
}

double num(const Value& value) {
    return value.type == Type::Integer ? static_cast<double>(value.integer) : value.number();
}
bool is_number(const Value& value) { return value.type == Type::Integer || value.type == Type::Float; }
bool is_vector(const Value& value) { return value.type == Type::Vector; }
bool is_rotation(const Value& value) { return value.type == Type::Rotation; }

// A script's rotation as an entity keeps one: the imaginary part, with the
// real part implied non-negative.
scene::Vector3 stored_rotation(const Value& value) {
    const double length = std::sqrt(value.components[0] * value.components[0] +
        value.components[1] * value.components[1] + value.components[2] * value.components[2] +
        value.components[3] * value.components[3]);
    if (length < 1e-9) return {};
    const double scale = (value.components[3] < 0.0 ? -1.0 : 1.0) / length;
    return {value.components[0] * scale, value.components[1] * scale, value.components[2] * scale};
}
Value script_rotation(const scene::Vector3& rotation) {
    const double w2 = 1.0 - (rotation.x * rotation.x + rotation.y * rotation.y + rotation.z * rotation.z);
    return Value::make_rotation(rotation.x, rotation.y, rotation.z, w2 > 0.0 ? std::sqrt(w2) : 0.0);
}
Value script_vector(const scene::Vector3& vector) {
    return Value::make_vector(vector.x, vector.y, vector.z);
}

// The signed hundredths a shape byte holds.
std::uint8_t hundredths(double value, double low = -1.0, double high = 1.0) {
    return static_cast<std::uint8_t>(
        static_cast<std::int8_t>(std::lround((std::clamp)(value, low, high) * 100.0)));
}
double from_hundredths(std::uint8_t value) { return static_cast<std::int8_t>(value) / 100.0; }
std::uint16_t cut_units(double value) {
    return static_cast<std::uint16_t>(std::lround((std::clamp)(value, 0.0, 1.0) * 50000.0));
}

} // namespace

std::int32_t prim_face_count(const scene::Entity& prim) {
    const bool profile_cut = prim.profile_begin != 0 || prim.profile_end != 0;
    const bool path_cut = prim.path_begin != 0 || prim.path_end != 0;
    const std::int32_t hollow = prim.profile_hollow != 0 ? 1 : 0;
    switch (shape_of(prim)) {
    case box: return 6 + (profile_cut ? 2 : 0) + hollow;
    case cylinder: return 3 + (profile_cut ? 2 : 0) + hollow;
    case prism: return 5 + (profile_cut ? 2 : 0) + hollow;
    case sphere: return 1 + (path_cut ? 2 : 0) + (profile_cut ? 2 : 0) + hollow;
    case torus: return 1 + (path_cut ? 2 : 0) + (profile_cut ? 2 : 0) + hollow;
    case tube: return 4 + (path_cut ? 2 : 0) + (profile_cut ? 2 : 0) + hollow;
    case ring: return 3 + (path_cut ? 2 : 0) + (profile_cut ? 2 : 0) + hollow;
    case sculpt: return prim.sculpt_type == 5 ? 8 : 1;
    }
    return 1;
}

FaceColor face_color(const scene::Entity& prim, std::int32_t face) {
    const auto entry = entry_of(prim);
    const auto one = [&](std::int32_t at) {
        const auto bytes = te::face_value(entry, te::colour, static_cast<unsigned>(at));
        return FaceColor{(255 - byte_of(bytes, 0)) / 255.0, (255 - byte_of(bytes, 1)) / 255.0,
                         (255 - byte_of(bytes, 2)) / 255.0, (255 - byte_of(bytes, 3)) / 255.0};
    };
    if (face != all_sides) return face_exists(prim, face) ? one(face) : FaceColor{0, 0, 0, 0};
    const auto count = prim_face_count(prim);
    FaceColor sum{0, 0, 0, 0};
    for (std::int32_t at = 0; at < count; ++at) {
        const auto colour = one(at);
        sum.red += colour.red;
        sum.green += colour.green;
        sum.blue += colour.blue;
        sum.alpha += colour.alpha;
    }
    return {sum.red / count, sum.green / count, sum.blue / count, sum.alpha / count};
}

bool set_face_color(scene::Entity& prim, std::int32_t face,
                    const std::optional<std::array<double, 3>>& rgb,
                    const std::optional<double>& alpha) {
    if (!face_exists(prim, face)) return false;
    auto entry = entry_of(prim);
    edit(entry, te::colour, face, [&](std::vector<std::byte>& bytes) {
        bytes.resize(4);
        if (rgb)
            for (std::size_t at = 0; at < 3; ++at)
                bytes[at] = static_cast<std::byte>(255 - unit_byte((*rgb)[at]));
        if (alpha) bytes[3] = static_cast<std::byte>(255 - unit_byte(*alpha));
    });
    auto encoded = te::encode(entry);
    if (encoded == prim.texture_entry) return false;
    prim.texture_entry = std::move(encoded);
    return true;
}

std::string face_texture(const scene::Entity& prim, std::int32_t face) {
    if (!face_exists(prim, face)) return {};
    const auto entry = entry_of(prim);
    const auto bytes = te::face_value(entry, te::texture, face == all_sides ? 0u : static_cast<unsigned>(face));
    viewer::Uuid id{};
    if (bytes.size() == id.size()) std::memcpy(id.data(), bytes.data(), id.size());
    return viewer::format_uuid(id);
}

bool set_face_texture(scene::Entity& prim, std::int32_t face, std::string_view texture_id) {
    const auto id = viewer::parse_uuid(texture_id);
    if (!id || !face_exists(prim, face)) return false;
    auto entry = entry_of(prim);
    edit(entry, te::texture, face, [&](std::vector<std::byte>& bytes) {
        bytes.resize(id->size());
        std::memcpy(bytes.data(), id->data(), id->size());
    });
    auto encoded = te::encode(entry);
    if (encoded == prim.texture_entry) return false;
    prim.texture_entry = std::move(encoded);
    return true;
}

FaceMapping face_mapping(const scene::Entity& prim, std::int32_t face) {
    if (!face_exists(prim, face)) return {};
    const auto entry = entry_of(prim);
    const auto at = face == all_sides ? 0u : static_cast<unsigned>(face);
    return {read_float(te::face_value(entry, te::scale_s, at)),
            read_float(te::face_value(entry, te::scale_t, at)),
            read_short(te::face_value(entry, te::offset_s, at)) / 32767.0,
            read_short(te::face_value(entry, te::offset_t, at)) / 32767.0,
            read_short(te::face_value(entry, te::rotation, at)) / 32768.0 * two_pi};
}

bool set_face_mapping(scene::Entity& prim, std::int32_t face,
                      const std::optional<std::array<double, 2>>& scale,
                      const std::optional<std::array<double, 2>>& offset,
                      const std::optional<double>& rotation) {
    if (!face_exists(prim, face)) return false;
    auto entry = entry_of(prim);
    if (scale) {
        edit(entry, te::scale_s, face, [&](std::vector<std::byte>& bytes) { write_float(bytes, (*scale)[0]); });
        edit(entry, te::scale_t, face, [&](std::vector<std::byte>& bytes) { write_float(bytes, (*scale)[1]); });
    }
    if (offset) {
        edit(entry, te::offset_s, face,
             [&](std::vector<std::byte>& bytes) { write_short(bytes, (*offset)[0] * 32767.0); });
        edit(entry, te::offset_t, face,
             [&](std::vector<std::byte>& bytes) { write_short(bytes, (*offset)[1] * 32767.0); });
    }
    if (rotation)
        edit(entry, te::rotation, face, [&](std::vector<std::byte>& bytes) {
            write_short(bytes, std::fmod(*rotation, two_pi) / two_pi * 32768.0);
        });
    auto encoded = te::encode(entry);
    if (encoded == prim.texture_entry) return false;
    prim.texture_entry = std::move(encoded);
    return true;
}

namespace {

// The rule numbers of llSetPrimitiveParams.
enum Rule : std::int32_t {
    rule_type_legacy = 1, rule_material = 2, rule_physics = 3, rule_temp_on_rez = 4,
    rule_phantom = 5, rule_position = 6, rule_size = 7, rule_rotation = 8, rule_type = 9,
    rule_texture = 17, rule_color = 18, rule_bump_shiny = 19, rule_fullbright = 20,
    rule_flexible = 21, rule_texgen = 22, rule_point_light = 23, rule_cast_shadows = 24,
    rule_glow = 25, rule_text = 26, rule_name = 27, rule_desc = 28, rule_rot_local = 29,
    rule_physics_shape_type = 30, rule_omega = 32, rule_pos_local = 33, rule_link_target = 34,
    rule_slice = 35, rule_specular = 36, rule_normal = 37, rule_alpha_mode = 38,
    rule_allow_unsit = 39, rule_scripted_sit_only = 40, rule_sit_target = 41,
    rule_projector = 42, rule_click_action = 43, rule_reflection_probe = 44,
};

// How many values follow a rule the region reads past without keeping.
int passed_over(std::int32_t rule) {
    switch (rule) {
    case rule_cast_shadows: return 1;
    case rule_specular: return 8;
    case rule_normal: return 5;
    case rule_alpha_mode: return 3;
    case rule_allow_unsit: return 1;
    case rule_scripted_sit_only: return 1;
    case rule_projector: return 4;
    case rule_reflection_probe: return 4;
    default: return -1;
    }
}

// PRIM_TYPE's values for a shape, written into the prim's curves.
bool set_shape(scene::Entity& prim, const std::vector<Value>& rules, std::size_t& at) {
    if (at >= rules.size() || rules[at].type != Type::Integer) return false;
    const auto shape = rules[at++].integer;
    const auto take = [&](bool (*is)(const Value&)) -> const Value* {
        if (at >= rules.size() || !is(rules[at])) return nullptr;
        return &rules[at++];
    };
    const auto is_whole = [](const Value& value) { return value.type == Type::Integer; };
    const auto is_text = [](const Value& value) { return value.is_text(); };
    if (shape == sculpt) {
        const auto* map = take(is_text);
        const auto* kind = take(is_whole);
        if (!map || !kind) return false;
        // A sculpt map names an asset the region would have to resolve; the
        // shape is left as it is rather than half changed.
        return true;
    }
    if (shape < box || shape > ring) return false;
    const auto* hole = take(is_whole);
    const auto* cut = take(is_vector);
    const auto* hollow = take(is_number);
    const auto* twist = take(is_vector);
    if (!hole || !cut || !hollow || !twist) return false;
    scene::Entity next = prim;
    next.sculpt_id.clear();
    next.sculpt_type = 0;
    const double cut_begin = (std::clamp)(cut->components[0], 0.0, 0.98);
    const double cut_end = (std::clamp)(cut->components[1], cut_begin + 0.02, 1.0);
    next.profile_hollow = cut_units((std::clamp)(num(*hollow), 0.0, 0.99));
    next.path_twist_begin = hundredths(twist->components[0]);
    next.path_twist = hundredths(twist->components[1]);
    next.path_begin = next.path_end = 0;
    next.profile_begin = next.profile_end = 0;
    next.path_scale_x = next.path_scale_y = 100;
    next.path_shear_x = next.path_shear_y = 0;
    next.path_taper_x = next.path_taper_y = 0;
    next.path_radius_offset = next.path_skew = 0;
    next.path_revolutions = 0;
    const auto hole_bits = static_cast<std::uint8_t>(hole->integer & 0xF0);
    if (shape <= prism) {
        const auto* top_size = take(is_vector);
        const auto* top_shear = take(is_vector);
        if (!top_size || !top_shear) return false;
        next.path_curve = scene::is_flexible(prim) ? scene::path_flexible : scene::path_line;
        next.profile_curve = static_cast<std::uint8_t>(
            hole_bits | (shape == box ? 1 : shape == cylinder ? 0 : 3));
        next.profile_begin = cut_units(cut_begin);
        next.profile_end = cut_units(1.0 - cut_end);
        next.path_scale_x = static_cast<std::uint8_t>(
            std::lround(100.0 * (2.0 - (std::clamp)(top_size->components[0], 0.0, 2.0))));
        next.path_scale_y = static_cast<std::uint8_t>(
            std::lround(100.0 * (2.0 - (std::clamp)(top_size->components[1], 0.0, 2.0))));
        next.path_shear_x = hundredths(top_shear->components[0], -0.5, 0.5);
        next.path_shear_y = hundredths(top_shear->components[1], -0.5, 0.5);
    } else if (shape == sphere) {
        const auto* dimple = take(is_vector);
        if (!dimple) return false;
        next.path_curve = 0x20;
        next.profile_curve = static_cast<std::uint8_t>(hole_bits | 5);
        next.path_begin = cut_units(cut_begin);
        next.path_end = cut_units(1.0 - cut_end);
        const double dimple_begin = (std::clamp)(dimple->components[0], 0.0, 0.98);
        const double dimple_end = (std::clamp)(dimple->components[1], dimple_begin + 0.02, 1.0);
        next.profile_begin = cut_units(dimple_begin);
        next.profile_end = cut_units(1.0 - dimple_end);
    } else {
        const auto* hole_size = take(is_vector);
        const auto* top_shear = take(is_vector);
        const auto* advanced_cut = take(is_vector);
        const auto* taper = take(is_vector);
        const auto* revolutions = take(is_number);
        const auto* radius_offset = take(is_number);
        const auto* skew = take(is_number);
        if (!hole_size || !top_shear || !advanced_cut || !taper || !revolutions || !radius_offset ||
            !skew)
            return false;
        next.path_curve = 0x20;
        next.profile_curve = static_cast<std::uint8_t>(
            hole_bits | (shape == torus ? 0 : shape == tube ? 1 : 3));
        next.path_begin = cut_units(cut_begin);
        next.path_end = cut_units(1.0 - cut_end);
        next.path_scale_x = static_cast<std::uint8_t>(
            std::lround(100.0 * (2.0 - (std::clamp)(hole_size->components[0], 0.05, 1.0))));
        next.path_scale_y = static_cast<std::uint8_t>(
            std::lround(100.0 * (2.0 - (std::clamp)(hole_size->components[1], 0.05, 0.5))));
        next.path_shear_x = hundredths(top_shear->components[0], -0.5, 0.5);
        next.path_shear_y = hundredths(top_shear->components[1], -0.5, 0.5);
        const double profile_begin = (std::clamp)(advanced_cut->components[0], 0.0, 0.98);
        const double profile_end = (std::clamp)(advanced_cut->components[1], profile_begin + 0.02, 1.0);
        next.profile_begin = cut_units(profile_begin);
        next.profile_end = cut_units(1.0 - profile_end);
        next.path_taper_x = hundredths(taper->components[0]);
        next.path_taper_y = hundredths(taper->components[1]);
        next.path_revolutions = static_cast<std::uint8_t>(
            std::lround(((std::clamp)(num(*revolutions), 1.0, 4.0) - 1.0) / 0.015));
        next.path_radius_offset = hundredths(num(*radius_offset));
        next.path_skew = hundredths(num(*skew), -0.95, 0.95);
    }
    prim = std::move(next);
    return true;
}

void get_shape(const scene::Entity& prim, std::vector<Value>& out) {
    const auto shape = shape_of(prim);
    out.push_back(Value::make_integer(shape));
    if (shape == sculpt) {
        out.push_back(Value::make_string(prim.sculpt_id));
        out.push_back(Value::make_integer(prim.sculpt_type));
        return;
    }
    const auto twist = Value::make_vector(from_hundredths(prim.path_twist_begin),
                                          from_hundredths(prim.path_twist), 0.0);
    const auto profile_cut = Value::make_vector(prim.profile_begin / 50000.0,
                                                1.0 - prim.profile_end / 50000.0, 0.0);
    const auto path_cut = Value::make_vector(prim.path_begin / 50000.0,
                                             1.0 - prim.path_end / 50000.0, 0.0);
    const auto shear = Value::make_vector(from_hundredths(prim.path_shear_x),
                                          from_hundredths(prim.path_shear_y), 0.0);
    const auto path_size = Value::make_vector(2.0 - prim.path_scale_x / 100.0,
                                              2.0 - prim.path_scale_y / 100.0, 0.0);
    out.push_back(Value::make_integer(prim.profile_curve & 0xF0));
    out.push_back(shape <= prism ? profile_cut : path_cut);
    out.push_back(Value::make_float(prim.profile_hollow / 50000.0));
    out.push_back(twist);
    if (shape <= prism) {
        out.push_back(path_size);
        out.push_back(shear);
    } else if (shape == sphere) {
        out.push_back(profile_cut);
    } else {
        out.push_back(path_size);
        out.push_back(shear);
        out.push_back(profile_cut);
        out.push_back(Value::make_vector(from_hundredths(prim.path_taper_x),
                                         from_hundredths(prim.path_taper_y), 0.0));
        out.push_back(Value::make_float(prim.path_revolutions * 0.015 + 1.0));
        out.push_back(Value::make_float(from_hundredths(prim.path_radius_offset)));
        out.push_back(Value::make_float(from_hundredths(prim.path_skew)));
    }
}

// A face's byte of bump, shine and full brightness, and its byte of mapping.
bool edit_face_byte(scene::Entity& prim, te::Field field, std::int32_t face, std::uint8_t keep,
                    std::uint8_t bits) {
    if (!face_exists(prim, face)) return false;
    auto entry = entry_of(prim);
    edit(entry, field, face, [&](std::vector<std::byte>& bytes) {
        bytes.resize(1);
        bytes[0] = static_cast<std::byte>((byte_of(bytes) & keep) | bits);
    });
    auto encoded = te::encode(entry);
    if (encoded == prim.texture_entry) return false;
    prim.texture_entry = std::move(encoded);
    return true;
}
std::uint8_t face_byte(const scene::Entity& prim, te::Field field, std::int32_t face) {
    return byte_of(te::face_value(entry_of(prim), field, static_cast<unsigned>(face)));
}

} // namespace

std::int32_t changed_event_bits(const scene::Entity& before, const scene::Entity& after) {
    unsigned changes = 0;
    if (before.scale.x != after.scale.x || before.scale.y != after.scale.y ||
        before.scale.z != after.scale.z)
        changes |= prim_scale_changed;
    if (before.path_curve != after.path_curve || before.profile_curve != after.profile_curve ||
        before.path_begin != after.path_begin || before.path_end != after.path_end ||
        before.path_scale_x != after.path_scale_x || before.path_scale_y != after.path_scale_y ||
        before.path_shear_x != after.path_shear_x || before.path_shear_y != after.path_shear_y ||
        before.path_twist != after.path_twist || before.path_twist_begin != after.path_twist_begin ||
        before.path_radius_offset != after.path_radius_offset ||
        before.path_taper_x != after.path_taper_x || before.path_taper_y != after.path_taper_y ||
        before.path_revolutions != after.path_revolutions || before.path_skew != after.path_skew ||
        before.profile_begin != after.profile_begin || before.profile_end != after.profile_end ||
        before.profile_hollow != after.profile_hollow || before.sculpt_id != after.sculpt_id ||
        before.sculpt_type != after.sculpt_type)
        changes |= prim_shape_changed;
    if (before.texture_entry != after.texture_entry) {
        const auto faces = (std::max)(prim_face_count(before), prim_face_count(after));
        for (std::int32_t face = 0; face < faces; ++face) {
            const auto was = face_color(before, face), is = face_color(after, face);
            if (was.red != is.red || was.green != is.green || was.blue != is.blue || was.alpha != is.alpha)
                changes |= prim_recoloured;
            const auto mapped = face_mapping(before, face), mapping = face_mapping(after, face);
            if (face_texture(before, face) != face_texture(after, face) ||
                mapped.scale_s != mapping.scale_s || mapped.scale_t != mapping.scale_t ||
                mapped.offset_s != mapping.offset_s || mapped.offset_t != mapping.offset_t ||
                mapped.rotation != mapping.rotation)
                changes |= prim_retextured;
        }
        // Shine, bumps and the rest of a face's finish are its texture's.
        if ((changes & (prim_recoloured | prim_retextured)) == 0) changes |= prim_retextured;
    }
    return changed_event_bits(changes);
}

PrimChanges set_prim_params(std::vector<scene::Entity*> targets,
                            const std::vector<Value>& rules, const PrimHost& host) {
    PrimChanges changes;
    std::size_t at = 0;
    const auto whole = [&](std::int32_t& out) {
        if (at >= rules.size() || rules[at].type != Type::Integer) return false;
        out = rules[at++].integer;
        return true;
    };
    const auto real = [&](double& out) {
        if (at >= rules.size() || !is_number(rules[at])) return false;
        out = num(rules[at++]);
        return true;
    };
    const auto vector = [&](std::array<double, 3>& out) {
        if (at >= rules.size() || !is_vector(rules[at])) return false;
        out = {rules[at].components[0], rules[at].components[1], rules[at].components[2]};
        ++at;
        return true;
    };
    const auto text = [&](std::string& out) {
        if (at >= rules.size() || !rules[at].is_text()) return false;
        out = rules[at++].str;
        return true;
    };
    while (at < rules.size()) {
        std::int32_t rule = 0;
        if (!whole(rule)) break;
        if (rule == rule_link_target) {
            std::int32_t link = 0;
            if (!whole(link)) break;
            targets = host.linked ? host.linked(link) : std::vector<scene::Entity*>{};
            continue;
        }
        if (const auto skipped = passed_over(rule); skipped >= 0) {
            if (at + static_cast<std::size_t>(skipped) > rules.size()) break;
            at += static_cast<std::size_t>(skipped);
            continue;
        }
        const std::size_t first = at;
        bool understood = true;
        // With no prim to change the values are still read, so the rules after
        // a PRIM_LINK_TARGET that named nothing keep their places.
        scene::Entity nobody;
        std::vector<scene::Entity*> each = targets;
        if (each.empty()) each.push_back(&nobody);
        for (auto* prim : each) {
            at = first;
            unsigned changed = 0;
            const auto* root = prim == &nobody || !host.root ? nullptr : host.root(*prim);
            const bool worn = prim->attachment_point != 0;
            switch (rule) {
            case rule_material: {
                std::int32_t material = 0;
                if (!(understood = whole(material))) break;
                if (material >= 0 && material <= 7 && prim->material != material) {
                    prim->material = static_cast<std::uint8_t>(material);
                    changed |= prim_changed;
                }
                break;
            }
            case rule_physics:
            case rule_phantom:
            case rule_temp_on_rez: {
                std::int32_t on = 0;
                if (!(understood = whole(on))) break;
                // These belong to the whole object; a rule aimed at a child
                // prim is the root's to keep, and only the root's script path
                // reaches it.
                if (root || worn) break;
                bool& flag = rule == rule_physics ? prim->physical
                             : rule == rule_phantom ? prim->phantom : prim->temporary;
                if (flag != (on != 0)) {
                    flag = on != 0;
                    changed |= prim_changed | prim_reshaped;
                }
                break;
            }
            case rule_physics_shape_type: {
                std::int32_t type = 0;
                if (!(understood = whole(type))) break;
                if (type >= 0 && type <= 2 && prim->physics_shape_type != type) {
                    prim->physics_shape_type = static_cast<std::uint8_t>(type);
                    changed |= prim_changed | prim_reshaped;
                }
                break;
            }
            case rule_position:
            case rule_pos_local: {
                std::array<double, 3> position{};
                if (!(understood = vector(position))) break;
                if (!std::isfinite(position[0]) || !std::isfinite(position[1]) ||
                    !std::isfinite(position[2]))
                    break;
                if (root || worn) {
                    // A child's place is in its root's frame, and a worn
                    // object's from where it is attached.
                    const scene::Vector3 local{(std::clamp)(position[0], -64.0, 64.0),
                        (std::clamp)(position[1], -64.0, 64.0), (std::clamp)(position[2], -64.0, 64.0)};
                    prim->local_position = local;
                    if (root) scene::update_linked_world_transform(*prim, *root);
                    changed |= prim_changed | prim_reshaped;
                } else if (!prim->physical) {
                    const scene::Vector3 to{(std::clamp)(position[0], 0.0, host.region_size_x),
                                            (std::clamp)(position[1], 0.0, host.region_size_y),
                                            (std::clamp)(position[2], -64.0, 4096.0)};
                    if (host.admits && !host.admits(*prim, to)) break;
                    prim->position = to;
                    changed |= prim_changed | prim_reshaped | prim_reframed;
                }
                break;
            }
            case rule_rotation:
            case rule_rot_local: {
                if (at >= rules.size() || !is_rotation(rules[at])) {
                    understood = false;
                    break;
                }
                const auto rotation = stored_rotation(rules[at++]);
                if (root) {
                    // PRIM_ROTATION on a child prim carries Second Life's old
                    // fault, which scripts are written around: the rotation
                    // is taken as local and the root's is applied to it.
                    prim->local_rotation = rule == rule_rot_local
                        ? rotation : scene::multiply_rotations(root->rotation, rotation);
                    scene::update_linked_world_transform(*prim, *root);
                    changed |= prim_changed | prim_reshaped;
                } else if (worn) {
                    prim->local_rotation = rotation;
                    changed |= prim_changed;
                } else if (!prim->physical) {
                    prim->rotation = rotation;
                    changed |= prim_changed | prim_reshaped | prim_reframed;
                }
                break;
            }
            case rule_size: {
                std::array<double, 3> size{};
                if (!(understood = vector(size))) break;
                if (!std::isfinite(size[0]) || !std::isfinite(size[1]) || !std::isfinite(size[2])) break;
                const scene::Vector3 scale{(std::clamp)(size[0], 0.01, 64.0),
                    (std::clamp)(size[1], 0.01, 64.0), (std::clamp)(size[2], 0.01, 64.0)};
                if (prim->scale.x == scale.x && prim->scale.y == scale.y && prim->scale.z == scale.z) break;
                prim->scale = scale;
                changed |= prim_changed | prim_reshaped | prim_scale_changed;
                break;
            }
            case rule_type:
                if ((understood = set_shape(*prim, rules, at)))
                    changed |= prim_changed | prim_reshaped | prim_shape_changed;
                break;
            case rule_slice: {
                std::array<double, 3> slice{};
                if (!(understood = vector(slice))) break;
                const double begin = (std::clamp)(slice[0], 0.0, 0.98);
                const double end = (std::clamp)(slice[1], begin + 0.02, 1.0);
                prim->path_begin = cut_units(begin);
                prim->path_end = cut_units(1.0 - end);
                changed |= prim_changed | prim_reshaped | prim_shape_changed;
                break;
            }
            case rule_texture: {
                std::int32_t face = 0;
                std::string name;
                std::array<double, 3> repeats{}, offsets{};
                double rotation = 0.0;
                if (!(understood = whole(face) && text(name) && vector(repeats) && vector(offsets) &&
                                   real(rotation)))
                    break;
                const auto id = host.texture ? host.texture(name) : std::string{};
                bool any = !id.empty() && set_face_texture(*prim, face, id);
                any = set_face_mapping(*prim, face, std::array<double, 2>{repeats[0], repeats[1]},
                                       std::array<double, 2>{offsets[0], offsets[1]}, rotation) || any;
                if (any) changed |= prim_changed | prim_retextured;
                break;
            }
            case rule_color: {
                std::int32_t face = 0;
                std::array<double, 3> colour{};
                double alpha = 1.0;
                if (!(understood = whole(face) && vector(colour) && real(alpha))) break;
                if (set_face_color(*prim, face, colour, alpha)) changed |= prim_changed | prim_recoloured;
                break;
            }
            case rule_bump_shiny: {
                std::int32_t face = 0, shiny = 0, bump = 0;
                if (!(understood = whole(face) && whole(shiny) && whole(bump))) break;
                const auto bits = static_cast<std::uint8_t>(
                    (((std::clamp)(shiny, 0, 3)) << 6) | ((std::clamp)(bump, 0, 17)));
                if (edit_face_byte(*prim, te::bump, face, 0x20, bits)) changed |= prim_changed | prim_retextured;
                break;
            }
            case rule_fullbright: {
                std::int32_t face = 0, on = 0;
                if (!(understood = whole(face) && whole(on))) break;
                if (edit_face_byte(*prim, te::bump, face, 0xDF, on != 0 ? 0x20 : 0x00))
                    changed |= prim_changed;
                break;
            }
            case rule_texgen: {
                std::int32_t face = 0, mode = 0;
                if (!(understood = whole(face) && whole(mode))) break;
                if (edit_face_byte(*prim, te::media, face, 0xF9, mode == 1 ? 0x02 : 0x00))
                    changed |= prim_changed | prim_retextured;
                break;
            }
            case rule_glow: {
                std::int32_t face = 0;
                double glow = 0.0;
                if (!(understood = whole(face) && real(glow))) break;
                if (edit_face_byte(*prim, te::glow, face, 0x00, unit_byte(glow))) changed |= prim_changed;
                break;
            }
            case rule_text: {
                std::string words;
                std::array<double, 3> colour{};
                double alpha = 1.0;
                if (!(understood = text(words) && vector(colour) && real(alpha))) break;
                const std::array<std::uint8_t, 4> packed{unit_byte(colour[0]), unit_byte(colour[1]),
                                                         unit_byte(colour[2]), unit_byte(alpha)};
                if (prim->hover_text != words || prim->hover_color != packed) {
                    prim->hover_text = std::move(words);
                    prim->hover_color = packed;
                    changed |= prim_changed | prim_text_changed;
                }
                break;
            }
            case rule_name:
            case rule_desc: {
                std::string words;
                if (!(understood = text(words))) break;
                auto& kept = rule == rule_name ? prim->name : prim->description;
                words = words.substr(0, rule == rule_name ? 63 : 127);
                if (kept != words) {
                    kept = std::move(words);
                    changed |= prim_changed;
                }
                break;
            }
            case rule_omega: {
                std::array<double, 3> axis{};
                double rate = 0.0, gain = 0.0;
                if (!(understood = vector(axis) && real(rate) && real(gain))) break;
                if (gain == 0.0) rate = 0.0;
                const scene::Vector3 spin{axis[0] * rate, axis[1] * rate, axis[2] * rate};
                if (prim->omega.x != spin.x || prim->omega.y != spin.y || prim->omega.z != spin.z) {
                    prim->omega = spin;
                    changed |= prim_changed;
                }
                break;
            }
            case rule_flexible: {
                std::int32_t on = 0, softness = 0;
                extra_params::Flexible flexible;
                if (!(understood = whole(on) && whole(softness) && real(flexible.gravity) &&
                                   real(flexible.drag) && real(flexible.wind) &&
                                   real(flexible.tension) && vector(flexible.force)))
                    break;
                flexible.softness = softness;
                const bool was = scene::is_flexible(*prim);
                const auto before = prim->flexible;
                extra_params::set_flexible(
                    *prim, on != 0 ? std::optional(flexible) : std::nullopt);
                if (was != scene::is_flexible(*prim))
                    changed |= prim_changed | prim_reshaped | prim_shape_changed;
                else if (before != prim->flexible)
                    changed |= prim_changed;
                break;
            }
            case rule_point_light: {
                std::int32_t on = 0;
                std::array<double, 3> colour{};
                double intensity = 0.0;
                extra_params::Light light;
                if (!(understood = whole(on) && vector(colour) && real(intensity) && real(light.radius) &&
                                   real(light.falloff)))
                    break;
                light.color = {unit_byte(colour[0]), unit_byte(colour[1]), unit_byte(colour[2]),
                               unit_byte(intensity)};
                auto packed = on != 0 ? extra_params::pack(light) : std::vector<std::byte>{};
                if (packed != prim->light) {
                    prim->light = std::move(packed);
                    changed |= prim_changed;
                }
                break;
            }
            case rule_click_action: {
                std::int32_t action = 0;
                if (!(understood = whole(action))) break;
                if (action >= 0 && action <= 255 && prim->click_action != action) {
                    prim->click_action = static_cast<std::uint8_t>(action);
                    changed |= prim_changed;
                }
                break;
            }
            case rule_sit_target: {
                std::int32_t on = 0;
                std::array<double, 3> offset{};
                if (!(understood = whole(on) && vector(offset) && at < rules.size() &&
                                   is_rotation(rules[at])))
                    break;
                const auto rotation = stored_rotation(rules[at++]);
                prim->sit_target_position = on != 0 ? scene::Vector3{offset[0], offset[1], offset[2]}
                                                    : scene::Vector3{};
                prim->sit_target_rotation = on != 0 ? rotation : scene::Vector3{};
                break;
            }
            default:
                understood = false;
                break;
            }
            if (!understood) break;
            if (changed != 0 && prim != &nobody) changes[prim->id] |= changed;
        }
        if (!understood) break;
    }
    return changes;
}

std::vector<Value> get_prim_params(std::vector<scene::Entity*> targets,
                                   const std::vector<Value>& rules, const PrimHost& host) {
    std::vector<Value> out;
    std::size_t at = 0;
    while (at < rules.size()) {
        if (rules[at].type != Type::Integer) break;
        const auto rule = rules[at++].integer;
        if (rule == rule_link_target) {
            if (at >= rules.size() || rules[at].type != Type::Integer) break;
            targets = host.linked ? host.linked(rules[at].integer) : std::vector<scene::Entity*>{};
            ++at;
            continue;
        }
        const bool faced = rule == rule_texture || rule == rule_color || rule == rule_bump_shiny ||
                           rule == rule_fullbright || rule == rule_texgen || rule == rule_glow ||
                           rule == rule_specular || rule == rule_normal || rule == rule_alpha_mode;
        std::int32_t face = 0;
        if (faced) {
            if (at >= rules.size() || rules[at].type != Type::Integer) break;
            face = rules[at++].integer;
        }
        for (const auto* prim : targets) {
            const auto* root = host.root ? host.root(*prim) : nullptr;
            const bool child = root != nullptr || prim->attachment_point != 0;
            const auto faces = prim_face_count(*prim);
            const std::int32_t first = face == all_sides ? 0 : face;
            const std::int32_t last = face == all_sides ? faces : face + 1;
            const bool face_known = face == all_sides || (face >= 0 && face < faces);
            switch (rule) {
            case rule_material: out.push_back(Value::make_integer(prim->material)); break;
            case rule_physics:
                out.push_back(Value::make_integer((root ? root : prim)->physical ? 1 : 0)); break;
            case rule_phantom:
                out.push_back(Value::make_integer((root ? root : prim)->phantom ? 1 : 0)); break;
            case rule_temp_on_rez:
                out.push_back(Value::make_integer((root ? root : prim)->temporary ? 1 : 0)); break;
            case rule_physics_shape_type: out.push_back(Value::make_integer(prim->physics_shape_type)); break;
            case rule_position: out.push_back(script_vector(prim->position)); break;
            case rule_pos_local:
                out.push_back(script_vector(child ? prim->local_position : prim->position)); break;
            case rule_rotation: out.push_back(script_rotation(prim->rotation)); break;
            case rule_rot_local:
                out.push_back(script_rotation(child ? prim->local_rotation : prim->rotation)); break;
            case rule_size: out.push_back(script_vector(prim->scale)); break;
            case rule_type: get_shape(*prim, out); break;
            case rule_slice:
                out.push_back(Value::make_vector(prim->path_begin / 50000.0,
                                                 1.0 - prim->path_end / 50000.0, 0.0));
                break;
            case rule_text:
                out.push_back(Value::make_string(prim->hover_text));
                out.push_back(Value::make_vector(prim->hover_color[0] / 255.0, prim->hover_color[1] / 255.0,
                                                 prim->hover_color[2] / 255.0));
                out.push_back(Value::make_float(prim->hover_color[3] / 255.0));
                break;
            case rule_name: out.push_back(Value::make_string(prim->name)); break;
            case rule_desc: out.push_back(Value::make_string(prim->description)); break;
            case rule_omega: {
                // The axis, the rate about it, and a gain that says only
                // whether it is spinning.
                const double rate = std::sqrt(prim->omega.x * prim->omega.x +
                    prim->omega.y * prim->omega.y + prim->omega.z * prim->omega.z);
                out.push_back(rate > 0.0 ? Value::make_vector(prim->omega.x / rate, prim->omega.y / rate,
                                                              prim->omega.z / rate)
                                         : Value::make_vector(0, 0, 0));
                out.push_back(Value::make_float(rate));
                out.push_back(Value::make_float(rate > 0.0 ? 1.0 : 0.0));
                break;
            }
            case rule_flexible: {
                const auto on = scene::is_flexible(*prim)
                    ? extra_params::read_flexible(prim->flexible) : std::nullopt;
                const auto value = on.value_or(extra_params::Flexible{});
                out.push_back(Value::make_integer(on ? 1 : 0));
                out.push_back(Value::make_integer(value.softness));
                out.push_back(Value::make_float(value.gravity));
                out.push_back(Value::make_float(value.drag));
                out.push_back(Value::make_float(value.wind));
                out.push_back(Value::make_float(value.tension));
                out.push_back(Value::make_vector(value.force[0], value.force[1], value.force[2]));
                break;
            }
            case rule_point_light: {
                const auto on = extra_params::read_light(prim->light);
                const auto value = on.value_or(extra_params::Light{});
                out.push_back(Value::make_integer(on ? 1 : 0));
                out.push_back(Value::make_vector(value.color[0] / 255.0, value.color[1] / 255.0,
                                                 value.color[2] / 255.0));
                out.push_back(Value::make_float(value.color[3] / 255.0));
                out.push_back(Value::make_float(value.radius));
                out.push_back(Value::make_float(value.falloff));
                break;
            }
            case rule_click_action: out.push_back(Value::make_integer(prim->click_action)); break;
            case rule_sit_target:
                out.push_back(Value::make_integer(scene::has_sit_target(*prim) ? 1 : 0));
                out.push_back(script_vector(prim->sit_target_position));
                out.push_back(script_rotation(prim->sit_target_rotation));
                break;
            case rule_texture:
            case rule_color:
            case rule_bump_shiny:
            case rule_fullbright:
            case rule_texgen:
            case rule_glow:
                if (!face_known) break;
                for (std::int32_t side = first; side < last; ++side) {
                    if (rule == rule_texture) {
                        const auto mapping = face_mapping(*prim, side);
                        out.push_back(Value::make_string(face_texture(*prim, side)));
                        out.push_back(Value::make_vector(mapping.scale_s, mapping.scale_t, 0.0));
                        out.push_back(Value::make_vector(mapping.offset_s, mapping.offset_t, 0.0));
                        out.push_back(Value::make_float(mapping.rotation));
                    } else if (rule == rule_color) {
                        const auto colour = face_color(*prim, side);
                        out.push_back(Value::make_vector(colour.red, colour.green, colour.blue));
                        out.push_back(Value::make_float(colour.alpha));
                    } else if (rule == rule_bump_shiny) {
                        const auto bits = face_byte(*prim, te::bump, side);
                        out.push_back(Value::make_integer(bits >> 6));
                        out.push_back(Value::make_integer(bits & 0x1F));
                    } else if (rule == rule_fullbright) {
                        out.push_back(Value::make_integer((face_byte(*prim, te::bump, side) & 0x20) != 0 ? 1 : 0));
                    } else if (rule == rule_texgen) {
                        out.push_back(Value::make_integer((face_byte(*prim, te::media, side) & 0x06) >> 1));
                    } else {
                        out.push_back(Value::make_float(face_byte(*prim, te::glow, side) / 255.0));
                    }
                }
                break;
            default:
                // A rule the region keeps nothing for has no answer.
                break;
            }
        }
    }
    return out;
}

namespace {

// LLDataPacker's fixed-point number: `whole` bits before the point and
// `fraction` after, offset to be unsigned when it may be negative, in as few
// little-endian bytes as hold it.
void pack_fixed(std::vector<std::byte>& out, double value, bool is_signed, int whole, int fraction) {
    const double limit = static_cast<double>(1u << whole);
    double fixed = (std::clamp)(value, is_signed ? -limit : 0.0, limit);
    if (is_signed) fixed += limit;
    const auto bits = static_cast<std::uint32_t>(fixed * static_cast<double>(1u << fraction));
    const int total = whole + fraction + (is_signed ? 1 : 0);
    for (int byte = 0; byte < (total <= 8 ? 1 : total <= 16 ? 2 : 4); ++byte)
        out.push_back(static_cast<std::byte>((bits >> (8 * byte)) & 0xFF));
}
void pack_u32(std::vector<std::byte>& out, std::uint32_t value) {
    for (int byte = 0; byte < 4; ++byte) out.push_back(static_cast<std::byte>((value >> (8 * byte)) & 0xFF));
}

} // namespace

std::vector<std::byte> pack_particle_system(
    const std::vector<Value>& rules,
    const std::function<std::string(const std::string& name)>& texture, std::string_view own_id) {
    if (rules.empty()) return {};
    // Second Life's defaults for whatever the rules leave out.
    std::uint32_t system_flags = 0, part_flags = 0;
    std::uint8_t pattern = 0x01, burst_count = 1, blend_source = 7, blend_dest = 9;
    double max_age = 0.0, inner_angle = 0.0, outer_angle = 0.0, burst_rate = 0.1, burst_radius = 0.0;
    double speed_min = 1.0, speed_max = 1.0, part_max_age = 10.0, start_glow = 0.0, end_glow = 0.0;
    std::array<double, 3> omega{}, acceleration{};
    std::array<double, 4> start_colour{1, 1, 1, 1}, end_colour{1, 1, 1, 1};
    std::array<double, 2> start_scale{1, 1}, end_scale{1, 1};
    viewer::Uuid image{}, target{};
    for (std::size_t at = 0; at + 1 < rules.size(); at += 2) {
        if (rules[at].type != Type::Integer) return {};
        const Value& value = rules[at + 1];
        const auto number = [&] { return is_number(value); };
        switch (rules[at].integer) {
        case 0: if (value.type != Type::Integer) return {}; part_flags = static_cast<std::uint32_t>(value.integer) & 0xFFFF; break;
        case 1: if (!is_vector(value)) return {}; std::copy_n(value.components.begin(), 3, start_colour.begin()); break;
        case 2: if (!number()) return {}; start_colour[3] = num(value); break;
        case 3: if (!is_vector(value)) return {}; std::copy_n(value.components.begin(), 3, end_colour.begin()); break;
        case 4: if (!number()) return {}; end_colour[3] = num(value); break;
        case 5: if (!is_vector(value)) return {}; start_scale = {value.components[0], value.components[1]}; break;
        case 6: if (!is_vector(value)) return {}; end_scale = {value.components[0], value.components[1]}; break;
        case 7: if (!number()) return {}; part_max_age = num(value); break;
        case 8: if (!is_vector(value)) return {}; std::copy_n(value.components.begin(), 3, acceleration.begin()); break;
        case 9: if (value.type != Type::Integer) return {}; pattern = static_cast<std::uint8_t>(value.integer); break;
        // The old pair of angles and the new: a flag tells the viewer which
        // way to read them.
        case 10: if (!number()) return {}; inner_angle = num(value); system_flags &= ~0x02u; break;
        case 11: if (!number()) return {}; outer_angle = num(value); system_flags &= ~0x02u; break;
        case 12: {
            if (!value.is_text()) return {};
            const auto id = viewer::parse_uuid(texture ? texture(value.str) : value.str);
            image = id.value_or(viewer::Uuid{});
            break;
        }
        case 13: if (!number()) return {}; burst_rate = num(value); break;
        case 15: if (value.type != Type::Integer) return {}; burst_count = static_cast<std::uint8_t>((std::clamp)(value.integer, 0, 255)); break;
        case 16: if (!number()) return {}; burst_radius = num(value); break;
        case 17: if (!number()) return {}; speed_min = num(value); break;
        case 18: if (!number()) return {}; speed_max = num(value); break;
        case 19: if (!number()) return {}; max_age = num(value); break;
        case 20: {
            if (!value.is_text()) return {};
            const auto id = viewer::parse_uuid(value.str);
            target = id ? *id : viewer::parse_uuid(own_id).value_or(viewer::Uuid{});
            break;
        }
        case 21: if (!is_vector(value)) return {}; std::copy_n(value.components.begin(), 3, omega.begin()); break;
        case 22: if (!number()) return {}; inner_angle = num(value); system_flags |= 0x02u; break;
        case 23: if (!number()) return {}; outer_angle = num(value); system_flags |= 0x02u; break;
        case 24: if (value.type != Type::Integer) return {}; blend_source = static_cast<std::uint8_t>(value.integer); break;
        case 25: if (value.type != Type::Integer) return {}; blend_dest = static_cast<std::uint8_t>(value.integer); break;
        case 26: if (!number()) return {}; start_glow = num(value); break;
        case 27: if (!number()) return {}; end_glow = num(value); break;
        default: return {};
        }
    }
    // Glow and a blend of its own are in the longer form of the block, which
    // says how long each of its halves is.
    const bool glows = start_glow > 0.0 || end_glow > 0.0;
    const bool blends = blend_source != 7 || blend_dest != 9;
    if (glows) part_flags |= 0x10000;
    if (blends) part_flags |= 0x20000;
    std::vector<std::byte> out;
    if (glows || blends) pack_u32(out, 68);
    pack_u32(out, 0); // CRC
    pack_u32(out, system_flags);
    out.push_back(static_cast<std::byte>(pattern));
    pack_fixed(out, max_age, false, 8, 8);
    pack_fixed(out, 0.0, false, 8, 8); // start age
    pack_fixed(out, inner_angle, false, 3, 5);
    pack_fixed(out, outer_angle, false, 3, 5);
    pack_fixed(out, burst_rate, false, 8, 8);
    pack_fixed(out, burst_radius, false, 8, 8);
    pack_fixed(out, speed_min, false, 8, 8);
    pack_fixed(out, speed_max, false, 8, 8);
    out.push_back(static_cast<std::byte>(burst_count));
    for (const double part : omega) pack_fixed(out, part, true, 8, 7);
    for (const double part : acceleration) pack_fixed(out, part, true, 8, 7);
    out.insert(out.end(), reinterpret_cast<const std::byte*>(image.data()),
               reinterpret_cast<const std::byte*>(image.data()) + image.size());
    out.insert(out.end(), reinterpret_cast<const std::byte*>(target.data()),
               reinterpret_cast<const std::byte*>(target.data()) + target.size());
    if (glows || blends) pack_u32(out, 18 + (glows ? 2 : 0) + (blends ? 2 : 0));
    pack_u32(out, part_flags);
    pack_fixed(out, part_max_age, false, 8, 8);
    for (const double part : start_colour) out.push_back(static_cast<std::byte>(unit_byte(part)));
    for (const double part : end_colour) out.push_back(static_cast<std::byte>(unit_byte(part)));
    pack_fixed(out, start_scale[0], false, 3, 5);
    pack_fixed(out, start_scale[1], false, 3, 5);
    pack_fixed(out, end_scale[0], false, 3, 5);
    pack_fixed(out, end_scale[1], false, 3, 5);
    if (glows) {
        out.push_back(static_cast<std::byte>(unit_byte(start_glow)));
        out.push_back(static_cast<std::byte>(unit_byte(end_glow)));
    }
    if (blends) {
        out.push_back(static_cast<std::byte>(blend_source));
        out.push_back(static_cast<std::byte>(blend_dest));
    }
    return out;
}

std::optional<RayBoxHit> ray_hits_box(const scene::Vector3& start, const scene::Vector3& end,
                                      const scene::Vector3& center, const scene::Vector3& scale,
                                      const scene::Vector3& rotation) {
    // In the box's own frame it is three pairs of planes.
    const scene::Vector3 back{-rotation.x, -rotation.y, -rotation.z};
    const auto from = scene::rotate_vector(
        {start.x - center.x, start.y - center.y, start.z - center.z}, back);
    const auto along = scene::rotate_vector({end.x - start.x, end.y - start.y, end.z - start.z}, back);
    const double origin[3]{from.x, from.y, from.z};
    const double direction[3]{along.x, along.y, along.z};
    const double half[3]{scale.x * 0.5, scale.y * 0.5, scale.z * 0.5};
    double enters = 0.0, leaves = 1.0, side = 0.0;
    int axis = -1;
    for (int i = 0; i < 3; ++i) {
        if (std::abs(direction[i]) < 1e-12) {
            if (origin[i] < -half[i] || origin[i] > half[i]) return std::nullopt;
            continue;
        }
        double near = (-half[i] - origin[i]) / direction[i];
        double far = (half[i] - origin[i]) / direction[i];
        double face = -1.0;
        if (near > far) {
            std::swap(near, far);
            face = 1.0;
        }
        if (near > enters) {
            enters = near;
            axis = i;
            side = face;
        }
        leaves = (std::min)(leaves, far);
        if (enters > leaves) return std::nullopt;
    }
    if (axis < 0) return std::nullopt;
    const scene::Vector3 local{axis == 0 ? side : 0.0, axis == 1 ? side : 0.0, axis == 2 ? side : 0.0};
    return RayBoxHit{enters,
                     {start.x + (end.x - start.x) * enters, start.y + (end.y - start.y) * enters,
                      start.z + (end.z - start.z) * enters},
                     scene::rotate_vector(local, rotation)};
}

} // namespace homeworldz::region
