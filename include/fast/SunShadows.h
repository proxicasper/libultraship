#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// Shadows cast by the sun, the moon or a room's main light, and by the nearest torch or lamp (the Artist Hub's Godlight). While the world is drawn, the
// interpreter collects the triangles that can cast a shadow. Once everything solid is drawn, the rendering
// backend draws them as seen from the light (the shadow map) and darkens what the light can't reach.

namespace Fast {

struct ShadowCasters {
    struct Vertex {
        float pos[3]; // world space
        float uv[2];  // cut-outs only
    };
    // Leaves, fences and the like: the texture's alpha decides what casts a shadow.
    struct CutOut {
        uint32_t texture; // the backend's number for it
        int first, count; // in `cutOutVertices`
    };
    std::vector<Vertex> solidVertices;
    std::vector<Vertex> cutOutVertices;
    std::vector<CutOut> cutOuts;
    // The scenery comes first. Lamps cast the shadows of the rest only, or every wall near them would cast one.
    int firstObject = -1, firstObjectCutOut = -1; // in solidVertices and cutOuts

    void Clear() {
        firstObject = firstObjectCutOut = -1;
        solidVertices.clear();
        cutOutVertices.clear();
        cutOuts.clear();
    }
    bool Empty() const {
        return solidVertices.empty() && cutOutVertices.empty();
    }
};

// Three square maps side by side in one texture: a fine one around the camera and a coarse one for the rest, both
// for the main light, and one for a lamp.
constexpr int kShadowMapSize = 2048;
constexpr int kShadowMaps = 3;

// A lamp, torch or other light with a place, set by the game. It shines on everything within its radius.
struct ShadowLamp {
    float strength = 0.0f; // 0 for none
    float pos[3] = {};
    float color[3] = {};
    float radius = 1.0f;
    float target[3] = {}; // what should be in its view: the player
};

// Where the light's view is in this drawn frame.
struct ShadowFrame {
    bool ready = false;   // a shadow map was drawn for this frame
    float rows[3][4] = {}; // world position (x, y, z, 1) -> (u, v, depth) in the fine map, 0..1
    float coarse[3] = {};     // the coarse map: uv = fine uv * coarse[0] + (coarse[1], coarse[2])
    float texel = 1.0f;    // size of a fine map's pixel in the world
    float eye[3] = {};     // the camera
    // World position -> (u, v, 1) * distance in front of the lamp.
    float lampRows[3][4] = {};
    float zNear = 10.0f, zFar = 12800.0f;
};

// Fits the two maps to a camera. `toLight` and `forward` are unit vectors.
void FitShadowMaps(ShadowFrame& frame, const float eye[3], const float forward[3], const float toLight[3]);

void FitLampMap(ShadowFrame& frame, const ShadowLamp& lamp);

// How one of the maps is drawn. Clip position of a world position p = (x, y, z, 1), with v growing upward:
//   w = dot(across[2], p), x = 2 * dot(across[0], p) - w, y = 2 * dot(across[1], p) - w
//   depth, stored in the map: dot(depth, p); clip z from 0 to w: depth * w, or w - zNear where zNear is above 0.
struct ShadowMapView {
    float across[3][4];
    float depth[4];
    float zNear;
    int firstSolid, solidCount;
    size_t firstCutOut; // in cutOuts, to its end
};
ShadowMapView GetShadowMapView(const ShadowFrame& frame, const ShadowLamp& lamp, const ShadowCasters& casters, int map);

} // namespace Fast
