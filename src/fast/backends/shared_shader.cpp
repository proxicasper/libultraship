#include "fast/backends/shared_shader.h"

#include <algorithm>

namespace Fast {

const char* const kShaderChance = R"GLSL(
float chance(vec2 p) {
    vec3 q = fract(vec3(p.x, p.y, p.x) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
)GLSL";

const char* const kShaderHills = R"GLSL(
float hills(vec2 p) {
    vec2 cell = floor(p), f = p - cell;
    f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    return mix(mix(chance(cell), chance(cell + vec2(1.0, 0.0)), f.x),
               mix(chance(cell + vec2(0.0, 1.0)), chance(cell + vec2(1.0, 1.0)), f.x), f.y);
}
)GLSL";

namespace {

const char* kGlslHead = R"GLSL(
#define OUT(type) out type
#define DISCARD discard
#define all2(x) vec2(x)
#define all3(x) vec3(x)
#define all4(x) vec4(x)
#define saturate(x) clamp(x, 0.0, 1.0)
#define SAMPLE(picture, uv) texture(picture, uv)
#define SAMPLE_LEVEL(picture, uv, level) textureLod(picture, uv, level)
#define SAMPLE_DEPTH(picture, uv) textureLod(picture, uv, 0.0).r
)GLSL";

const char* kHlslHead = R"HLSL(
#define vec2 float2
#define vec3 float3
#define vec4 float4
#define mix lerp
#define fract frac
#define inversesqrt rsqrt
#define dFdx ddx
#define dFdy ddy
#define OUT(type) out type
#define DISCARD discard
#define all2(x) ((float2)(x))
#define all3(x) ((float3)(x))
#define all4(x) ((float4)(x))
#define SAMPLE(picture, uv) picture.Sample(picture##Sampler, uv)
#define SAMPLE_LEVEL(picture, uv, level) picture.SampleLevel(picture##Sampler, uv, level)
#define SAMPLE_DEPTH(picture, uv) picture.SampleLevel(picture##Sampler, uv, 0.0).r
static float4 gl_Position;
static float4 gl_FragCoord;
static float4 oColor;
)HLSL";

const char* kMslHead = R"MSL(
#include <metal_stdlib>
using namespace metal;
#define vec2 float2
#define vec3 float3
#define vec4 float4
#define inversesqrt rsqrt
#define dFdx dfdx
#define dFdy dfdy
#define OUT(type) thread type&
#define DISCARD discard_fragment()
#define all2(x) float2(x)
#define all3(x) float3(x)
#define all4(x) float4(x)
#define SAMPLE(picture, uv) picture->sample(*picture##Sampler, uv)
#define SAMPLE_LEVEL(picture, uv, lod) picture->sample(*picture##Sampler, uv, metal::level(lod))
#define SAMPLE_DEPTH(picture, uv) picture->sample(*picture##Sampler, uv, metal::level(0.0))
)MSL";

// As a macro, as Metal can't hand a list of values to a function of a shader's own.
const char* kTransformed = "#define transformed(matrix, v) (matrix(0) * (v).x + matrix(1) * (v).y + matrix(2) * (v).z "
                           "+ matrix(3) * (v).w)\n";

std::string Vector(const char* prefix, int parts) {
    return parts == 1 ? "float" : prefix + std::to_string(parts);
}

int Parts(CornerPart part) {
    switch (part) {
        case CornerPart::Float1:
            return 1;
        case CornerPart::Float2:
            return 2;
        case CornerPart::Float3:
            return 3;
        default:
            return 4;
    }
}

size_t Rows(const SharedShader& shader) {
    return std::max<size_t>(shader.valuesSize / (4 * sizeof(float)), 1);
}

// Every value is a piece of one list of vec4: the same on every system.
std::string ValueNames(const SharedShader& shader) {
    static const char* const kPieces[5] = { "", ".x", ".xy", ".xyz", "" };
    std::string text;
    for (const ShaderValue& value : shader.values) {
        const std::string row = std::to_string(value.offset / (4 * sizeof(float)));
        text += std::string("#define ") + value.name + (value.count > 0 ? "(i) uValues[" + row + " + (i)]" : " uValues[" + row + "]") +
                kPieces[value.parts] + "\n";
    }
    return text + kTransformed;
}

std::string GlslText(const SharedShader& shader, const char* version, const char* varying) {
    std::string text = std::string(version) + kGlslHead + "uniform vec4 uValues[" + std::to_string(Rows(shader)) + "];\n" +
                       ValueNames(shader);
    for (const ShaderPicture& picture : shader.pictures) {
        text += std::string("uniform sampler2D ") + picture.name + ";\n";
    }
    for (const ShaderVarying& part : shader.varyings) {
        text += std::string(varying) + " " + Vector("vec", part.parts) + " " + part.name + ";\n";
    }
    return text;
}

} // namespace

std::string GlslVertexText(const SharedShader& shader, const char* version) {
    std::string text = GlslText(shader, version, "out");
    for (const ShaderCorner& part : shader.corners.parts) {
        text += "in " + Vector("vec", Parts(part.part)) + " " + part.name + ";\n";
    }
    return text + shader.shared + shader.vertex + "void main() {\n    vertexMain();\n}\n";
}

std::string GlslFragmentText(const SharedShader& shader, const char* version) {
    return GlslText(shader, version, "in") + "out vec4 oColor;\n" + shader.shared + shader.fragment +
           "void main() {\n    fragmentMain();\n}\n";
}

std::string HlslText(const SharedShader& shader) {
    std::string text = kHlslHead;
    text += "cbuffer Values : register(b3) {\n    float4 uValues[" + std::to_string(Rows(shader)) + "];\n}\n" +
            ValueNames(shader);
    for (size_t i = 0; i < shader.pictures.size(); i++) {
        const std::string name = shader.pictures[i].name, slot = std::to_string(i);
        text += "Texture2D " + name + " : register(t" + slot + ");\nSamplerState " + name + "Sampler : register(s" + slot +
                ");\n";
    }
    std::string corner = "struct Corner {\n", between = "struct Between {\n    float4 position : SV_Position;\n";
    std::string readCorner, writeBetween, readBetween;
    for (size_t i = 0; i < shader.corners.parts.size(); i++) {
        const ShaderCorner& part = shader.corners.parts[i];
        const std::string type = Vector("float", Parts(part.part)), name = part.name;
        text += "static " + type + " " + name + ";\n";
        corner += "    " + type + " " + name + " : CORNER" + std::to_string(i) + ";\n";
        readCorner += "    " + name + " = corner." + name + ";\n";
    }
    for (size_t i = 0; i < shader.varyings.size(); i++) {
        const std::string type = Vector("float", shader.varyings[i].parts), name = shader.varyings[i].name;
        text += "static " + type + " " + name + ";\n";
        between += "    " + type + " " + name + " : BETWEEN" + std::to_string(i) + ";\n";
        writeBetween += "    result." + name + " = " + name + ";\n";
        readBetween += "    " + name + " = between." + name + ";\n";
    }
    text += corner + "};\n" + between + "};\n" + shader.shared;
    text += "#ifdef VERTEX\n" + shader.vertex +
            "Between vertexEntry(Corner corner) {\n" + readCorner + "    vertexMain();\n    Between result;\n" + writeBetween +
            "    result.position = float4(gl_Position.x, -gl_Position.y, gl_Position.zw);\n    return result;\n}\n#else\n";
    text += shader.fragment + "float4 fragmentEntry(Between between) : SV_Target {\n" + readBetween +
            "    gl_FragCoord = between.position;\n    oColor = all4(0.0);\n    fragmentMain();\n    return oColor;\n}\n#endif\n";
    return text;
}

// Metal has no global values, so each half of the shader is a struct that has them all, with the functions in it.
std::string MslText(const SharedShader& shader) {
    std::string corner = "struct Corner {\n", between = "struct Between {\n    float4 position [[position]];\n";
    std::string pictures, parameters, setPictures, corners, varyings, readCorner, writeBetween, readBetween;
    for (size_t i = 0; i < shader.pictures.size(); i++) {
        const std::string name = shader.pictures[i].name, slot = std::to_string(i);
        const std::string type = shader.pictures[i].depth ? "depth2d<float>" : "texture2d<float>";
        // By address: not every version of Metal lets a struct hold them.
        pictures += "    thread " + type + "* " + name + ";\n    thread sampler* " + name + "Sampler;\n";
        parameters += ", " + type + " " + name + " [[texture(" + slot + ")]], sampler " + name + "Sampler [[sampler(" + slot + ")]]";
        setPictures += "    shader." + name + " = &" + name + ";\n    shader." + name + "Sampler = &" + name + "Sampler;\n";
    }
    for (size_t i = 0; i < shader.corners.parts.size(); i++) {
        const std::string type = Vector("float", Parts(shader.corners.parts[i].part)), name = shader.corners.parts[i].name;
        corners += "    " + type + " " + name + ";\n";
        corner += "    " + type + " " + name + " [[attribute(" + std::to_string(i) + ")]];\n";
        readCorner += "    shader." + name + " = corner." + name + ";\n";
    }
    for (const ShaderVarying& varying : shader.varyings) {
        const std::string type = Vector("float", varying.parts), name = varying.name;
        varyings += "    " + type + " " + name + ";\n";
        writeBetween += "    result." + name + " = shader." + name + ";\n";
        readBetween += "    shader." + name + " = between." + name + ";\n";
    }
    const std::string has = "    constant float4* uValues;\n" + pictures + varyings;
    std::string text = kMslHead + ValueNames(shader) + corner + "};\n" + between + varyings + "};\n";
    text += "struct VertexShader {\n" + has + corners + "    float4 gl_Position;\n" + shader.shared + shader.vertex + "};\n";
    text += "struct FragmentShader {\n" + has + "    float4 gl_FragCoord;\n    float4 oColor;\n" + shader.shared +
            shader.fragment + "};\n";
    text += "vertex Between vertexEntry(Corner corner [[stage_in]], constant float4* values [[buffer(2)]]" + parameters +
            ") {\n    VertexShader shader;\n    shader.uValues = values;\n" + setPictures + readCorner +
            "    shader.vertexMain();\n    Between result;\n" + writeBetween +
            "    result.position = float4(shader.gl_Position.x, -shader.gl_Position.y, shader.gl_Position.zw);\n"
            "    return result;\n}\n";
    text += "fragment float4 fragmentEntry(Between between [[stage_in]], constant float4* values [[buffer(2)]]" + parameters +
            ") {\n    FragmentShader shader;\n    shader.uValues = values;\n" + setPictures + readBetween +
            "    shader.gl_FragCoord = between.position;\n    shader.oColor = float4(0.0);\n    shader.fragmentMain();\n"
            "    return shader.oColor;\n}\n";
    return text;
}

} // namespace Fast
