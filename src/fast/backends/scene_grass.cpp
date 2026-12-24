#include <algorithm>

#include "fast/backends/scene_art.h"

// Painted grass (Grass.h).

namespace Fast {
namespace {

// Smooth gusts, for the plants and the ground under them.
const std::string kGrassWind = std::string(kShaderChance) + kShaderHills + R"GLSL(
// How hard it blows there. at: along the wind and across it, in gusts.
float gustAt(vec2 at, float travel) {
    float big = hills(vec2((at.x - travel) * 1.7, at.y * 0.9 + travel * 0.13));
    float small = hills(vec2((at.x - travel * 1.5) * 4.3 + 17.0, at.y * 2.6 - travel * 0.31 + 5.0));
    float calm = hills(vec2((at.x - travel * 0.8) * 0.45 + 41.0, at.y * 0.4 + uTime * 0.035));
    return smoothstep(0.25, 0.85, big * 0.68 + small * 0.32) * mix(0.35, 1.25, calm);
}
)GLSL";

// The ground under the plants, shared by the plants' roots and the ground itself so the two always match.
const std::string kGrassUnder = R"GLSL(
#define kUnderCover 0.8  // how much of the ground takes on the grass's colour
#define kUnderShade 0.08 // how much darker it is where the plants are thickest
)GLSL";

// Contrast and saturation for the plants and the ground under them, shared so the two always match. 1: unchanged.
const std::string kGrassAdjust = R"GLSL(
#define kContrastMiddle 0.5 // the brightness that stays the same as contrast changes
float valueOf(vec3 color) {
    return dot(color, vec3(0.299, 0.587, 0.114));
}
// Only moves light and dark apart: all three channels are scaled by the same amount, so the hue and the saturation stay.
vec3 withContrast(vec3 color) {
    float value = max(valueOf(color), 0.001);
    float wanted = max(kContrastMiddle + (value - kContrastMiddle) * uContrast, 0.0);
    float brightest = max(max(color.r, color.g), max(color.b, 0.001));
    return color * min(wanted / value, max(1.0 / brightest, 1.0)); // no channel runs past full
}
vec3 withSaturation(vec3 color) {
    return saturate(mix(all3(valueOf(color)), color, uSaturation));
}
vec3 adjusted(vec3 color) {
    return withSaturation(withContrast(color));
}
)GLSL";

const std::string kPlantVertex = R"GLSL(
void vertexMain() {
    vec3 aNormal = aNormal4.xyz;
    float dist = distance(aRoot, uEye.xyz);
    float keep = (uLight.w - dist) / (uLight.w - uEye.w);
    // GrassShare: with very thick grass, fewer of the plants further away. The far shape costs little: it keeps them.
    float share = uSwap.y > 0.5 ? 1.0 : uFullUpTo / max(dist, uFullUpTo);
    share *= share;
    keep *= share;
    float size = clamp((keep - aShape.z) * 8.0 / share, 0.0, 1.0) * aShape.y;
    if (uSwap.y > 0.5 && aShape.z > uSwap.z) {
        size = 0.0; // thinned out where the far shape takes over
    }
    if (uSwap.x > 0.0) {
        float swapped = smoothstep(uSwapBand.x, uSwapBand.y, dist / uSwap.x - uSwapBand.z * fract(aShape.z * 61.7));
        size *= uSwap.y > 0.5 ? swapped : 1.0 - swapped;
    }
    // Where fewer plants are left, they are wider, so the field looks as full.
    float wide = size * (1.0 + 0.8 * clamp(1.0 - keep, 0.0, 1.0));
    float s = sin(aShape.x), c = cos(aShape.x);
    vec3 p = aRoot + vec3((aPos.x * c + aPos.z * s) * wide, aPos.y * size * aTint.a * 3.984375,
                          (aPos.z * c - aPos.x * s) * wide);
    // Wind: gusts of every shape roll across the field the way it blows, small ones overtaking the big ones, with
    // calm spells in between. Nothing in it repeats.
    float strength = uWind.z;
    vec2 side = vec2(-uWind.y, uWind.x);
    vec2 at = vec2(dot(aRoot.xz, uWind.xy), dot(aRoot.xz, side)) / uWind.w;
    float travel = uTime * 0.19;
    // Every plant is its own: how stiff it is, and a moment late or early as a gust reaches it.
    float own = fract(sin(dot(aRoot.xz, vec2(12.9898, 78.233))) * 43758.5453);
    float stiff = 0.65 + 0.7 * fract(own * 23.17);
    // How loose the grass is, 0..1: stiff grass sways blade by blade; loose grass has no jitter of its own, it is
    // combed flat by the wind in long strokes and rises again slowly.
    // Past 1, the loosest: everything as at 1, only pushed further still, the foot giving way more.
    float more = max(uLoose.x - 1.0, 0.0);
    float L = min(uLoose.x, 1.0);
    // How much each point of the plant moves, from its foot up. Loose grass bends from right at the root.
    float sway = mix(aColor.a, sqrt(aColor.a), L);
    // Painted wind: before anything is looked up, the field is bent by a slow swirl, so gusts and their fronts run in
    // curved, branching strokes instead of straight bands, and the blades are combed along those curves.
    vec2 swirl = vec2(hills(at * 0.55 + vec2(3.0, travel * 0.6)), hills(at * 0.55 + vec2(19.0, 7.0 - travel * 0.5))) - 0.5;
    vec2 bent = at + swirl * 1.4;
    float late = (fract(own * 7.31) - 0.5) * 0.09 * (1.0 - 0.7 * L);
    // Loose grass goes down at once and comes up slowly: it still feels a gust that has just gone by.
    float gust = max(gustAt(bent, travel - late), gustAt(bent, travel - late - 0.11) * 0.85 * L);
    // Narrow, wavering fronts inside the gusts, a few steps apart: these bend the blades furthest.
    float waver = (hills(bent * 2.7 + vec2(9.0, uTime * 0.04)) - 0.5) * 0.3;
    vec2 frontAt = vec2((bent.x - travel * 1.3 + waver) * 7.0 + 23.0, bent.y * 1.9 + travel * 0.2);
    float front = smoothstep(0.42, 0.92, hills(frontAt));
    front = max(front, smoothstep(0.42, 0.92, hills(frontAt + vec2(1.0, 0.0))) * 0.85 * L); // the one just gone by
    front *= 0.3 + 0.7 * min(gust, 1.0);
    // Every plant flutters at its own pace, more when a gust passes; bigger plants sway slower. The flutter swells and
    // dies down on its own, never in an even beat. Loose grass hardly has any.
    float jitter = mix(1.0, 0.12, L);
    float pace = (0.75 + 0.5 * fract(own * 57.31)) * inversesqrt(clamp(aShape.y, 0.4, 3.0));
    float swell = hills(vec2(uTime * 0.35 * pace + own * 40.0, own * 13.0)) * 1.6;
    float flutter = (sin(uTime * 3.1 * pace + own * 6.2832) * 0.22 + sin(uTime * 4.37 * pace + own * 10.7) * 0.1 +
                     sin(uTime * 7.9 * pace + own * 3.3) * 0.05) * swell * (0.4 + gust) * jitter;
    // The wind veers from place to place and over time, and follows the swirl's strokes.
    float veer = (hills(vec2(at.x - travel, at.y) * 0.8 + vec2(71.0, uTime * 0.05)) - 0.5) * 1.1 + swirl.y * 1.6;
    // Loose grass: swirls a few steps across drift along with the wind and comb neighbouring clumps different ways,
    // most while a gust is on them, and every plant leans a little its own way.
    vec2 eddy = aRoot.xz / 420.0 - uWind.xy * uTime * (0.2 * uWind.w / 420.0);
    veer += ((hills(eddy + vec2(5.0, 11.0)) - 0.5) * 2.6 * (0.4 + gust) + (fract(own * 3.7) - 0.5) * 0.5) * L;
    vec2 blow = uWind.xy * cos(veer) + side * sin(veer);
    float tall = max(p.y - aRoot.y, 0.0);
    float bend = strength * sway * (0.2 + 0.65 * gust + 0.45 * front * (1.0 + 0.6 * L) + flutter) * stiff;
    vec2 lean = (blow * bend + side * strength * sway * flutter * 0.12) * tall * 0.45;
    // Loose: the tips bend further downwind than the rest, so the blade curves instead of leaning as one stiff sheet;
    // the loosest lies down under a front. Each blade bends in one smooth curve the way the wind blows, never in waves.
    vec3 part = aPos / max(uLoose.y, 0.01);
    float loose = L * (1.0 + 1.8 * L + 3.0 * more) * strength * (0.6 + 1.4 * gust + 0.6 * front * L) * stiff;
    float trail = aHeight * 0.5;
    float whip = (sin(uTime * 2.3 * pace + own * 6.2832 - trail) * 0.6 +
                  sin(uTime * 4.1 * pace + own * 17.0 - trail * 1.7) * 0.4) * mix(1.0, 0.75, L); // flaps downwind
    vec2 own2 = vec2(sin(uTime * 4.9 * pace + own * 31.0 + dot(part, vec3(1.5, -1.0, 1.1))),
                     sin(uTime * 6.7 * pace + own * 13.0 + dot(part, vec3(-1.3, -1.2, 1.8)))) * jitter;
    lean += (blow * (0.55 + whip * 0.55) * 0.6 + side * whip * 0.04 + own2 * 0.06) * loose * aHeight * sqrt(sway) *
            tall * 0.9;
    // Bends rather than stretches: every point swings round on a circle about the root, as far as the wind says along
    // that circle, so the blade keeps its length however hard it blows and never dips into the ground.
    // The simpler shape for far away is often one flat card: swaying hard would show it, so it only sways a little.
    if (uSwap.y > 0.5) {
        lean *= 0.3;
    }
    float pushed = length(lean);
    if (pushed > 0.0001 && tall > 0.0001) {
        // Eases towards lying down rather than stopping there, so blades never all end up with the same curve. A loose
        // blade's foot only tips so far while its upper part goes on bending, so it curls over like a ribbon instead of
        // leaning as one stiff piece.
        float cap = mix(1.3, mix(0.35 + 0.3 * more, 1.5, clamp(aColor.a, 0.0, 1.0)), L);
        float angle = cap * (1.0 - exp(-(pushed / tall) / cap));
        p.xz += lean / pushed * tall * sin(angle);
        p.y -= tall * (1.0 - cos(angle));
    }
    // Brushed by whoever walks through: StepWalker in Grass.cpp says how the grass swings there. Short grass hardly
    // notices.
    float whole = tall / max(aHeight, 0.02);
    float around = 1.0 - smoothstep(0.75, 0.97, distance(aRoot.xz, uWalker.xy) * 2.0 / uWalker.z);
    if (uWalker.z > 0.0 && whole > 10.0 && around > 0.0) {
        float other = fract(own * 91.7);
        vec4 spot = SAMPLE_LEVEL(uSpots, (aRoot.xz + (vec2(own, other) - 0.5) * 9.0) / uWalker.z, 0.0);
        float turn = (fract(own * 37.9) - 0.5) * 1.1;
        vec2 over = vec2(spot.x * cos(turn) - spot.y * sin(turn), spot.x * sin(turn) + spot.y * cos(turn)) * (0.7 + 0.6 * other);
        float tremble = uWalker.w * (11.0 + 7.0 * other) + own * 6.2832;
        over += vec2(sin(tremble), cos(tremble * 0.83 + 1.0)) * spot.z * 0.1;
        over *= around * smoothstep(12.0, 26.0, whole) * (1.0 - smoothstep(30.0, 60.0, abs(spot.w - aRoot.y)));
        float far = length(over);
        over *= 0.85 / max(far, 0.85) * aHeight; // curved: the tips furthest, the roots not at all
        p.xz += over * tall;
        p.y -= tall * (1.0 - sqrt(1.0 - min(dot(over, over), 0.9)));
    }
    vec4 pos = vec4(p, 1.0);
    gl_Position = transformed(uMatrix, pos);
    // Where a front bends the blades over, they catch the light, most at the tips. The rest gets a little darker,
    // so the field as a whole stays as bright as it was.
    float shine = uSwap.y > 0.5 ? 0.0 : uShine * (front - 0.12) * aColor.a * min(strength * 2.0, 1.0);
    vUv = aUv;
    // The ground as the game shows it here, to fade the roots into.
    vec3 light = uAmbient;
    for (int i = 0; i < 2; i++) {
        light += uSunColor(i) * max(dot(aNormal, uSunDirection(i)), 0.0);
    }
    light = min(light, all3(1.0));
    vec3 lit = uLight.rgb;
    if (uCel.z > 0.5) {
        vec3 up = dot(aNormal, aNormal) > 0.01 ? normalize(aNormal) : vec3(0.0, 1.0, 0.0);
        light = lit = mix(uCelDark, uCelLit, smoothstep(uCel.x - uCel.y, uCel.x + uCel.y, dot(up, uCelSun)));
    }
    vec3 tint = aTint.rgb * 3.984375;
    float level = 1.0 + aNormal4.w;
    vec3 painted = tint / max(level, 0.05); // without what makes this plant lighter or darker than the rest
    if (uSwap.y > 0.5) {
        // Far away each plant is one patch of colour, so it only keeps a third of how much lighter or darker it is.
        tint *= uFarMatch * (1.0 + (level - 1.0) * 0.35) / max(level, 0.05);
    }
    vColor = aColor.rgb * tint * (1.0 + 1.1 * shine) * lit;
    vGround = aGround.rgb * (aGround.a > 0.5 ? light : all3(1.0));
    vGround = mix(vGround, min(uPlant * painted * lit, all3(1.0)), kUnderCover);
    float bright = dot(lit, vec3(0.299, 0.587, 0.114));
    vTold = uEven > 0.0 ? clamp(sqrt(bright / uEven * 0.5), 0.01, 1.0) * 254.0 / 255.0 : 1.0;
    vHeight = aHeight;
    vFog = clamp(dot(uDepthRow, pos) / max(gl_Position.w, 0.001) * uFog.x + uFog.y, 0.0, 1.0);
}
)GLSL";

const std::string kPlantFragment = kGrassAdjust + R"GLSL(
void fragmentMain() {
    vec3 color = vColor;
    if (uPictureSize.x > 0.0) {
        vec4 picture = SAMPLE(uPicture, vUv);
        // Far away, small blades average out to nearly nothing; this keeps them from vanishing.
        vec2 dx = dFdx(vUv) * uPictureSize, dy = dFdy(vUv) * uPictureSize;
        float level = max(0.5 * log2(max(max(dot(dx, dx), dot(dy, dy)), 1e-8)), 0.0);
        if (picture.a * (1.0 + 0.25 * level) < 0.5) {
            DISCARD;
            return;
        }
        color *= picture.rgb;
    }
    color = min(color, all3(1.0));
    if (uRootBlend > 0.0) {
        color = mix(vGround, color, smoothstep(0.0, uRootBlend, vHeight));
    }
    oColor = vec4(mix(adjusted(color), uFogColor, vFog), vTold);
}
)GLSL";

const std::string kGroundVertex = R"GLSL(
void vertexMain() {
    vPos = aPos;
    vTint = aTint.rgb * 3.984375;
    vNormal = aFacing.xyz;
    vWhere = aFacing.w;
    vec2 at = vec2(dot(aPos.xz, uWind.xy), dot(aPos.xz, vec2(-uWind.y, uWind.x))) / uWind.w;
    vGust = gustAt(at, uTime * 0.19);
    // A little nearer, so it lies on the ground it was painted on.
    vec4 pos = vec4(mix(aPos, uEye.xyz, 0.002), 1.0);
    gl_Position = transformed(uMatrix, pos);
    vFog = clamp(dot(uDepthRow, pos) / max(gl_Position.w, 0.001) * uFog.x + uFog.y, 0.0, 1.0);
}
)GLSL";

const std::string kGroundFragment = kGrassAdjust + R"GLSL(
void fragmentMain() {
    vec3 away = vPos - uEye.xyz;
    float dist = max(length(away), 1.0);
    float down = abs(away.y) / dist;
    // The plants that are left out here (kGrassVs: fewer but wider), and how much of the ground they would hide.
    float keep = clamp((uLight.w - dist) / (uLight.w - uEye.w), 0.0, 1.0);
    float missing = 1.0 - min(keep * (1.0 + 0.8 * (1.0 - keep)), 1.0);
    float thick = (uCover.x * sqrt(1.0 - down * down) + uCover.y * down) / max(down, 0.2);
    // As many plants as the paint grows, at the size it grows them (Grass.cpp: thinner paint, smaller plants), and
    // thin paint stays thin however much grass full paint would be: patches look like patches, not like a whole field.
    float grown = vWhere * (0.6 + 0.4 * vWhere) * (0.6 + 0.4 * vWhere);
    // Never all of it: the ground's own picture keeps it from looking flat.
    float cover = 0.85 * (1.0 - exp(-thick * grown * missing)) * smoothstep(0.0, 0.6, vWhere);
    // Between the plants the ground is as green as they are, or it shows as dark holes.
    cover = max(cover, kUnderCover * smoothstep(0.0, 0.6, vWhere));
    vec3 light = uLight.rgb;
    if (uCel.z > 0.5) {
        vec3 up = dot(vNormal, vNormal) > 0.01 ? normalize(vNormal) : vec3(0.0, 1.0, 0.0);
        light = mix(uCelDark, uCelLit, smoothstep(uCel.x - uCel.y, uCel.x + uCel.y, dot(up, uCelSun)));
    }
    // Clumps, and the wind still passing over where no plant bends.
    float clumps = hills(vPos.xz / 45.0) * 0.6 + hills(vPos.xz / 170.0) * 0.4 - 0.5;
    // Tufts and blades, as far as they are big enough to see.
    float pixel = max(length(fwidth(vPos.xz)), 0.001);
    float grain = (hills(vPos.xz / 16.0) - 0.5) * clamp(1.5 - pixel / 16.0, 0.0, 1.0) +
                  (hills(vPos.xz / 5.0 + 7.0) - 0.5) * clamp(1.5 - pixel / 5.0, 0.0, 1.0);
    // Calm where plants stand on it; where they are left out, it has to look like them.
    float busy = mix(0.25, 1.0, missing);
    float look = 1.0 + (0.06 + clumps * (0.25 + uCover.z) + grain * 0.75) * busy + (vGust - 0.45) * 0.3 * min(uWind.z, 1.0);
    vec3 color = mix(adjusted(min(uPlant * vTint * light * look, all3(1.0))), uFogColor, vFog);
    // Light that got caught in the plants doesn't reach the ground.
    float shade = kUnderShade * (1.0 - exp(-(uCover.x + uCover.y) * grown)) * (1.0 - vFog) * (1.0 - missing);
    oColor = vec4(color * cover, 1.0 - (1.0 - cover) * (1.0 - shade));
}
)GLSL";

struct PlantValues {
    alignas(16) float uMatrix[4][4];
    alignas(16) float uDepthRow[4];
    alignas(16) float uEye[4];   // w: where the thinning starts
    alignas(16) float uLight[4]; // w: where the last plant ends
    alignas(16) float uFog[2];
    alignas(16) float uFogColor[3];
    alignas(16) float uWind[4]; // x, z: the way it blows; strength; gust size
    alignas(16) float uTime;
    alignas(16) float uShine;
    alignas(16) float uFullUpTo;     // GrassField::fullUpTo
    alignas(16) float uLoose[2];     // how much the parts of a plant move by themselves; how tall it's modelled
    alignas(16) float uWalker[4];    // x, z: the middle of the spots; how wide they are together; seconds
    alignas(16) float uSwap[3];      // where the simpler shape for far away takes over (0: nowhere); 1 when drawing that
                                     // one; how many plants are left there, 0..1
    alignas(16) float uSwapBand[3];  // GrassSwap: where this shape starts to grow or shrink, where it's done, how much
                                     // they differ
    alignas(16) float uPlant[3];     // the plant's colour on average
    alignas(16) float uFarMatch[3];  // the far shape's colours times this look as bright as the plant's
    alignas(16) float uAmbient[3];
    alignas(16) float uSunDirection[2][4];
    alignas(16) float uSunColor[2][4];
    alignas(16) float uCelLit[3];
    alignas(16) float uCelDark[3];
    alignas(16) float uCelSun[3];
    alignas(16) float uCel[3]; // edge, softness, 1 on cel shaded ground
    alignas(16) float uEven;
    alignas(16) float uContrast;
    alignas(16) float uSaturation;
    alignas(16) float uRootBlend;
    alignas(16) float uPictureSize[2]; // in pixels; 0: no picture
};

enum PlantPicture { kPlantPicture, kPlantSpots };

SharedShader PlantShader() {
    SharedShader shader;
    shader.name = "painted grass";
    shader.corners = { {
                           { "aPos", CornerPart::Float3, offsetof(GrassVertex, pos) },
                           { "aColor", CornerPart::Color, offsetof(GrassVertex, color) },
                           { "aUv", CornerPart::Float2, offsetof(GrassVertex, uv) },
                           { "aHeight", CornerPart::Float1, offsetof(GrassVertex, height) },
                           // Of the whole plant:
                           { "aRoot", CornerPart::Float3, offsetof(GrassCopy, root), 1 },
                           { "aShape", CornerPart::Float3, offsetof(GrassCopy, turn), 1 }, // turn, size, rank
                           { "aTint", CornerPart::Color, offsetof(GrassCopy, tint), 1 },
                           { "aGround", CornerPart::Color, offsetof(GrassCopy, ground), 1 },
                           // The ground's normal; how much lighter or darker this plant was made.
                           { "aNormal4", CornerPart::Signed, offsetof(GrassCopy, normal), 1 },
                       },
                       { sizeof(GrassVertex), sizeof(GrassCopy) } };
    shader.values = {
        SHADER_LIST(PlantValues, uMatrix, 4, 4),       SHADER_VALUE(PlantValues, uDepthRow, 4),
        SHADER_VALUE(PlantValues, uEye, 4),            SHADER_VALUE(PlantValues, uLight, 4),
        SHADER_VALUE(PlantValues, uFog, 2),            SHADER_VALUE(PlantValues, uFogColor, 3),
        SHADER_VALUE(PlantValues, uWind, 4),           SHADER_VALUE(PlantValues, uTime, 1),
        SHADER_VALUE(PlantValues, uShine, 1),          SHADER_VALUE(PlantValues, uFullUpTo, 1),
        SHADER_VALUE(PlantValues, uLoose, 2),          SHADER_VALUE(PlantValues, uWalker, 4),
        SHADER_VALUE(PlantValues, uSwap, 3),           SHADER_VALUE(PlantValues, uSwapBand, 3),
        SHADER_VALUE(PlantValues, uPlant, 3),          SHADER_VALUE(PlantValues, uFarMatch, 3),
        SHADER_VALUE(PlantValues, uAmbient, 3),        SHADER_LIST(PlantValues, uSunDirection, 3, 2),
        SHADER_LIST(PlantValues, uSunColor, 3, 2),     SHADER_VALUE(PlantValues, uCelLit, 3),
        SHADER_VALUE(PlantValues, uCelDark, 3),        SHADER_VALUE(PlantValues, uCelSun, 3),
        SHADER_VALUE(PlantValues, uCel, 3),            SHADER_VALUE(PlantValues, uEven, 1),
        SHADER_VALUE(PlantValues, uContrast, 1),       SHADER_VALUE(PlantValues, uSaturation, 1),
        SHADER_VALUE(PlantValues, uRootBlend, 1),      SHADER_VALUE(PlantValues, uPictureSize, 2),
    };
    shader.valuesSize = sizeof(PlantValues);
    shader.varyings = { { "vTold", 1 }, { "vUv", 2 }, { "vGround", 3 }, { "vHeight", 1 }, { "vColor", 3 }, { "vFog", 1 } };
    shader.pictures = { { "uPicture" }, { "uSpots" } }; // PlantPicture; uSpots: GrassWalker::spots
    shader.vertex = kGrassUnder + kGrassWind + kPlantVertex;
    shader.fragment = kPlantFragment;
    return shader;
}

struct GroundValues {
    alignas(16) float uMatrix[4][4];
    alignas(16) float uDepthRow[4];
    alignas(16) float uEye[4];
    alignas(16) float uLight[4];
    alignas(16) float uFog[2];
    alignas(16) float uFogColor[3];
    alignas(16) float uWind[4];
    alignas(16) float uTime;
    alignas(16) float uCelLit[3];
    alignas(16) float uCelDark[3];
    alignas(16) float uCelSun[3];
    alignas(16) float uCel[3];
    alignas(16) float uPlant[3]; // its colour
    alignas(16) float uCover[3]; // how much of the ground full paint covers, from the side and from above; how much it
                                 // varies
    alignas(16) float uContrast;
    alignas(16) float uSaturation;
};

SharedShader GroundShader() {
    SharedShader shader;
    shader.name = "the ground under painted grass";
    shader.corners = { {
                           { "aPos", CornerPart::Float3, offsetof(GrassGroundCorner, pos) },
                           { "aTint", CornerPart::Color, offsetof(GrassGroundCorner, tint) },
                           // The ground's normal; how thickly plants grow.
                           { "aFacing", CornerPart::Signed, offsetof(GrassGroundCorner, normal) },
                       },
                       { sizeof(GrassGroundCorner) } };
    shader.values = {
        SHADER_LIST(GroundValues, uMatrix, 4, 4), SHADER_VALUE(GroundValues, uDepthRow, 4),
        SHADER_VALUE(GroundValues, uEye, 4),      SHADER_VALUE(GroundValues, uLight, 4),
        SHADER_VALUE(GroundValues, uFog, 2),      SHADER_VALUE(GroundValues, uFogColor, 3),
        SHADER_VALUE(GroundValues, uWind, 4),     SHADER_VALUE(GroundValues, uTime, 1),
        SHADER_VALUE(GroundValues, uCelLit, 3),   SHADER_VALUE(GroundValues, uCelDark, 3),
        SHADER_VALUE(GroundValues, uCelSun, 3),   SHADER_VALUE(GroundValues, uCel, 3),
        SHADER_VALUE(GroundValues, uPlant, 3),    SHADER_VALUE(GroundValues, uCover, 3),
        SHADER_VALUE(GroundValues, uContrast, 1), SHADER_VALUE(GroundValues, uSaturation, 1),
    };
    shader.valuesSize = sizeof(GroundValues);
    shader.varyings = { { "vPos", 3 }, { "vTint", 3 }, { "vNormal", 3 }, { "vWhere", 1 }, { "vGust", 1 }, { "vFog", 1 } };
    shader.shared = kGrassWind;
    shader.vertex = kGroundVertex;
    shader.fragment = kGrassUnder + kGroundFragment;
    return shader;
}

// What the values of the plants and of the ground have in common.
template <typename Values>
void FillCommon(Values& values, const GrassField& field, const GrassFrame& frame, ScenePainter& painter) {
    SetMatrix(values.uMatrix, frame.matrix, painter);
    std::copy_n(frame.depthRow, 4, values.uDepthRow);
    values.uFog[0] = frame.fogMul;
    values.uFog[1] = frame.fogOffset;
    std::copy_n(frame.fogColor, 3, values.uFogColor);
    std::copy_n(frame.wind, 4, values.uWind);
    values.uTime = frame.time;
    std::copy_n(field.celLit, 3, values.uCelLit);
    std::copy_n(field.celDark, 3, values.uCelDark);
    std::copy_n(field.celSun, 3, values.uCelSun);
    values.uCel[0] = field.celEdge;
    values.uCel[1] = field.celSoft;
    values.uCel[2] = field.cel ? 1.0f : 0.0f;
    values.uContrast = field.contrast;
    values.uSaturation = field.saturation;
}

template <typename Values> void FillPlant(Values& values, const GrassPlant& plant, const GrassFrame& frame) {
    std::copy_n(plant.color, 3, values.uPlant);
    std::copy_n(frame.eye, 3, values.uEye);
    values.uEye[3] = frame.nearEnd * plant.further;
    std::copy_n(frame.light, 3, values.uLight);
    values.uLight[3] = frame.farEnd * plant.further;
}

} // namespace

// The shapes and pictures of another field.
void GrassArt::TakeField(const GrassField& field) {
    for (const PaintId picture : mPictures) {
        mPainter.FreePicture(picture);
    }
    mPictures.clear();
    for (const GrassPicture& picture : field.pictures) {
        PaintPicture look;
        look.width = (int)picture.width;
        look.height = (int)picture.height;
        look.repeat = true;
        look.levels = true;
        mPictures.push_back(mPainter.MakePicture(look, picture.rgba.data()));
    }
    if (mVertices == 0) {
        mVertices = mPainter.MakeBuffer(false);
        mOrder = mPainter.MakeBuffer(false);
    }
    mPainter.FillBuffer(mVertices, field.vertices.data(), field.vertices.size() * sizeof(GrassVertex));
    mPainter.FillBuffer(mOrder, field.corners.data(), field.corners.size() * sizeof(uint32_t));
    mGeneration = field.generation;
}

// Frees what belongs to another field, or to cells forgotten since.
void GrassArt::ForgetCells(const GrassField& field, bool all) {
    std::erase_if(mCells, [&](const auto& cell) {
        const bool forget = all || cell.first >= field.cells.size() || field.cells[cell.first].stamp == 0;
        if (forget) {
            mPainter.FreeBuffer(cell.second.copies);
        }
        return forget;
    });
}

// A cell's plants, handed over again when they are new.
PaintId GrassArt::CopiesOf(uint32_t index, const GrassCell& cell) {
    Cell& own = mCells[index];
    if (own.copies == 0) {
        own.copies = mPainter.MakeBuffer(false);
    }
    if (own.stamp != cell.stamp) {
        mPainter.FillBuffer(own.copies, cell.copies.data(), cell.copies.size() * sizeof(GrassCopy));
        own.stamp = cell.stamp;
    }
    return own.copies;
}

void GrassArt::Draw(int fbId, const GrassField& field, const GrassFrame& frame) {
    if (mPlantProgram.Failed() || !mPainter.Start(fbId)) {
        return;
    }
    const PaintId program = mPlantProgram.Get(mPainter, PlantShader());
    if (program == 0) {
        mPainter.Finish();
        return;
    }
    const bool another = mGeneration != field.generation;
    ForgetCells(field, another);
    if (another) {
        TakeField(field);
    }
    if (mSpots == 0) {
        PaintPicture look;
        look.kind = PaintPicture::Kind::Floats;
        look.width = look.height = GrassWalker::kCells;
        look.repeat = true;
        mSpots = mPainter.MakePicture(look, nullptr);
    }
    const GrassWalker& walker = field.walker;
    const bool walked = !walker.spots.empty();
    if (walked) {
        mPainter.ChangePicture(mSpots, walker.spots.data());
    }

    PlantValues values = {};
    FillCommon(values, field, frame, mPainter);
    values.uShine = field.windShine;
    values.uFullUpTo = frame.fullUpTo;
    values.uWalker[0] = walker.at[0];
    values.uWalker[1] = walker.at[2];
    values.uWalker[2] = walked ? GrassWalker::kCells * GrassWalker::kCell : 0.0f;
    values.uWalker[3] = walker.clock;
    std::copy_n(field.ambient, 3, values.uAmbient);
    for (int i = 0; i < 2; i++) {
        std::copy_n(field.sunDirection[i], 3, values.uSunDirection[i]);
        std::copy_n(field.sunColor[i], 3, values.uSunColor[i]);
    }
    values.uEven = field.evenLight;

    PaintLook look;
    look.alpha = true;
    look.depthWrite = true;
    mPainter.SetProgram(program);
    mPainter.SetLook(look);
    mPainter.SetPicture(kPlantSpots, mSpots);
    mPainter.SetCorners(0, mVertices);

    const GrassPlant* shown = nullptr;
    const GrassShape* used = nullptr;
    const auto draw = [&](const GrassShape& shape, float swap, bool away, uint32_t copies) {
        if (&shape != used) {
            used = &shape;
            const float swaps[3] = { swap, away ? 1.0f : 0.0f, shown->farDensity };
            const float band[3] = { away ? GrassSwap::kFarStarts : GrassSwap::kNearShrinks,
                                    away ? GrassSwap::kFarWhole : GrassSwap::kNearGone, GrassSwap::kSpread };
            const float same[3] = { 1.0f, 1.0f, 1.0f };
            std::copy_n(swaps, 3, values.uSwap);
            std::copy_n(band, 3, values.uSwapBand);
            std::copy_n(away ? shown->farMatch : same, 3, values.uFarMatch);
            const bool pictured = shape.picture >= 0;
            values.uPictureSize[0] = pictured ? (float)field.pictures[shape.picture].width : 0.0f;
            values.uPictureSize[1] = pictured ? (float)field.pictures[shape.picture].height : 0.0f;
            mPainter.SetPicture(kPlantPicture, pictured ? mPictures[shape.picture] : 0);
            mPainter.SetValues(&values, sizeof(values));
        }
        mPainter.DrawCopies(mOrder, shape.first, shape.count, copies);
    };
    for (const GrassRange& range : frame.ranges) {
        const GrassCell& cell = field.cells[range.cell];
        const GrassPlant& plant = field.plants[cell.plant];
        if (&plant != shown) {
            shown = &plant;
            FillPlant(values, plant, frame);
            values.uRootBlend = plant.rootBlend;
            values.uLoose[0] = field.windLoose;
            values.uLoose[1] = plant.top;
        }
        mPainter.SetCorners(1, CopiesOf(range.cell, cell));
        const float swap = FarShapeFrom(plant, frame);
        if (range.close) {
            draw(plant.shape, swap, false, range.copies);
        }
        if (range.away) {
            draw(plant.farShape, swap, true, range.farCopies);
        }
    }
    mPainter.Finish();
}

void GrassArt::TakeGround(const GrassField& field) {
    std::vector<GrassGroundCorner> corners;
    corners.reserve(field.ground.size() * 3);
    mParts.assign(field.plants.size(), {});
    for (const GrassCell& cell : field.cells) { // in the order of their plants
        Part& part = mParts[cell.plant];
        if (part.count == 0) {
            part.first = (uint32_t)corners.size();
        }
        part.count += cell.count * 3;
        for (uint32_t i = cell.first; i < cell.first + cell.count; i++) {
            for (GrassGroundCorner corner : field.ground[i].corners) {
                corner.where /= 2; // sent along with the normal, as a signed byte
                corners.push_back(corner);
            }
        }
    }
    if (mGround == 0) {
        mGround = mPainter.MakeBuffer(false);
    }
    mPainter.FillBuffer(mGround, corners.data(), corners.size() * sizeof(GrassGroundCorner));
    mGroundGeneration = field.generation;
}

void GrassArt::DrawGround(int fbId, const GrassField& field, const GrassFrame& frame) {
    if (mGroundProgram.Failed() || !mPainter.Start(fbId)) {
        return;
    }
    const PaintId program = mGroundProgram.Get(mPainter, GroundShader());
    if (program == 0) {
        mPainter.Finish();
        return;
    }
    if (mGroundGeneration != field.generation) {
        TakeGround(field);
    }
    GroundValues values = {};
    FillCommon(values, field, frame, mPainter);
    // The alpha that's there says how the ground is lit (Shading.h): it stays.
    PaintLook look;
    look.blend = PaintBlend::CoverTinted;
    mPainter.SetProgram(program);
    mPainter.SetLook(look);
    mPainter.SetCorners(0, mGround);
    for (size_t i = 0; i < mParts.size(); i++) {
        if (mParts[i].count == 0) {
            continue;
        }
        const GrassPlant& plant = field.plants[i];
        const float size = (plant.smallest + plant.largest) * 0.5f;
        const float plants = plant.density / 10000.0f * size * size;
        FillPlant(values, plant, frame);
        values.uCover[0] = plants * plant.side;
        values.uCover[1] = plants * plant.above;
        values.uCover[2] = plant.variation;
        mPainter.SetValues(&values, sizeof(values));
        mPainter.Draw(mParts[i].first, mParts[i].count);
    }
    mPainter.Finish();
}

} // namespace Fast
