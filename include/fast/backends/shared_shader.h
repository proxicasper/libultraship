#pragma once

#include <cstddef>
#include <string>
#include <vector>

// Shaders written once for every graphics system: grass, water, waterfalls and mist (scene_*.cpp).
//
// They are written like GLSL, with these differences:
//  - What a shader gets is listed in a SharedShader, not declared in its text: values (uName), what each corner has
//    (aName), what goes from corners to pixels (vName) and pictures.
//  - vertexMain() sets gl_Position, fragmentMain() sets oColor. gl_FragCoord.xy is there, but not its w.
//  - gl_Position.y is -1 at the first row of the picture, on every system.
//  - SAMPLE(picture, uv), SAMPLE_LEVEL(picture, uv, level) and SAMPLE_DEPTH(picture, uv) read pictures.
//  - all2(x), all3(x), all4(x): a vector with x everywhere. OUT(type) for a parameter that hands something back.
//  - A matrix is a list of four vec4, its columns: transformed(uMatrix, v) multiplies it with v.
//  - A list of values is read with uName(i).
//  - DISCARD leaves the pixel as it is; return after it.
//  - Constants are #defines.

namespace Fast {

// One value a shader gets. C++ fills a struct in which each starts at a multiple of 16 bytes.
struct ShaderValue {
    const char* name;
    int parts;     // 1 to 4 numbers
    size_t offset; // in that struct
    int count = 0; // of a list; 0: a single one
};

struct ShaderVarying {
    const char* name;
    int parts;
};

enum class CornerPart {
    Float1,
    Float2,
    Float3,
    Color,  // four bytes, each 0..1
    Signed, // four bytes, each -1..1
};

struct ShaderCorner {
    const char* name;
    CornerPart part;
    size_t offset;
    int buffer = 0; // 1: from the second buffer, one for each copy
};

// Where a program's corners come from.
struct CornerLayout {
    std::vector<ShaderCorner> parts;
    size_t size[2] = {}; // of a corner in each buffer
};

struct ShaderPicture {
    const char* name;
    bool depth = false;
};

struct SharedShader {
    const char* name; // for messages
    CornerLayout corners;
    std::vector<ShaderValue> values;
    size_t valuesSize; // of the struct they are in
    std::vector<ShaderVarying> varyings;
    std::vector<ShaderPicture> pictures; // in the order they are set in
    std::string shared, vertex, fragment;
};

constexpr int kMostShaderPictures = 6;

std::string GlslVertexText(const SharedShader& shader, const char* version);
std::string GlslFragmentText(const SharedShader& shader, const char* version);
// Both in one, as vertexEntry and fragmentEntry. Values are in constant buffer 3.
std::string HlslText(const SharedShader& shader);
// Values are in buffer 2, corners in 0 and 1.
std::string MslText(const SharedShader& shader);

// Pieces more than one of the shaders uses.
// chance(p): anything from 0 to 1, always the same for the same p.
extern const char* const kShaderChance;
// hills(p): smooth random hills, 0..1, that don't repeat. After kShaderChance.
extern const char* const kShaderHills;

} // namespace Fast

#define SHADER_VALUE(values, member, parts) \
    Fast::ShaderValue { #member, parts, offsetof(values, member) }
#define SHADER_LIST(values, member, parts, count) \
    Fast::ShaderValue { #member, parts, offsetof(values, member), count }
