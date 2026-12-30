#pragma once

#include "homeworldz/scene.h"

#include <vector>

namespace homeworldz::physics {

// A prim as convex pieces, each the corners of one, in the prim's own frame and
// at its size. The shape is the one a viewer draws (Firestorm's llvolume.cpp):
// a profile, less its cut and its hollow, carried along a path. Empty for a
// sculpt or mesh, whose prim parameters do not describe it, and for a shape no
// viewer would draw.
std::vector<std::vector<scene::Vector3>> prim_pieces(const scene::Entity& entity);

} // namespace homeworldz::physics
