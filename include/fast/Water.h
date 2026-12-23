#pragma once

#include <array>
#include <cstdint>
#include <map>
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
    // Without Better Water, for what the game can't show itself: water drawn in Blender, and any water seen from under
    // it. No waterfalls.
    bool plain = false;
    // Level floors right at the water's height, which aren't water: x and z of three corners each.
    struct Floor {
        float x[3], z[3];
    };
    std::vector<Floor> floors;
    // A map of how near the rocks and walls are that stand in the water, for the foam beside them: 255 right at one, 0
    // from kRockFoam away. Four values each place, for up to four heights of water.
    static constexpr float kRockFoam = 110.0f;
    struct Rocks {
        std::vector<uint8_t> closeness;
        int width = 0, height = 0;
        float left = 0.0f, back = 0.0f, size = 1.0f; // x and z where it starts, and how wide each place is
        float surfaces[4] = { -1e6f, -1e6f, -1e6f, -1e6f };
        int version = 0;
    } rocks;
    // Where the water is, as drawn in Blender (<scene>_water): three corners a triangle, each x, y, z and how far
    // waves may run up the sand from there (0..1). Empty: found from the game's own water.
    std::vector<std::array<float, 4>> shape;
    // The game's own water: every corner seen yet, and where it goes instead. It differs where one would hang in the
    // air beside a rock. `unknown`: seen, not looked at yet.
    std::map<std::array<float, 3>, std::array<float, 3>> tucked;
    std::vector<std::array<float, 3>> unknown;
    float darkness = 0.5f;        // how fast it gets darker with depth
    float ripples = 0.5f;
    float reflections = 0.5f;
    float glints = 0.5f;
    float foam = 0.5f;
    float painted = 0.0f; // how much of the game's own water texture still shows
    bool tropical = false;        // bright turquoise, as by a warm beach
    bool falls = true;            // false: what looks like a waterfall here is light
    // Rings spreading from what moves in the water, as the game last had them and before that: how wide, how strong.
    struct Ring {
        const void* of;
        float pos[3];
        float wide[2], strong[2]; // before, now
        double since;             // when "now" was, in seconds
    };
    static constexpr size_t kRings = 32;
    std::vector<Ring> rings;
    float poison = 0.0f;          // 0..1: deep purple, as at Woodfall
    float mist = 0.5f;            // and spray where waterfalls come down
    bool waves = false;           // waves wash up the shore: the sea, not a pool
    float wind[2] = { 0.7f, 0.7f }; // the way the ripples run
    float toSun[3] = { 0.0f, 1.0f, 0.0f };
    float sun[3] = { 0.0f, 0.0f, 0.0f };   // its colour
    float light[3] = { 1.0f, 1.0f, 1.0f }; // on level ground
    float zenith[3] = { 0.0f, 0.0f, 0.0f }, horizon[3] = { 0.0f, 0.0f, 0.0f }; // the sky that isn't on screen
};

WaterField& GetWaterField();
// Finds where these steep triangles (three corners each) stand in the field's water, for field.rocks.
void FindRocks(WaterField& field, const std::vector<std::array<float, 3>>& corners);
// Seconds, as the water moves by.
float WaterTime();
// Whether a wave covers the ground there right now. under: how deep it is below the still surface.
bool WaveCovers(const WaterField& field, float x, float z, float under);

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
    int layer = 0;               // how much water was laid over this picture before
    bool custom = false;         // drawn on the shape from Blender; corners are the game's own water, to hide it
    std::vector<Corner> shore;   // the same and a good bit around it, for what washes up on the sand
    float matrix[4][4];          // clip = (pos, 1) * matrix, ready for the backend's clip space
    float eye[3];
    float depth[2]; // game depth / w = depth[0] + depth[1] / w
    float depthRow[4];
    float fogColor[3];
    float fogMul, fogOffset;
    float time; // seconds
    // How far under water the camera is; less than 0: above it. Only near the surface does that show in the picture.
    static constexpr float kDry = -1000.0f;
    float under = kDry;
    // Where waterfalls come down, seen in the picture before: the water churns white around them.
    static constexpr size_t kFalls = 24;
    std::vector<std::array<float, 4>> falls;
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

// A waterfall: the game's sheets of falling water that touch each other.
struct Waterfall {
    // Three a triangle. strip: how far across it is, how far the water has come since the top (less than 0: still on
    // its way to the edge), and how long that took it (kFallFs).
    std::vector<WaterFrame::Corner> corners;
    // Under a low fall's strands: the water's body, closed against the rock at both ends, so it isn't just a sheet.
    std::vector<WaterFrame::Corner> body;
    float wide;
    float out[2] = { 0.0f, 0.0f }; // x and z: away from the rock. Zero: not known
    float landing[2][2];           // x and z of both ends of where it comes down
    float least[3], most[3]; // the box around it
    float foot;              // the height of the water it falls into
};
// Joins falling triangles (three corners each) into waterfalls, and rounds them: over the edge of the water above and
// down in a curve. surfaces: the water in view, three corners a triangle.
std::vector<Waterfall> FindWaterfalls(const std::vector<std::array<float, 3>>& corners,
                                      const std::vector<std::array<float, 3>>& surfaces);
// Whether there's water below any of these places, and how high (the highest that is well below "top").
bool WaterBelow(const std::array<float, 3>* places, size_t count, float top, float* surface);

// Whether these corners, the highest of them at top, hang down from a water surface.
bool GoesOnBelowWater(const std::array<float, 3>* places, size_t count, float top);

// Fills frame.shore from frame.corners.
void FindShore(WaterFrame& frame);

} // namespace Fast
