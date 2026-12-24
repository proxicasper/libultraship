#pragma once

#include <cmath>
#include "fast/PostFx.h"

// What the Artist Hub screen effects do, shared by every rendering backend: which full-screen
// passes run, in which order, and the parameters they get. A backend provides the textures and
// the shader, and draws each pass.

namespace Fast {

// The textures the passes read and write.
enum PostFxTex {
    POSTFX_NONE,
    // Provided by the backend.
    POSTFX_SOURCE, // the finished game frame
    POSTFX_HUD_SNAPSHOT,
    POSTFX_SKY_SNAPSHOT,
    POSTFX_DEPTH,
    POSTFX_SHADOW_MAP, // all maps side by side (SunShadows.h)
    // Drawn by the passes. PostFxTexSize gives their sizes.
    POSTFX_HALF0,
    POSTFX_HALF1,
    POSTFX_QUARTER0,
    POSTFX_QUARTER1,
    POSTFX_AO0,
    POSTFX_AO1,
    POSTFX_SUN0, // godlight
    POSTFX_SUN1,
    POSTFX_AIR0, // light in the air
    POSTFX_AIR1,
    POSTFX_OUT, // the frame with the effects on it
    POSTFX_DOF, // depth of field, halfway
    POSTFX_BLUR0, // the steps of the wide blur, each half the size of the one before
    POSTFX_BLUR1,
    POSTFX_BLUR2,
    POSTFX_BLUR3,
    POSTFX_BLUR4,
    POSTFX_BLUR5,
    POSTFX_TEX_COUNT,
};
constexpr int kPostFxFirstTarget = POSTFX_HALF0;
constexpr PostFxTex kMenuBackdrop = POSTFX_BLUR0; // the blurred game behind the settings menu
constexpr int kMostBlurSteps = POSTFX_BLUR5 - POSTFX_BLUR0 + 1;

enum PostFxPassType {
    POSTFX_PASS_BRIGHT,
    POSTFX_PASS_BLUR,
    POSTFX_PASS_DOWNSAMPLE,
    POSTFX_PASS_AO,
    POSTFX_PASS_AO_BLUR,
    POSTFX_PASS_SUN_MASK,
    POSTFX_PASS_SUN_RAYS,
    POSTFX_PASS_SKY, // the modern sky, drawn while the game draws its own (see DrawSky)
    POSTFX_PASS_SHADOW, // darkens the game's picture where the light doesn't reach (see DrawShadows)
    POSTFX_PASS_AIR,
    POSTFX_PASS_COMPOSITE,
    POSTFX_PASS_DOF,
    POSTFX_PASS_BLUR_SHRINK, // the wide blur, one step smaller
    POSTFX_PASS_BLUR_GROW,   // and one step larger
    POSTFX_PASS_COUNT,
};

// Shader inputs: 0 input, 1 half-size bloom, 2 quarter-size bloom, 3 HUD snapshot, 4 depth, 5 AO,
// 6 sky snapshot (the frame right after the skybox was drawn; light in the air for the last pass), 7 godlight.
// The shadow map is input 0 of the passes that use it; the shadow pass has a copy of the picture as input 1.
constexpr int kPostFxInputs = 8;

// Shader parameters, packed so the same layout serves every backend:
//  P[0] texel.xy, blur direction.xy (wide blur: how far apart the samples sit)
//  P[1] bloom strength, threshold, radius, pass
//  P[2] AO strength, AO radius, zNear, zFar
//  P[3] haze amount, haze distance, haze start, night
//  P[4] saturation, warmth, vignette, highlights
//  P[5] selective colour, yellow shift, yellow desaturation, red boost
//  P[6] golden hour, grading on, has HUD snapshot, has AO
//  P[7] has depth, adjustments on, has sky snapshot, sky amount
//  P[8] exposure (stops), contrast, highlights, shadows
//  P[9] whites, blacks, temperature, tint
//  P[10] vibrance, saturation
//  P[11] sky zenith colour
//  P[12] sky horizon colour, time (seconds)
//  P[13] camera forward, cloud cover
//  P[14] camera right (scaled to the screen edge)
//  P[15] camera up (scaled to the screen edge)
//  P[16] cloud colour, stars visible
//  P[17] sun direction, sun visible
//  P[18..19] colour mixer hue, P[20..21] saturation, P[22..23] luminance (8 bands each:
//            red, orange, yellow, green, aqua, blue, purple, magenta)
//  P[24] sun position on screen (uv, can be outside it), godlight strength, beam length (screen heights)
//  P[25] screen width / height, how much of the beam length this pass covers
//  P[26..28] world position -> (u, v, depth) in the fine shadow map
//  P[29] coarse shadow map (scale, offset u, offset v), size of a fine map's pixel in the world
//  P[30] camera position, shadow strength
//  P[31] direction to the light, strength of the light in the air (shadows: how far there is a main light)
//  P[32] light colour
//  P[33] colour of all other light, how bright level ground is
//  P[34..36] world position -> (u, v, 1) * distance in the lamp's shadow map
//  P[37] lamp position, radius
//  P[38] lamp colour, strength of its shadows
//  P[39] depth of field: focus distance, sharp range around it, blur far behind it, most blur (pixels)
//        (its passes have how many samples and how much of the blur in P[0].zw; the composite before them has
//        whether they follow, and the height of the black bars)
constexpr int kPostFxParams = 40;

struct PostFxPass {
    PostFxPassType type;
    PostFxTex target;
    int width, height; // of the target
    PostFxTex inputs[kPostFxInputs];
};

// What the backend has for this frame.
struct PostFxFrame {
    int width, height;
    bool effects; // run the screen effects (the menu background can be wanted without them)
    bool hasHudSnapshot;
    bool hasSkySnapshot;
    bool hasDepth;
    bool hasShadowMap = false;
};

inline bool PostFxWantsDepth(const PostFxSettings& s) {
    return s.ambientOcclusion || s.haze || s.godlight || s.depthOfField;
}

inline bool PostFxWantsSky(const PostFxSettings& s) {
    return s.godlight;
}

// Where the sun is on screen (uv, (0, 0) the top left corner; it can be outside), and how strong its
// godlight is: 0 when the camera looks away from it.
inline float PostFxSunOnScreen(const PostFxSettings& s, float (&uv)[2]) {
    uv[0] = uv[1] = 0.5f;
    if (!s.godlight || !s.haveCamera) {
        return 0.0f;
    }
    auto dot = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const float facing = dot(s.sunDirection, s.camForward);
    const float right2 = dot(s.camRight, s.camRight), up2 = dot(s.camUp, s.camUp);
    if (facing < 0.05f || right2 < 1e-8f || up2 < 1e-8f) {
        return 0.0f;
    }
    uv[0] = 0.5f + 0.5f * dot(s.sunDirection, s.camRight) / right2 / facing;
    uv[1] = 0.5f - 0.5f * dot(s.sunDirection, s.camUp) / up2 / facing;
    float t = (facing - 0.05f) / 0.35f;
    t = t > 1.0f ? 1.0f : t;
    return s.godlightStrength * s.godlightWeather * s.sunVisible * t * t * (3.0f - 2.0f * t);
}

inline void PostFxTexSize(int tex, int w, int h, int& outW, int& outH) {
    int divide = 1;
    switch (tex) {
        case POSTFX_HALF0:
        case POSTFX_HALF1:
        case POSTFX_SUN0:
        case POSTFX_SUN1:
        case POSTFX_AIR0:
        case POSTFX_AIR1:
            divide = 2;
            break;
        case POSTFX_QUARTER0:
        case POSTFX_QUARTER1:
            divide = 4;
            break;
        case POSTFX_BLUR0:
        case POSTFX_BLUR1:
        case POSTFX_BLUR2:
        case POSTFX_BLUR3:
        case POSTFX_BLUR4:
        case POSTFX_BLUR5:
            divide = 2 << (tex - POSTFX_BLUR0);
            break;
        default:
            break;
    }
    outW = w / divide > 1 ? w / divide : 1;
    outH = h / divide > 1 ? h / divide : 1;
}

inline void FillPostFxParams(const PostFxSettings& s, const PostFxFrame& f, float (&P)[kPostFxParams][4]) {
    P[1][0] = s.bloom ? s.bloomStrength : 0.0f;
    P[1][1] = s.bloomThreshold;
    P[1][2] = s.bloomRadius < 0.0f ? 0.0f : (s.bloomRadius > 1.0f ? 1.0f : s.bloomRadius);
    P[2][0] = s.aoStrength;
    P[2][1] = s.aoRadius;
    P[2][2] = s.zNear;
    P[2][3] = s.zFar;
    P[3][0] = s.haze ? s.hazeAmount : 0.0f;
    P[3][1] = s.hazeDistance > 1.0f ? s.hazeDistance : 1.0f;
    P[3][2] = s.hazeStart;
    P[3][3] = s.grading ? s.night : 0.0f;
    P[4][0] = s.saturation;
    P[4][1] = s.warmth;
    P[4][2] = s.vignette;
    P[4][3] = s.highlights;
    P[5][0] = s.selectiveColor;
    P[5][1] = s.yellowShift;
    P[5][2] = s.yellowDesaturate;
    P[5][3] = s.redBoost;
    P[6][0] = s.grading ? s.goldenHour : 0.0f;
    P[6][1] = s.grading ? 1.0f : 0.0f;
    P[6][2] = f.hasHudSnapshot ? 1.0f : 0.0f;
    P[6][3] = 0.0f;
    P[7][0] = f.hasDepth ? 1.0f : 0.0f;
    P[7][1] = s.adjust ? 1.0f : 0.0f;
    P[7][2] = f.hasSkySnapshot ? 1.0f : 0.0f;
    P[7][3] = s.haveCamera ? s.skyAmount : 0.0f;
    P[8][0] = s.exposure;
    P[8][1] = s.contrast;
    P[8][2] = s.highlightsAdjust;
    P[8][3] = s.shadows;
    P[9][0] = s.whites;
    P[9][1] = s.blacks;
    P[9][2] = s.temperature;
    P[9][3] = s.tint;
    P[10][0] = s.vibrance;
    P[10][1] = s.saturationAdjust;
    for (int i = 0; i < 3; i++) {
        P[11][i] = s.skyZenith[i];
        P[12][i] = s.skyHorizon[i];
        P[13][i] = s.camForward[i];
        P[14][i] = s.camRight[i];
        P[15][i] = s.camUp[i];
        P[16][i] = s.cloudColor[i];
        P[17][i] = s.sunDirection[i];
    }
    P[12][3] = s.skyTime;
    P[13][3] = s.cloudCover;
    P[16][3] = s.starsVisible;
    P[17][3] = s.sunVisible;
    float sunUv[2];
    P[24][2] = f.hasSkySnapshot ? PostFxSunOnScreen(s, sunUv) : 0.0f;
    P[24][0] = sunUv[0];
    P[24][1] = sunUv[1];
    P[24][3] = s.godlightLength;
    P[25][0] = (float)f.width / (float)f.height;
    for (int i = 0; i < 4; i++) {
        for (int r = 0; r < 3; r++) {
            P[26 + r][i] = s.shadow.rows[r][i];
            P[34 + r][i] = s.shadow.lampRows[r][i];
        }
    }
    for (int i = 0; i < 3; i++) {
        P[29][i] = s.shadow.coarse[i];
        P[30][i] = s.shadow.eye[i];
        P[31][i] = s.toLight[i];
        P[32][i] = s.lightColor[i];
        P[33][i] = s.shadeColor[i];
        P[37][i] = s.lamp.pos[i];
        P[38][i] = s.lamp.color[i];
    }
    P[29][3] = s.shadow.texel;
    P[30][3] = s.shadowStrength;
    P[31][3] = 0.0f;
    P[37][3] = s.lamp.radius;
    P[38][3] = s.lamp.strength * s.shadowStrength;
    P[39][0] = s.dofFocus;
    P[39][1] = s.dofRange;
    P[39][2] = s.dofBlur * f.height;
    P[39][3] = P[39][2] * 1.5f; // in front of the focus it would grow without end
    for (int i = 0; i < 8; i++) {
        P[18 + i / 4][i % 4] = s.mixHue[i];
        P[20 + i / 4][i % 4] = s.mixSaturation[i];
        P[22 + i / 4][i % 4] = s.mixLuminance[i];
    }
}

// The parameters of the pass that draws the sky, into a texture of w by h.
inline void FillSkyParams(const PostFxSettings& s, int w, int h, float (&P)[kPostFxParams][4]) {
    const PostFxFrame frame = { w, h, true, false, false, false };
    FillPostFxParams(s, frame, P);
    P[1][3] = (float)POSTFX_PASS_SKY;
}

// The parameters of the pass that darkens what the light doesn't reach, in a picture of w by h.
inline void FillShadowParams(const PostFxSettings& s, int w, int h, float (&P)[kPostFxParams][4]) {
    const PostFxFrame frame = { w, h, true, false, false, true };
    FillPostFxParams(s, frame, P);
    P[0][0] = 1.0f / (float)w;
    P[0][1] = 1.0f / (float)h;
    P[1][3] = (float)POSTFX_PASS_SHADOW;
    P[31][3] = s.shadowContrast;
    P[33][3] = s.shadowLevel;
    for (int i = 0; i < 3; i++) {
        P[32][i] *= s.shadowEvenLight;
    }
    P[2][2] = s.shadow.zNear;
    P[2][3] = s.shadow.zFar;
}

// The wide blur (dual Kawase): the picture is halved a few times, then doubled back up, with a few spread-out
// samples at every step. Wide and soft for very little work.
struct BlurLook {
    int steps;    // how many times the picture is halved; each one doubles the blur
    float spread; // how far apart the samples sit, in pixels of each step
};
constexpr BlurLook kMenuBlur = { 4, 1.5f }; // the game behind the settings menu

// A strength where each whole step doubles the blur: whole steps halve the picture, and the spread covers what is in
// between, so the strength changes the blur smoothly.
inline BlurLook BlurLookForStrength(float strength) {
    strength = std::fmin(std::fmax(strength, 1.0f), (float)kMostBlurSteps);
    const int steps = (int)std::lround(strength);
    return { steps, std::exp2(strength - (float)steps) };
}

// One step of the wide blur, in a frame of w by h.
template <typename Draw>
void RunBlurStep(PostFxPassType type, PostFxTex from, PostFxTex target, float spread, int w, int h, Draw&& draw) {
    PostFxPass pass = { type, target, 0, 0, { from } };
    PostFxTexSize(target, w, h, pass.width, pass.height);
    int fromW, fromH;
    PostFxTexSize(from, w, h, fromW, fromH);
    const float P[kPostFxParams][4] = { { 1.0f / (float)fromW, 1.0f / (float)fromH, spread }, { 0, 0, 0, (float)type } };
    draw(pass, P);
}

// Blurs `from`, a texture as large as the frame. The result is POSTFX_BLUR0, at half the size.
template <typename Draw> void RunBlurPasses(const BlurLook& look, PostFxTex from, int w, int h, Draw&& draw) {
    auto step = [](int i) { return (PostFxTex)(POSTFX_BLUR0 + i); };
    for (int i = 0; i < look.steps; i++) {
        RunBlurStep(POSTFX_PASS_BLUR_SHRINK, i == 0 ? from : step(i - 1), step(i), look.spread, w, h, draw);
    }
    for (int i = look.steps - 2; i >= 0; i--) {
        RunBlurStep(POSTFX_PASS_BLUR_GROW, step(i + 1), step(i), look.spread, w, h, draw);
    }
}

// Blurs POSTFX_SOURCE in place.
template <typename Draw> void RunBlurInPlace(const BlurLook& look, int w, int h, Draw&& draw) {
    RunBlurPasses(look, POSTFX_SOURCE, w, h, draw);
    RunBlurStep(POSTFX_PASS_BLUR_GROW, POSTFX_BLUR0, POSTFX_SOURCE, look.spread, w, h, draw);
}

// Calls draw(const PostFxPass&, const float (&P)[kPostFxParams][4]) for every pass of this frame, in order.
// Afterwards the frame to show is POSTFX_OUT when f.effects is set (POSTFX_SOURCE otherwise), and
// the menu background is in kMenuBackdrop when s.menuBlur is set.
template <typename Draw> void RunPostFxPasses(const PostFxSettings& s, const PostFxFrame& f, Draw&& draw) {
    float P[kPostFxParams][4] = {};
    FillPostFxParams(s, f, P);

    // `from` gives the size of one texel: the texture the pass steps around in.
    auto run = [&](PostFxPassType type, PostFxTex target, PostFxTex from, float dx, float dy,
                   const PostFxTex(&inputs)[kPostFxInputs]) {
        PostFxPass pass = { type, target, 0, 0, {} };
        PostFxTexSize(target, f.width, f.height, pass.width, pass.height);
        for (int i = 0; i < kPostFxInputs; i++) {
            pass.inputs[i] = inputs[i];
        }
        int fromW, fromH;
        PostFxTexSize(from, f.width, f.height, fromW, fromH);
        P[0][0] = 1.0f / (float)fromW;
        P[0][1] = 1.0f / (float)fromH;
        P[0][2] = dx;
        P[0][3] = dy;
        P[1][3] = (float)type;
        draw(pass, P);
    };
    auto simple = [&](PostFxPassType type, PostFxTex target, PostFxTex input, float dx, float dy) {
        run(type, target, input, dx, dy, { input });
    };

    if (f.effects) {
        if (s.bloom) {
            // Bloom from the world only (the HUD snapshot) when there is one.
            simple(POSTFX_PASS_BRIGHT, POSTFX_HALF0, f.hasHudSnapshot ? POSTFX_HUD_SNAPSHOT : POSTFX_SOURCE, 0, 0);
            const float spread = 0.5f + 0.5f * P[1][2];
            simple(POSTFX_PASS_BLUR, POSTFX_HALF1, POSTFX_HALF0, spread, 0);
            simple(POSTFX_PASS_BLUR, POSTFX_HALF0, POSTFX_HALF1, 0, spread);
            simple(POSTFX_PASS_DOWNSAMPLE, POSTFX_QUARTER0, POSTFX_HALF0, 0, 0);
            for (int i = 0; i < 2; i++) {
                simple(POSTFX_PASS_BLUR, POSTFX_QUARTER1, POSTFX_QUARTER0, 1, 0);
                simple(POSTFX_PASS_BLUR, POSTFX_QUARTER0, POSTFX_QUARTER1, 0, 1);
            }
        }
        const PostFxTex depth = f.hasDepth ? POSTFX_DEPTH : POSTFX_NONE;
        const bool ao = f.hasDepth && s.ambientOcclusion;
        if (ao) {
            run(POSTFX_PASS_AO, POSTFX_AO0, POSTFX_DEPTH, 0, 0,
                { POSTFX_NONE, POSTFX_NONE, POSTFX_NONE, POSTFX_NONE, depth });
            run(POSTFX_PASS_AO_BLUR, POSTFX_AO1, POSTFX_AO0, 1, 0,
                { POSTFX_AO0, POSTFX_NONE, POSTFX_NONE, POSTFX_NONE, depth });
            run(POSTFX_PASS_AO_BLUR, POSTFX_AO0, POSTFX_AO1, 0, 1,
                { POSTFX_AO1, POSTFX_NONE, POSTFX_NONE, POSTFX_NONE, depth });
            P[6][3] = 1.0f;
        }
        const PostFxTex sky = f.hasSkySnapshot ? POSTFX_SKY_SNAPSHOT : POSTFX_NONE;
        const bool godlight = P[24][2] > 0.001f;
        if (godlight) {
            // Where the sky is open, then smeared away from the sun in ever finer steps.
            const PostFxTex world = f.hasHudSnapshot ? POSTFX_HUD_SNAPSHOT : POSTFX_SOURCE;
            run(POSTFX_PASS_SUN_MASK, POSTFX_SUN0, world, 0, 0,
                { world, POSTFX_NONE, POSTFX_NONE, POSTFX_NONE, depth, POSTFX_NONE, sky });
            P[25][1] = 1.0f;
            simple(POSTFX_PASS_SUN_RAYS, POSTFX_SUN1, POSTFX_SUN0, 0, 0);
            P[25][1] = 1.0f / 8.0f;
            simple(POSTFX_PASS_SUN_RAYS, POSTFX_SUN0, POSTFX_SUN1, 0, 0);
            P[25][1] = 1.0f / 64.0f;
            simple(POSTFX_PASS_SUN_RAYS, POSTFX_SUN1, POSTFX_SUN0, 0, 0);
        } else {
            P[24][2] = 0.0f;
        }
        // Light in the air: how much of the way to each pixel the light reaches.
        const bool air = f.hasShadowMap && f.hasDepth && s.godlight && s.lightBeams && s.godlightStrength * s.shadowContrast > 0.001f;
        if (air) {
            const float zNear = P[2][2], zFar = P[2][3];
            P[2][2] = s.shadow.zNear;
            P[2][3] = s.shadow.zFar;
            run(POSTFX_PASS_AIR, POSTFX_AIR0, POSTFX_DEPTH, 0, 0,
                { POSTFX_SHADOW_MAP, POSTFX_NONE, POSTFX_NONE, POSTFX_NONE, depth });
            run(POSTFX_PASS_AO_BLUR, POSTFX_AIR1, POSTFX_AIR0, 1, 0,
                { POSTFX_AIR0, POSTFX_NONE, POSTFX_NONE, POSTFX_NONE, depth });
            run(POSTFX_PASS_AO_BLUR, POSTFX_AIR0, POSTFX_AIR1, 0, 1,
                { POSTFX_AIR1, POSTFX_NONE, POSTFX_NONE, POSTFX_NONE, depth });
            P[2][2] = zNear;
            P[2][3] = zFar;
            P[31][3] = s.godlightStrength * s.shadowContrast;
        }
        const bool depthOfField = s.depthOfField && f.hasDepth;
        run(POSTFX_PASS_COMPOSITE, POSTFX_OUT, POSTFX_SOURCE, depthOfField ? 1.0f : 0.0f, s.dofBars,
            { POSTFX_SOURCE, s.bloom ? POSTFX_HALF0 : POSTFX_NONE, s.bloom ? POSTFX_QUARTER0 : POSTFX_NONE,
              f.hasHudSnapshot ? POSTFX_HUD_SNAPSHOT : POSTFX_NONE, depth, ao ? POSTFX_AO0 : POSTFX_NONE,
              air ? POSTFX_AIR0 : POSTFX_NONE, godlight ? POSTFX_SUN1 : POSTFX_NONE });
        if (depthOfField) {
            // A wide disc of samples, then a small one that fills the gaps between them.
            constexpr float kSamples = 160.0f;
            P[2][2] = s.dofNear;
            P[2][3] = s.dofFar;
            run(POSTFX_PASS_DOF, POSTFX_DOF, POSTFX_OUT, kSamples, 1.0f,
                { POSTFX_OUT, POSTFX_NONE, POSTFX_NONE, POSTFX_NONE, depth });
            run(POSTFX_PASS_DOF, POSTFX_OUT, POSTFX_DOF, 24.0f, 1.6f / sqrtf(kSamples),
                { POSTFX_DOF, POSTFX_NONE, POSTFX_NONE, POSTFX_NONE, depth });
            P[2][2] = s.zNear;
            P[2][3] = s.zFar;
        }
    }

    if (s.menuBlur) {
        RunBlurPasses(kMenuBlur, f.effects ? POSTFX_OUT : POSTFX_SOURCE, f.width, f.height, draw);
    }
}

} // namespace Fast
