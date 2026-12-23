#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Painted grass: ground painted in Blender (the Artist Hub extension) on which small plants grow. Only the paint is
// kept; the plants around the camera are grown as they come into view and forgotten when they're far away, so a
// scene can have any number. They are drawn straight from video memory, apart from the game's display lists: the
// game sets the field, the interpreter works out what is in view for each drawn frame, the rendering backend draws.

namespace Fast {

// A corner of a plant, as modelled.
struct GrassVertex {
    float pos[3];
    uint8_t color[4]; // RGB, and how much the wind moves it
    float uv[2];
    float height; // how high up the plant, 0..1
};

// One plant in the field.
struct GrassCopy {
    float root[3];
    float turn, size;
    float rank;        // 0..1 at random: far away, the plants with the highest ranks go first
    uint8_t tint[4];   // RGB: what its colour is multiplied with, 64 = 1; how far it's stretched upward, 64 = 1
    uint8_t ground[4]; // the ground's colour; 255: lit by the game, 0: its light is painted on
    int8_t normal[4];  // the ground's; [3]: how much lighter or darker than the rest it was made, 127 = twice
};

// A plant's picture, shown where its alpha is at least half. Top row first.
struct GrassPicture {
    uint32_t width, height;
    std::vector<uint8_t> rgba;
};

struct GrassShape {
    uint32_t first, count; // in `corners`
    int32_t picture;       // in `pictures`, or -1
};

struct GrassPlant {
    GrassShape shape;
    GrassShape farShape; // the simpler one drawn far away; count 0: none
    float farFrom;       // how far away that is, about: each plant has its own distance (kGrassVs)
    float farDensity = 1.0f; // how many of the plants are left there, 0..1: those with the lowest rank
    float further;       // how many times further than usual it grows
    float rootBlend;       // how far up the ground's colour fades out; 0: none
    float density, smallest, largest, variation;
    float heightVariation; // 0: as the height is painted, 1: anything from the smallest to the largest
    uint32_t seed;
    float reach, top; // how far its corners are from its root, sideways and up
    // What it looks like from afar: its colour, and how much it covers seen from the side and from above, at size 1.
    float color[3], side, above;
    float farMatch[3]; // what the far shape's colours are multiplied with, so it looks as bright as the plant
};

struct GrassGroundCorner {
    float pos[3];
    uint8_t tint[3], height;
    uint8_t ground[3], light;
    int8_t normal[3];
    uint8_t where;
};
struct GrassGround {
    uint32_t id;
    GrassGroundCorner corners[3];
};

// Neighbouring painted ground of one plant.
struct GrassCell {
    uint32_t plant;
    uint32_t first, count; // in `ground`
    float low[3], high[3];
    uint32_t stamp = 0;            // 0: not grown; otherwise new each time, so backends know to upload it
    std::vector<GrassCopy> copies; // lowest rank first
};

// Someone walking through the grass. Around them, the grass is simulated on a grid that stays where it is in the
// world: every spot leans and swings like a blade with some weight, knocked aside by their legs.
struct GrassWalker {
    static constexpr int kCells = 96; // along a side
    static constexpr float kCell = 5.0f;
    bool here = false;
    float feet[3] = {};  // set by the game: on the ground below them
    float above = 0.0f;  // how far over it they are
    float width = 12.0f; // from their middle to their side
    struct Spot {
        float lean[2]; // x, z: how far over, 1: as far as it goes
        float shake;   // how much the blades tremble
        float ground;  // the height of the ground
    };
    std::vector<Spot> spots; // row by row along x; empty: nobody has been here. A spot's place repeats every kCells
    std::vector<float> speeds;       // two for each spot
    std::vector<int32_t> places;     // two for each spot: which one in the world it is
    float at[3] = {};                // the feet, gliding along in every drawn frame
    float run = 0.0f, walked = 0.0f; // 1: running; units so far
    float clock = 0.0f;              // seconds
};

struct GrassField {
    uint32_t generation = 0; // changes whenever another field is loaded
    std::vector<GrassVertex> vertices; // every one once
    std::vector<uint32_t> corners;     // which vertex, three for each triangle
    std::vector<GrassPicture> pictures;
    std::vector<GrassPlant> plants;
    std::vector<GrassGround> ground;
    std::vector<GrassCell> cells;
    uint32_t stamps = 0;
    float reach = 1.0f; // how much of the distances below is used; less when too much is in view
    // With too much in view, first the far shapes take over closer by (swapReach), then the grass past a distance is
    // thinned out (fullUpTo, GrassShare), and only then the grass ends closer by (reach).
    float swapReach = 1.0f;   // how much of GrassPlant::farFrom is used
    float fullUpTo = 6000.0f; // in game units: every plant is drawn up to here
    // Set by the game every frame.
    float light[3] = { 1.0f, 1.0f, 1.0f };
    // The same light in parts, for ground that isn't flat: the light from everywhere, then two from a direction.
    float ambient[3] = { 1.0f, 1.0f, 1.0f };
    float sunDirection[2][3] = {};
    float sunColor[2][3] = {};
    // On cel shaded ground: lit or in shade, nothing in between, as the default shader's celShade does it.
    bool cel = false;
    float celLit[3] = {}, celDark[3] = {};
    float celSun[3] = { 0.0f, 1.0f, 0.0f }; // the way to the main light
    float celEdge = 0.0f, celSoft = 0.1f;
    float evenLight = 0.0f; // how bright what's fully lit is; above 0, the grass tells Godlight how lit it is (Shading.h)
    float nearEnd = 1500.0f; // up to here every plant is drawn
    float farEnd = 6000.0f;  // from here on none are
    float lensReach = 1.0f;  // a long lens looks this many times further
    // x, z: the way it blows; strength (0: still); size of the gusts in game units.
    float wind[4] = { 1.0f, 0.0f, 0.0f, 1200.0f };
    float windSpeed = 1.0f;
    GrassWalker walker;
    float windClock = 0.0f; // set when drawn: GrassFrame::time, so sounds can follow the gusts
    float windShine = 0.0f; // how much passing gusts brighten the grass
    float windLoose = 0.0f; // how much the parts of a plant move by themselves
    // Of the plants and the ground under them; 1: unchanged.
    float contrast = 1.0f; // light against dark only, the colours stay
    float saturation = 1.0f;
};
GrassField& GetGrassField();

// One of the game's own vertices, for grass that comes without ground and grows on the player's copy of it.
struct GrassGameVertex {
    float pos[3];
    float normal[3]; // about 1 long; only means something where the game lights the ground
};
// The vertices of one of the game's vertex files; empty when it isn't there.
using GrassGameVertices = std::function<std::vector<GrassGameVertex>(const std::string& path)>;

// `data` as the Blender extension writes it (core/grass.py says how). False when it can't be read; the field is
// then empty.
bool LoadGrass(GrassField& field, const std::vector<uint8_t>& data, const GrassGameVertices& gameVertices);
void ClearGrass(GrassField& field);
// Puts the plants on a cell's ground: the same ones as Blender shows (core/grass.py, scatter).
void GrowGrass(GrassField& field, GrassCell& cell);

struct GrassRange {
    uint32_t cell, copies; // the first ones of a cell
    uint32_t farCopies;    // of those, how many the far shape shows (GrassPlant::farDensity)
    bool close, away;      // some of them are near enough for the plant itself, some are far away
};

struct GrassFrame {
    float matrix[4][4]; // clip = (pos, 1) * matrix, ready for the backend's clip space
    float eye[3];
    float nearEnd, farEnd; // times GrassPlant::further
    float farScale;        // what GrassPlant::farFrom is multiplied with
    float fullUpTo;        // GrassField::fullUpTo
    float light[3];
    float fogColor[3];
    float fogMul, fogOffset; // fog = game depth / w * fogMul + fogOffset, 0..1
    float depthRow[4];       // game depth = dot(depthRow, (pos, 1))
    float wind[4];
    float time; // the wind's clock: seconds, sped up or slowed by the wind speed
    std::vector<GrassRange> ranges; // nearest first
};

// How many of a plant's copies are drawn at a distance, 0..1, for GrassField::fullUpTo. They get smaller on the screen,
// so fewer of them fill it as well. The grass shader (kGrassVs) does the same.
inline float GrassShare(float distance, float fullUpTo) {
    const float share = fullUpTo / (distance > fullUpTo ? distance : fullUpTo);
    return share * share;
}

// How a plant's far shape takes over, as shares of the distance where it does (FarShapeFrom). The far shapes come up
// among plants that are all still there, and only then do those shrink away, each at its own distance: nothing appears
// on bare ground, and no line moves across the field.
struct GrassSwap {
    static constexpr float kFarStarts = 0.65f, kFarWhole = 0.85f;  // the far shapes grow
    static constexpr float kNearShrinks = 0.85f, kNearGone = 1.1f; // the plants themselves shrink
    static constexpr float kSpread = 0.15f;                        // how much later the last ones do
};

// Where a plant's far shape takes over in this frame; 0: it has none.
float FarShapeFrom(const GrassPlant& plant, const GrassFrame& frame);

// Moves the grass around the walker on by some seconds. For each drawn frame, as the game sets the feet less often.
void StepWalker(GrassWalker& walker, float seconds);

// What can be seen through a matrix (before any change for the backend's clip space) from frame.eye. Grows what
// comes into view, and sets the frame's distances.
void SelectGrass(GrassField& field, const float viewProjection[4][4], GrassFrame& frame);

} // namespace Fast
