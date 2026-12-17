#pragma once

#include <vector>

// Artist Hub water: depth, ripples, reflections and foam laid over the water the game draws. The game fills in the
// settings each frame and says where its water is; the interpreter finds the triangles of its surface.

namespace Fast {

struct WaterArea {
    float left, right, back, front; // x and z
    float surface;                  // y
};

struct WaterField {
    std::vector<WaterArea> areas; // empty: nothing to do
    // Level floors right at the water's height, which aren't water: x and z of three corners each.
    struct Floor {
        float x[3], z[3];
    };
    std::vector<Floor> floors;
    float darkness = 0.5f;        // how fast it gets darker with depth
    float ripples = 0.5f;
    float reflections = 0.5f;
    float glints = 0.5f;
    float foam = 0.5f;
    float painted = 0.0f; // how much of the game's own water texture still shows
    bool tropical = false;        // bright turquoise, as by a warm beach
    bool waves = false;           // waves wash up the shore: the sea, not a pool
    float wind[2] = { 0.7f, 0.7f }; // the way the ripples run
    float toSun[3] = { 0.0f, 1.0f, 0.0f };
    float sun[3] = { 0.0f, 0.0f, 0.0f };   // its colour
    float light[3] = { 1.0f, 1.0f, 1.0f }; // on level ground
    float zenith[3] = { 0.0f, 0.0f, 0.0f }, horizon[3] = { 0.0f, 0.0f, 0.0f }; // the sky that isn't on screen
};

WaterField& GetWaterField();

// The surface in view, for one drawn picture.
struct WaterFrame {
    struct Corner {
        float pos[3];
        // Strips along the shore: across it -1..1, along it in game units from its start, and its length.
        // Zero for the water itself.
        float strip[3] = { 0.0f, 0.0f, 0.0f };
    };
    std::vector<Corner> corners; // three for each triangle
    bool solid = false;          // the game draws it as something solid, like the swamp
    std::vector<Corner> shore;   // the same and a good bit around it, for what washes up on the sand
    float matrix[4][4];          // clip = (pos, 1) * matrix, ready for the backend's clip space
    float eye[3];
    float depth[2]; // game depth / w = depth[0] + depth[1] / w
    float depthRow[4];
    float fogColor[3];
    float fogMul, fogOffset;
    float time; // seconds
};

// Mist that drifts: low over water, or around something. The game lists it each frame.
struct MistBank {
    float left, right, back, front; // x and z
    float bottom, top;
    bool round = false; // a round cloud in the middle of that, instead of a layer that thins out upward
    float thick = 1.0f;
    float color[3] = { 1.0f, 1.0f, 1.0f };
};
std::vector<MistBank>& GetMist();

// Fills frame.shore from frame.corners.
void FindShore(WaterFrame& frame);

} // namespace Fast
