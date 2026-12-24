#pragma once

#include <vector>

#include "fast/Water.h"
#include "fast/backends/scene_painter.h"

// What the shaders of the water, the waterfalls and the mist share (scene_*.cpp).

namespace Fast {

// First in the values of each of them.
struct ViewValues {
    alignas(16) float uMatrix[4][4];
    alignas(16) float uDepthRow[4];
    alignas(16) float uEye[3];
    alignas(16) float uFog[2];
    alignas(16) float uLift; // how far the water drawn in Blender is raised where waves may run up the sand
};

ViewValues ViewOf(const WaterFrame& frame, ScenePainter& painter);
// The names of ViewValues, and more.
std::vector<ShaderValue> WithView(const std::vector<ShaderValue>& more);
CornerLayout WaterCorners(); // WaterFrame::Corner as aCorner and aStrip

// Passes on vPos (3), vFog (1), vStrip (3) and vSurface (1).
extern const char* const kSurfaceVertex;
std::vector<ShaderVarying> SurfaceVaryings();

} // namespace Fast
