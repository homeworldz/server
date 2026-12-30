#include "homeworldz/prim_pieces.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace homeworldz::physics {
namespace {

constexpr double cut_quantum = 0.00002;
constexpr double hundredth = 0.01;
constexpr double revolution_quantum = 0.015;
constexpr double pi = std::numbers::pi;

// Fewer than a viewer draws up close; a round wall is within 2% of its radius.
constexpr int circle_sides = 16;

struct Point {
    double x{};
    double y{};
};
using Polygon = std::vector<Point>;

double as_signed(std::uint8_t value) { return static_cast<std::int8_t>(value) * hundredth; }

// A regular outline traced once as t goes from 0 to 1, straight between its
// corners. A half circle has its sides on half of the turn.
struct Outline {
    int sides{};
    double offset{};
    double turn{1.0};
    double scale{0.5};

    Point corner(int index) const {
        const auto angle = 2.0 * pi * (static_cast<double>(index) / sides * turn + offset);
        return {std::cos(angle) * scale, std::sin(angle) * scale};
    }
    Point at(double t) const {
        const auto side = std::clamp(static_cast<int>(std::floor(t * sides)), 0, sides - 1);
        const auto along = t * sides - side;
        const auto from = corner(side);
        const auto to = corner(side + 1);
        return {std::lerp(from.x, to.x, along), std::lerp(from.y, to.y, along)};
    }
};

// Where the profile's corners fall between two cuts, both cuts included.
void add_corners(std::vector<double>& stops, int sides, double begin, double end) {
    for (int side = 0; side <= sides; ++side) {
        const auto t = static_cast<double>(side) / sides;
        if (t > begin && t < end) stops.push_back(t);
    }
}

constexpr double square_scale = 0.70710678118654752440;

std::vector<Polygon> profile_polygons(const scene::Entity& entity) {
    const auto begin = entity.profile_begin * cut_quantum;
    const auto end = 1.0 - entity.profile_end * cut_quantum;
    if (begin > end - 0.01) return {};

    const auto kind = entity.profile_curve & 0x0f;
    Outline outer;
    double hollow = std::min(entity.profile_hollow * cut_quantum, 0.99);
    switch (kind) {
    case 0x00: outer = {circle_sides, 0.0}; break;
    case 0x01: outer = {4, -0.375, 1.0, square_scale}; break;
    case 0x02: case 0x03: case 0x04:
        outer = {3, 0.0};
        hollow /= 2.0;
        break;
    case 0x05: outer = {circle_sides / 2, 0.5, 0.5}; break;
    default: return {};
    }

    std::vector<double> stops{begin, end};
    add_corners(stops, outer.sides, begin, end);

    if (hollow <= 0.0) {
        std::sort(stops.begin(), stops.end());
        const bool whole = end - begin > 0.99;
        // A slice over half a turn is not convex: two slices of it are.
        const bool halved = !whole && (end - begin) * outer.turn > 0.5;
        if (whole) {
            Polygon polygon;
            for (const auto t : stops) polygon.push_back(outer.at(t));
            return {polygon};
        }
        const auto middle = halved ? (begin + end) * 0.5 : end;
        std::vector<Polygon> result(1);
        result[0].push_back({});
        for (const auto t : stops)
            if (t < middle) result[0].push_back(outer.at(t));
        result[0].push_back(outer.at(middle));
        if (halved) {
            result.push_back({{}, outer.at(middle)});
            for (const auto t : stops)
                if (t > middle) result[1].push_back(outer.at(t));
        }
        return result;
    }

    Outline inner = outer;
    const auto hole = entity.profile_curve & 0xf0;
    if (hole == 0x10) inner = {circle_sides, outer.offset};
    if (hole == 0x20) inner = {4, outer.offset, 1.0, square_scale};
    if (hole == 0x30) inner = {3, outer.offset};
    if (kind == 0x05 && hole != 0x00) {
        inner.turn = 0.5;
        if (hole == 0x10) inner.sides = circle_sides / 2;
        if (hole == 0x20) inner.sides = 2;
        // Three sides on half a turn is half of a hexagon.
        if (hole == 0x30) inner.scale = 0.525;
    }
    add_corners(stops, inner.sides, begin, end);
    std::sort(stops.begin(), stops.end());
    std::vector<Polygon> result;
    for (std::size_t index = 1; index < stops.size(); ++index) {
        const auto from = stops[index - 1];
        const auto to = stops[index];
        if (to - from < 1e-6) continue;
        const auto within = [&](double t) {
            const auto point = inner.at(t);
            return Point{point.x * hollow, point.y * hollow};
        };
        result.push_back({outer.at(from), outer.at(to), within(to), within(from)});
    }
    return result;
}

// Where the profile stands at one point of the path.
struct Ring {
    scene::Vector3 position;
    double scale_x{1.0};
    double scale_y{1.0};
    double twist{};
    double tilt{};  // About x, on a circular path.

    scene::Vector3 place(Point point) const {
        const auto x = point.x * scale_x;
        const auto y = point.y * scale_y;
        const auto turned_x = x * std::cos(twist) - y * std::sin(twist);
        const auto turned_y = x * std::sin(twist) + y * std::cos(twist);
        return {position.x + turned_x, position.y + turned_y * std::cos(tilt),
                position.z + turned_y * std::sin(tilt)};
    }
};

std::vector<Ring> path_rings(const scene::Entity& entity) {
    const auto begin = entity.path_begin * cut_quantum;
    const auto end = 1.0 - entity.path_end * cut_quantum;
    if (begin > end - 0.01) return {};
    const auto scale_x = (200 - entity.path_scale_x) * hundredth;
    const auto scale_y = (200 - entity.path_scale_y) * hundredth;
    const auto shear_x = as_signed(entity.path_shear_x);
    const auto shear_y = as_signed(entity.path_shear_y);
    const auto twist_begin = as_signed(entity.path_twist_begin);
    const auto twist_end = as_signed(entity.path_twist);
    const auto twist_size = std::abs(twist_end - twist_begin);
    std::vector<Ring> rings;

    if (entity.path_curve == 0x10) {
        const auto steps = 1 + static_cast<int>(std::ceil(twist_size * 12.0));
        for (int step = 0; step <= steps; ++step) {
            const auto t = std::lerp(begin, end, static_cast<double>(step) / steps);
            rings.push_back({{shear_x * t, shear_y * t, t - 0.5},
                std::lerp(std::min(1.0, 2.0 - scale_x), std::min(1.0, scale_x), t),
                std::lerp(std::min(1.0, 2.0 - scale_y), std::min(1.0, scale_y), t),
                pi * std::lerp(twist_begin, twist_end, t), 0.0});
        }
        return rings;
    }
    if (entity.path_curve != 0x20) return {};

    const auto revolutions = 1.0 + entity.path_revolutions * revolution_quantum;
    const auto skew = as_signed(entity.path_skew);
    const auto taper_x = as_signed(entity.path_taper_x);
    const auto taper_y = as_signed(entity.path_taper_y);
    const auto radius_offset = as_signed(entity.path_radius_offset);
    const auto radius = 0.5 * (1.0 - scale_y);
    const auto radius_begin = radius * (1.0 + std::min(0.0, radius_offset));
    const auto radius_end = radius * (1.0 - std::max(0.0, radius_offset));
    const auto steps = std::max(1, static_cast<int>(std::ceil(
        (circle_sides * revolutions + twist_size * 24.0) * (end - begin))));
    for (int step = 0; step <= steps; ++step) {
        const auto t = std::lerp(begin, end, static_cast<double>(step) / steps);
        const auto angle = 2.0 * pi * revolutions * t;
        const auto distance = std::lerp(radius_begin, radius_end, t);
        const auto across = std::cos(angle) * distance;
        const auto up = std::sin(angle) * distance;
        rings.push_back({
            {shear_x * up + skew * (t - 0.5), across + shear_y * up, up},
            scale_x * (1.0 - std::abs(skew)) *
                std::lerp(1.0 + std::min(0.0, taper_x), 1.0 - std::max(0.0, taper_x), t),
            scale_y * std::lerp(1.0 + std::min(0.0, taper_y), 1.0 - std::max(0.0, taper_y), t),
            2.0 * pi * std::lerp(twist_begin, twist_end, t) - pi, angle});
    }
    return rings;
}

}  // namespace

std::vector<std::vector<scene::Vector3>> prim_pieces(const scene::Entity& entity) {
    if (!entity.sculpt_id.empty()) return {};
    const auto polygons = profile_polygons(entity);
    const auto rings = path_rings(entity);
    std::vector<std::vector<scene::Vector3>> pieces;
    for (std::size_t index = 1; index < rings.size(); ++index)
        for (const auto& polygon : polygons) {
            std::vector<scene::Vector3> piece;
            for (const auto* ring : {&rings[index - 1], &rings[index]})
                for (const auto point : polygon) {
                    const auto placed = ring->place(point);
                    piece.push_back({placed.x * entity.scale.x, placed.y * entity.scale.y,
                                     placed.z * entity.scale.z});
                }
            pieces.push_back(std::move(piece));
        }
    return pieces;
}

} // namespace homeworldz::physics
