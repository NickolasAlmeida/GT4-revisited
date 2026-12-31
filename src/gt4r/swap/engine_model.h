#pragma once

// Procedural 3D motorsport engines and animated hood separation for the
// in-game Engine Swap workshop preview.

#include "gt4r/swap/engine_swap.h"
#include "render/math3d.h"
#include "scene/model.h"

#include <string_view>

namespace gt4r::swap {

// Returns true when a glTF/scene mesh name identifies an openable hood/bonnet panel
// (e.g. "bonnettop01", "hood", "capo") while excluding dummies, shadows and colliders.
bool is_hood_mesh_name(std::string_view name);

struct HoodSplitResult {
    gt3r::scene::Model body;
    gt3r::scene::Model hood;
    bool has_hood = false;
    gt3r::render::Vec3 hinge{0.0f, 0.0f, 0.0f}; // rear cowl hinge pivot in car coordinates
    float hood_min[3] = {0.0f, 0.0f, 0.0f};
    float hood_max[3] = {0.0f, 0.0f, 0.0f};
};

// Separates hood meshes from `car_model` so the hood can be animated open around its rear hinge.
HoodSplitResult split_car_hood(const gt3r::scene::Model& car_model);

// Transform rotating the separated hood open by `open_fraction` (0 = closed, 1 = fully open ~52 deg).
gt3r::render::Mat4 hood_open_transform(const gt3r::render::Vec3& hinge, float open_fraction);

// Places and scales a procedural 3D engine model cleanly inside a car's front engine bay.
gt3r::render::Mat4 engine_bay_transform(const gt3r::scene::Model& car_body,
                                        const HoodSplitResult& hood,
                                        const gt3r::scene::Model& engine_model);

// Builds a lightweight, shaded procedural 3D engine assembly for `spec` (approx. 2k-4k triangles),
// oriented with front pulleys toward -Z, bellhousing flange toward +Z, and +Y up.
// When `with_stand` is true, adds a rolling workshop engine stand beneath the block.
gt3r::scene::Model build_engine_model(const EngineSpec& spec, bool with_stand = false);

} // namespace gt4r::swap
