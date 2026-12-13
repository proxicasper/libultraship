#include "fast/SunShadows.h"

#include <cmath>

namespace Fast {
namespace {

// Half the width of each map, in game units, and how far along the light a map reaches on either side of the camera.
constexpr float kFineReach = 650.0f;
constexpr float kCoarseReach = 4200.0f;
constexpr float kDepthReach = 7000.0f;

float Dot(const float a[3], const float b[3]) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

void Cross(const float a[3], const float b[3], float out[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

} // namespace

void FitShadowMaps(ShadowFrame& frame, const float eye[3], const float forward[3], const float toLight[3]) {
    const float up[3] = { 0.0f, 0.0f, 1.0f };
    const float other[3] = { 1.0f, 0.0f, 0.0f };
    float x[3], y[3];
    Cross(fabsf(toLight[2]) < 0.95f ? up : other, toLight, x);
    const float length = sqrtf(Dot(x, x));
    for (float& c : x) {
        c /= length;
    }
    Cross(toLight, x, y);

    // Centres a little ahead of the camera, moved in whole pixels so that edges don't crawl as it moves.
    auto centre = [&](const float axis[3], float reach) {
        const float pixel = 2.0f * reach / kShadowMapSize;
        return floorf((Dot(axis, eye) + Dot(axis, forward) * reach * 0.7f) / pixel) * pixel;
    };
    const float fine[2] = { centre(x, kFineReach), centre(y, kFineReach) };
    const float wide[2] = { centre(x, kCoarseReach), centre(y, kCoarseReach) };
    const float* axes[2] = { x, y };
    for (int r = 0; r < 2; r++) {
        for (int c = 0; c < 3; c++) {
            frame.rows[r][c] = axes[r][c] / (2.0f * kFineReach);
        }
        frame.rows[r][3] = 0.5f - fine[r] / (2.0f * kFineReach);
    }
    // Depth grows away from the light.
    for (int c = 0; c < 3; c++) {
        frame.rows[2][c] = -toLight[c] / (2.0f * kDepthReach);
        frame.eye[c] = eye[c];
    }
    frame.rows[2][3] = 0.5f + Dot(toLight, eye) / (2.0f * kDepthReach);
    frame.coarse[0] = kFineReach / kCoarseReach;
    for (int r = 0; r < 2; r++) {
        frame.coarse[1 + r] = 0.5f + (fine[r] - wide[r]) / (2.0f * kCoarseReach) - 0.5f * frame.coarse[0];
    }
    frame.texel = 2.0f * kFineReach / kShadowMapSize;
}

void FitLampMap(ShadowFrame& frame, const ShadowLamp& lamp) {
    // Looks a little down toward the player, 120 degrees wide, turned in steps so that edges don't crawl as they walk.
    const float step = 3.14159265f / 8.0f;
    const float angle =
        roundf(atan2f(lamp.target[0] - lamp.pos[0], lamp.target[2] - lamp.pos[2]) / step) * step;
    const float ahead[3] = { sinf(angle) * 0.8f, -0.6f, cosf(angle) * 0.8f };
    const float right[3] = { cosf(angle), 0.0f, -sinf(angle) };
    float up[3];
    Cross(ahead, right, up);
    const float* axes[3] = { right, up, ahead };
    const float narrow = 0.5f / 1.7320508f; // half a map over the tangent of 60 degrees
    for (int r = 0; r < 3; r++) {
        const float away = Dot(axes[r], lamp.pos);
        for (int c = 0; c < 4; c++) {
            frame.lampRows[r][c] = c < 3 ? axes[r][c] : -away;
        }
    }
    for (int r = 0; r < 2; r++) {
        for (int c = 0; c < 4; c++) {
            frame.lampRows[r][c] = frame.lampRows[r][c] * narrow + 0.5f * frame.lampRows[2][c];
        }
    }
}

ShadowMapView GetShadowMapView(const ShadowFrame& frame, const ShadowLamp& lamp, const ShadowCasters& casters, int map) {
    ShadowMapView view = {};
    const bool isLamp = map == 2;
    const bool objects = isLamp && casters.firstObject >= 0;
    view.firstSolid = objects ? casters.firstObject : 0;
    view.solidCount = (int)casters.solidVertices.size() - view.firstSolid;
    view.firstCutOut = isLamp && casters.firstObjectCutOut >= 0 ? (size_t)casters.firstObjectCutOut : 0;
    for (int c = 0; c < 4; c++) {
        if (isLamp) {
            for (int r = 0; r < 3; r++) {
                view.across[r][c] = frame.lampRows[r][c];
            }
            view.depth[c] = frame.lampRows[2][c] / lamp.radius;
        } else {
            const float scale = map == 1 ? frame.coarse[0] : 1.0f;
            view.across[0][c] = frame.rows[0][c] * scale;
            view.across[1][c] = frame.rows[1][c] * scale;
            view.depth[c] = frame.rows[2][c];
        }
    }
    if (isLamp) {
        view.zNear = 5.0f;
    } else {
        view.across[0][3] += map == 1 ? frame.coarse[1] : 0.0f;
        view.across[1][3] += map == 1 ? frame.coarse[2] : 0.0f;
        view.across[2][3] = 1.0f;
    }
    return view;
}

} // namespace Fast
