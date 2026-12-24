#include <algorithm>
#include <cmath>

#include "fast/backends/scene_art.h"
#include "fast/backends/scene_view.h"

// Waterfalls (Water.h): strands that stretch as they get faster, over a sheet that bulges with them.

namespace Fast {
namespace {

struct FallValues {
    ViewValues view;
    alignas(16) float uFogColor[3];
    alignas(16) float uLight[3];
    alignas(16) float uUnder; // how far under water the eye is (less than 0: above it)
    alignas(16) float uTime;
    alignas(16) float uKind;
    alignas(16) float uHigh; // from its top to the water below
    alignas(16) float uFoot; // the height of the water it lands in
    alignas(16) float uWide;
    alignas(16) float uOut[2];
    alignas(16) float uBulge;
};

// uKind
constexpr float kFalling = 0.0f, kOnlyDepth = 1.0f, kSplashes = 2.0f, kBody = 3.0f; // kBody: of a low fall

const std::string kFallShared = std::string(kShaderChance) + kShaderHills + R"GLSL(
// Strands `wide` across. since: how long it has been falling.
float strands(float across, float since, float wide, float often, float own) {
    across += (hills(vec2(since * 0.25 + own, across / 90.0)) - 0.5) * wide * 0.8;
    return hills(vec2(across / wide + own * 7.3, (since - uTime * 12.0) * often + own));
}
)GLSL";

const std::string kFallVertex = R"GLSL(
void vertexMain() {
    vStrip = aStrip;
    // Thicker in the middle, with lumps that come down with the water.
    float side = clamp(aStrip.x / max(uWide, 1.0) * 2.0 - 1.0, -1.0, 1.0);
    float lumps = strands(aStrip.x, aStrip.z, 46.0, 0.22, 1.0) * 0.6 + strands(aStrip.x, aStrip.z, 17.0, 0.34, 2.0) * 0.4;
    float far = uBulge * smoothstep(0.0, min(uHigh * 0.4, 200.0), aStrip.y) *
                (sqrt(max(1.0 - side * side, 0.0)) * 0.6 + (lumps - 0.3) * 1.2);
    vPos = aCorner + vec3(uOut.x, 0.0, uOut.y) * max(far, 0.0);
    vec4 pos = vec4(mix(vPos, uEye, 0.0005), 1.0);
    gl_Position = transformed(uMatrix, pos);
    vFog = clamp(dot(uDepthRow, pos) / max(gl_Position.w, 0.001) * uFog.x + uFog.y, 0.0, 1.0);
}
)GLSL";

const std::string kFallFragment = R"GLSL(
// lens() in kWaterFs: the part of the picture that is under water shows no waterfall. Only the bit of it that reaches
// below the surface would be seen, as a bright band.
float lens(vec3 to) {
    if (uUnder < -20.0) {
        return 0.0;
    }
    float ahead = length(to) / max((transformed(uMatrix, vec4(uEye + to, 1.0))).w, 0.001);
    vec3 p = to / max(length(to), 0.001) * ahead * 14.0;
    float wave = (hills((uEye + p * 3.0).xz / 22.0 + uTime * 0.5) - 0.5) * 2.5;
    return smoothstep(-1.4, 1.4, uUnder - p.y + wave);
}

void fragmentMain() {
    float dry = 1.0 - smoothstep(0.0, 0.6, lens(vPos - uEye)); // gone before the colour of the water is all there
    if (uKind > 0.5 && uKind < 1.5) {
        if (uUnder > 0.0 && dry > 0.0) {
            DISCARD; // still above water there
            return;
        }
        oColor = all4(0.0);
        return;
    }
    if (dry <= 0.0 || (uUnder > 0.0 && vPos.y < uFoot)) {
        DISCARD;
        return;
    }
    vec3 white = min(mix(uLight, all3(dot(uLight, all3(0.34))), 0.75 - 0.6 * smoothstep(0.0, 0.12, uLight.b - uLight.r)) * 1.2, all3(1.0));
    // The foam it lands in (white() in kWaterFs): it ends in just that colour, or there would be a line between them.
    vec3 foam = min(mix(uLight, all3(dot(uLight, all3(0.34))), 0.75 - 0.6 * smoothstep(0.0, 0.12, uLight.b - uLight.r)), all3(1.0)) * 0.96;
    float above = vPos.y - uFoot, join = clamp(uHigh * 0.3, 8.0, 80.0);
    if (uKind > 1.5 && uKind < 2.5) {
        // A splash: thrown up, torn apart as it comes down.
        float own = floor((vStrip.x + 4.0) / 8.0), age = vStrip.z;
        vec2 p = vec2(vStrip.x - own * 8.0, vStrip.y);
        float torn = hills(p * 2.1 + own * 3.7 + vec2(0.0, -age * 1.5)) * 0.6 + hills(p * 5.3 + own * 1.3) * 0.4;
        float there = smoothstep(0.0, 0.35, 1.0 - length(p) - (1.0 - torn) * mix(0.5, 1.1, age));
        float shows = there * smoothstep(0.0, 0.12, age) * (1.0 - smoothstep(0.5, 1.0, age)) * 0.75 *
                      smoothstep(0.0, join * 0.8, above + (torn - 0.5) * join * 0.5);
        oColor = vec4(mix(mix(foam, white * mix(0.9, 1.0, torn), smoothstep(0.0, join * 1.5, above)), uFogColor, vFog), shows * dry);
        return;
    }
    float across = vStrip.x, fallen = vStrip.y, since = vStrip.z;
    float low = 1.0 - smoothstep(60.0, 250.0, uHigh);
    float broad = strands(across, since, 46.0, 0.22, 1.0), narrow = strands(across, since, 17.0, 0.34, 2.0);
    float fine = strands(across, since, 6.5, 0.45, 3.0), hair = strands(across, since, 2.6, 0.6, 6.0);
    float n = mix(broad * 0.40 + narrow * 0.35 + fine * 0.25, broad * 0.22 + narrow * 0.26 + fine * 0.28 + hair * 0.24, low);
    // More comes over some places of the edge than over others.
    float much = hills(vec2(across / 38.0, uTime * 0.07)) * 0.6 + hills(vec2(across / 13.0 + 9.0, uTime * 0.11)) * 0.4;
    // Rocks at the edge split it: less and less there, right down to the bare rock.
    float split = hills(vec2(across / 24.0 + 31.0, 2.5)) * 0.65 + hills(vec2(across / 8.0 + 57.0, 4.5)) * 0.35;
    float bare = (1.0 - smoothstep(0.25, 0.42, split + (narrow - 0.5) * 0.16)) * mix(0.35, 1.0, low);
    n += (much - 0.5) * 0.34 * low - bare * 0.22;
    float down = clamp(fallen / max(uHigh, 1.0), 0.0, 1.0);
    if (uKind > 2.5) {
        // Deep and dark where the strands part, lighter as it fills with air on its way down.
        vec3 deep = white * mix(vec3(0.13, 0.36, 0.40), vec3(0.42, 0.66, 0.70), smoothstep(0.15, 1.0, down + (n - 0.5) * 0.9));
        float lump = hills(vec2(across / 15.0, uTime * 1.1));
        deep = mix(foam, deep * (0.8 + 0.4 * narrow), smoothstep(0.0, join * 1.3, above - lump * join * 0.4));
        // Solid down to the water: the rock would show as a dark line.
        oColor = vec4(mix(deep, uFogColor, vFog), smoothstep(-19.0, -8.0, fallen) * dry);
        return;
    }
    float thick = smoothstep(0.30, 0.64, n + mix(-0.10, 0.10, down) * low);
    // Ragged at the sides, more so further down.
    float rag = strands(across * 0.2, since, 30.0, 0.35, 4.0) * 0.6 + strands(across * 0.5, since, 9.0, 0.8, 5.0) * 0.4;
    float most = (min(uWide * 0.16, 75.0) * smoothstep(0.0, 500.0, fallen) + 3.0);
    float sides = smoothstep(0.0, 2.0 + most * 0.45, min(across, uWide - across) - rag * most);
    vec3 color = white * mix(mix(vec3(0.60, 0.77, 0.82), vec3(0.50, 0.72, 0.76), low), vec3(1.0, 1.0, 0.985), thick);
    // Glassy where it bends over the top; white in strands that reach up unevenly; all spray at the foot.
    float begun = smoothstep(0.0, min(uHigh * 0.6, 90.0), fallen);
    float glass = 1.0 - smoothstep(0.0, 1.0, begun * 1.3 + (n - 0.5) * 2.0);
    color = mix(color, white * vec3(0.24, 0.52, 0.55), glass * 0.85);
    float foot = smoothstep(mix(0.8, 0.7, low), 1.0, down + (n - 0.5) * 0.3);
    color = mix(color, white, foot * 0.7);
    if (low > 0.0) {
        // Round: the strands have a lit and a shaded side, and the bend mirrors the sky where it is seen flat.
        float next = strands(across + 2.5, since, 17.0, 0.34, 2.0) * 0.5 + strands(across + 2.5, since, 6.5, 0.45, 3.0) * 0.5;
        float slope = clamp((next - narrow * 0.5 - fine * 0.5) * 3.0, -1.0, 1.0);
        float over = smoothstep(-30.0, uHigh * 0.7, fallen); // how far it has bent down
        vec3 up = normalize(vec3(uOut.x * over * 1.6, 1.0 - over * 0.8, uOut.y * over * 1.6) +
                            vec3(-uOut.y, 0.0, uOut.x) * slope * 0.6);
        vec3 eye = normalize(uEye - vPos);
        float flat0 = pow(1.0 - clamp(dot(up, eye), 0.0, 1.0), 4.0);
        color *= 1.0 + (slope * 0.22 + (up.y - 0.55) * 0.18) * low;
        color = mix(color, white * vec3(0.66, 0.82, 0.88), flat0 * 0.45 * glass * low);
    }
    // Thin water shows the rock behind it.
    float shows = mix(0.62 + 0.36 * thick, 0.30 + 0.66 * thick, low * (1.0 - foot));
    shows = mix(shows, 0.42 + 0.4 * thick, glass);
    // On its way to the edge it comes out of the pool, little by little. Nothing shows through at the edge itself:
    // the pool's surface ends there in a straight line, and so does the rock.
    float over = 1.0 - smoothstep(5.0, 15.0, fallen + (split - 0.5) * 8.0);
    float comes = smoothstep(-128.0, -45.0, fallen + (hills(vec2(across / 60.0, 7.0)) - 0.5) * 50.0 + (n - 0.5) * 30.0);
    shows = fallen < 0.0 ? mix(0.80, 0.98, smoothstep(-40.0, -10.0, fallen)) * comes : max(shows, 0.98 * over);
    float shore = 70.0 * (1.0 - smoothstep(-60.0, -8.0, fallen));
    shows *= shore > 0.5 ? smoothstep(0.0, shore, min(across, uWide - across) - (n - 0.4) * 20.0) : 1.0;
    float closes = mix(1.0, smoothstep(1.0, 0.55, fallen / max(uHigh, 1.0)), 0.6); // and joins up again below
    shows *= 1.0 - 0.85 * bare * closes * smoothstep(2.0, 12.0, fallen);
    shows *= sides;
    // It goes over into the foam, higher up here than there.
    float lump = hills(vec2(across / 15.0, uTime * 1.1)) * 0.6 + hills(vec2(across / 5.5, uTime * 2.3 + 8.0)) * 0.4;
    color = mix(foam, color, smoothstep(0.0, join * 1.6, above - lump * join * 0.5));
    shows *= smoothstep(0.0, join * (0.5 + lump), above - lump * join * 0.25);
    oColor = vec4(mix(color, uFogColor, vFog), shows * dry);
}
)GLSL";

SharedShader FallShader() {
    SharedShader shader;
    shader.name = "waterfalls";
    shader.corners = WaterCorners();
    shader.values = WithView({
        SHADER_VALUE(FallValues, uFogColor, 3), SHADER_VALUE(FallValues, uLight, 3), SHADER_VALUE(FallValues, uUnder, 1),
        SHADER_VALUE(FallValues, uTime, 1),     SHADER_VALUE(FallValues, uKind, 1),  SHADER_VALUE(FallValues, uHigh, 1),
        SHADER_VALUE(FallValues, uFoot, 1),     SHADER_VALUE(FallValues, uWide, 1),  SHADER_VALUE(FallValues, uOut, 2),
        SHADER_VALUE(FallValues, uBulge, 1),
    });
    shader.valuesSize = sizeof(FallValues);
    shader.varyings = { { "vPos", 3 }, { "vFog", 1 }, { "vStrip", 3 } };
    shader.shared = kFallShared;
    shader.vertex = kFallVertex;
    shader.fragment = kFallFragment;
    return shader;
}

float Chance(int n) {
    uint32_t h = (uint32_t)n * 2654435761u;
    h = (h ^ (h >> 15)) * 2246822519u;
    return (float)((h ^ (h >> 13)) & 0xFFFF) / 65536.0f;
}

// Splashes all along where it comes down, each somewhere else every time.
std::vector<WaterFrame::Corner> Splashes(const Waterfall& fall, const float (&eye)[3], float time) {
    const float high = fall.most[1] - fall.foot, size = std::clamp(high * 0.22f, 9.0f, 60.0f);
    const int count = (int)std::clamp(fall.wide / size * 4.5f, 8.0f, 160.0f);
    std::vector<WaterFrame::Corner> splashes;
    for (int i = 0; i < count; i++) {
        const float lasts = (0.45f + 0.5f * Chance(i * 7 + 1)) * (high < 200.0f ? 1.0f : 1.8f);
        const float turn = time / lasts + Chance(i * 7 + 2);
        const int own = i * 131 + ((int)turn & 1023) * 977;
        const float age = turn - floorf(turn);
        const float t = std::clamp((i + Chance(own + 3) * 5.0f - 2.0f) / count, 0.0f, 1.0f);
        const float forward = size * (Chance(own + 4) * 1.5f - 0.35f + age * 0.8f);
        const float big = size * (0.6f + 0.8f * Chance(own + 5)) * (0.55f + 0.75f * age);
        const float jump = size * (0.5f + 1.3f * Chance(own + 6));
        const float p[3] = { fall.landing[0][0] + (fall.landing[1][0] - fall.landing[0][0]) * t + fall.out[0] * forward,
                             fall.foot + jump * 4.0f * age * (1.0f - age) * 0.8f,
                             fall.landing[0][1] + (fall.landing[1][1] - fall.landing[0][1]) * t + fall.out[1] * forward };
        float rx = eye[2] - p[2], rz = p[0] - eye[0];
        const float length = std::max(hypotf(rx, rz), 0.01f);
        rx *= big / length;
        rz *= big / length;
        const auto corner = [&](float x, float y) {
            return WaterFrame::Corner{ { p[0] + rx * x, p[1] + big * y, p[2] + rz * x }, { x + i * 8.0f, y, age } };
        };
        const WaterFrame::Corner q[4] = { corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, 1) };
        for (const int k : { 0, 1, 2, 0, 2, 3 }) {
            splashes.push_back(q[k]);
        }
    }
    return splashes;
}

} // namespace

void WaterfallArt::Draw(int fbId, const std::vector<Waterfall>& falls, const WaterField& field,
                        const WaterFrame& water) {
    if (falls.empty() || !Works(fbId) || !mPainter.Start(fbId)) {
        return;
    }
    const PaintId program = mProgram.Get(mPainter, FallShader());
    if (program == 0) {
        mPainter.Finish();
        return;
    }
    if (mCorners == 0) {
        mCorners = mPainter.MakeBuffer(true);
    }
    mPainter.CopyDepth();

    FallValues values = {};
    values.view = ViewOf(water, mPainter);
    std::copy_n(water.fogColor, 3, values.uFogColor);
    std::copy_n(field.light, 3, values.uLight);
    values.uUnder = water.under;
    values.uTime = fmodf(water.time, 1000.0f);

    mPainter.SetProgram(program);
    const auto draw = [&](const std::vector<WaterFrame::Corner>& corners, const PaintLook& look, float kind, float bulge) {
        values.uKind = kind;
        values.uBulge = bulge;
        mPainter.SetValues(&values, sizeof(values));
        mPainter.SetLook(look);
        mPainter.FillBuffer(mCorners, corners.data(), corners.size() * sizeof(WaterFrame::Corner));
        mPainter.SetCorners(0, mCorners);
        mPainter.Draw(0, (uint32_t)corners.size());
    };
    // The surfaces hide what is below them, such as the drop past a pool's edge. Only while this is drawn.
    std::vector<WaterFrame::Corner> surfaces = water.corners;
    for (const auto& corner : field.shape) {
        surfaces.push_back({ { corner[0], corner[1], corner[2] } });
    }
    if (!surfaces.empty()) {
        PaintLook hiding;
        hiding.color = false;
        hiding.depthWrite = true;
        draw(surfaces, hiding, kOnlyDepth, 0.0f);
    }
    PaintLook look;
    look.blend = PaintBlend::Over;
    PaintLook solid = look;
    solid.depthWrite = true;
    for (const Waterfall& fall : falls) {
        const float high = fall.most[1] - fall.foot;
        values.uHigh = high;
        values.uFoot = fall.foot;
        values.uWide = fall.wide;
        std::copy_n(fall.out, 2, values.uOut);
        if (!fall.body.empty()) {
            draw(fall.body, solid, kBody, 0.0f);
        }
        draw(fall.corners, look, kFalling, std::clamp(high * 0.12f, 4.0f, 48.0f));
        draw(Splashes(fall, water.eye, values.uTime), look, kSplashes, 0.0f);
    }
    if (!surfaces.empty()) {
        mPainter.RestoreDepth();
    }
    mPainter.Finish();
}

} // namespace Fast
