#include "fast/backends/scene_view.h"

#include <algorithm>

namespace Fast {

const char* const kSurfaceVertex = R"GLSL(
void vertexMain() {
    // Raised, so it's in front of the sand the waves run up; the fragment shader finds the surface itself.
    // Never as high as the eye, or it couldn't be seen from just above the water; and not from under it.
    vPos = aCorner + vec3(0.0, aStrip.z < -0.5 ? min(uLift * aStrip.x, max(uEye.y - aCorner.y, 0.0) * 0.5) : 0.0, 0.0);
    vSurface = aCorner.y;
    vStrip = aStrip;
    vec4 pos = vec4(mix(vPos, uEye, 0.0005), 1.0);
    gl_Position = transformed(uMatrix, pos);
    vFog = clamp(dot(uDepthRow, pos) / max(gl_Position.w, 0.001) * uFog.x + uFog.y, 0.0, 1.0);
}
)GLSL";

std::vector<ShaderVarying> SurfaceVaryings() {
    return { { "vPos", 3 }, { "vFog", 1 }, { "vStrip", 3 }, { "vSurface", 1 } };
}

ViewValues ViewOf(const WaterFrame& frame, ScenePainter& painter) {
    ViewValues view = {};
    SetMatrix(view.uMatrix, frame.matrix, painter);
    std::copy_n(frame.depthRow, 4, view.uDepthRow);
    std::copy_n(frame.eye, 3, view.uEye);
    view.uFog[0] = frame.fogMul;
    view.uFog[1] = frame.fogOffset;
    return view;
}

std::vector<ShaderValue> WithView(const std::vector<ShaderValue>& more) {
    std::vector<ShaderValue> all = {
        SHADER_LIST(ViewValues, uMatrix, 4, 4), SHADER_VALUE(ViewValues, uDepthRow, 4), SHADER_VALUE(ViewValues, uEye, 3),
        SHADER_VALUE(ViewValues, uFog, 2),      SHADER_VALUE(ViewValues, uLift, 1),
    };
    all.insert(all.end(), more.begin(), more.end());
    return all;
}

CornerLayout WaterCorners() {
    return { { { "aCorner", CornerPart::Float3, offsetof(WaterFrame::Corner, pos) },
               { "aStrip", CornerPart::Float3, offsetof(WaterFrame::Corner, strip) } },
             { sizeof(WaterFrame::Corner) } };
}

} // namespace Fast
