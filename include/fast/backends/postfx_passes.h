#pragma once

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
    // Drawn by the passes. PostFxTexSize gives their sizes.
    POSTFX_HALF0,
    POSTFX_HALF1,
    POSTFX_QUARTER0,
    POSTFX_QUARTER1,
    POSTFX_AO0,
    POSTFX_AO1,
    POSTFX_OUT, // the frame with the effects on it
    POSTFX_MENU_HALF,
    POSTFX_MENU0,
    POSTFX_MENU1,
    POSTFX_MENU_SMOOTH, // the blurred menu background
    POSTFX_TEX_COUNT,
};
constexpr int kPostFxFirstTarget = POSTFX_HALF0;

enum PostFxPassType {
    POSTFX_PASS_BRIGHT,
    POSTFX_PASS_BLUR,
    POSTFX_PASS_DOWNSAMPLE,
    POSTFX_PASS_AO,
    POSTFX_PASS_AO_BLUR,
    POSTFX_PASS_COMPOSITE,
    POSTFX_PASS_COUNT,
};

// Shader inputs: 0 input, 1 half-size bloom, 2 quarter-size bloom, 3 HUD snapshot, 4 depth, 5 AO,
// 6 sky snapshot (the frame right after the skybox was drawn).
constexpr int kPostFxInputs = 7;

// Shader parameters, packed so the same layout serves every backend:
//  P[0] texel.xy, blur direction.xy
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
constexpr int kPostFxParams = 24;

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
};

inline bool PostFxWantsDepth(const PostFxSettings& s) {
    return s.ambientOcclusion || s.haze || (s.modernSky && s.skyAmount > 0.0f);
}

inline void PostFxTexSize(int tex, int w, int h, int& outW, int& outH) {
    int divide = 1;
    switch (tex) {
        case POSTFX_HALF0:
        case POSTFX_HALF1:
        case POSTFX_MENU_HALF:
        case POSTFX_MENU_SMOOTH:
            divide = 2;
            break;
        case POSTFX_QUARTER0:
        case POSTFX_QUARTER1:
        case POSTFX_MENU0:
        case POSTFX_MENU1:
            divide = 4;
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
    for (int i = 0; i < 8; i++) {
        P[18 + i / 4][i % 4] = s.mixHue[i];
        P[20 + i / 4][i % 4] = s.mixSaturation[i];
        P[22 + i / 4][i % 4] = s.mixLuminance[i];
    }
}

// Calls draw(const PostFxPass&, const float (&P)[24][4]) for every pass of this frame, in order.
// Afterwards the frame to show is POSTFX_OUT when f.effects is set (POSTFX_SOURCE otherwise), and
// the menu background is in POSTFX_MENU_SMOOTH when s.menuBlur is set.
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
        run(POSTFX_PASS_COMPOSITE, POSTFX_OUT, POSTFX_SOURCE, 0, 0,
            { POSTFX_SOURCE, s.bloom ? POSTFX_HALF0 : POSTFX_NONE, s.bloom ? POSTFX_QUARTER0 : POSTFX_NONE,
              f.hasHudSnapshot ? POSTFX_HUD_SNAPSHOT : POSTFX_NONE, depth, ao ? POSTFX_AO0 : POSTFX_NONE,
              f.hasSkySnapshot ? POSTFX_SKY_SNAPSHOT : POSTFX_NONE });
    }

    // Menu background: the shown frame blurred at a quarter of its size, then smoothed back up
    // to half size so it shows as a soft blur rather than blocks when stretched over the screen.
    if (s.menuBlur) {
        simple(POSTFX_PASS_DOWNSAMPLE, POSTFX_MENU_HALF, f.effects ? POSTFX_OUT : POSTFX_SOURCE, 0, 0);
        simple(POSTFX_PASS_DOWNSAMPLE, POSTFX_MENU0, POSTFX_MENU_HALF, 0, 0);
        for (int i = 0; i < 2; i++) {
            simple(POSTFX_PASS_BLUR, POSTFX_MENU1, POSTFX_MENU0, 1, 0);
            simple(POSTFX_PASS_BLUR, POSTFX_MENU0, POSTFX_MENU1, 0, 1);
        }
        simple(POSTFX_PASS_BLUR, POSTFX_MENU_HALF, POSTFX_MENU0, 0.5f, 0);
        simple(POSTFX_PASS_BLUR, POSTFX_MENU_SMOOTH, POSTFX_MENU_HALF, 0, 1);
    }
}

} // namespace Fast
