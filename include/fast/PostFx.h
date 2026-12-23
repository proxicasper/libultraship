#pragma once

#include <cstdint>
#include "fast/SunShadows.h"

// Artist Hub screen effects: settings the game fills in each frame, read by the
// interpreter, applied by the rendering backend after the world (and HUD) are drawn.

namespace Fast {

// A direction the game sets every step, so pictures drawn in between can show it on the way there.
struct MovingDirection {
    float before[3] = { 0.0f, 1.0f, 0.0f };
    float now[3] = { 0.0f, 1.0f, 0.0f };

    // `to` is a unit vector. After a jump, such as a change of time, it doesn't travel.
    void Set(const float to[3]) {
        const bool jump = now[0] * to[0] + now[1] * to[1] + now[2] * to[2] < 0.999f;
        for (int i = 0; i < 3; i++) {
            before[i] = jump ? to[i] : now[i];
            now[i] = to[i];
        }
    }
    void At(float t, float out[3]) const {
        for (int i = 0; i < 3; i++) {
            out[i] = before[i] + (now[i] - before[i]) * t;
        }
    }
    void Arrive() {
        for (int i = 0; i < 3; i++) {
            before[i] = now[i];
        }
    }
};

struct PostFxSettings {
    // Set by the game for frames that draw the world; effects are skipped otherwise
    // (title screen, file select).
    bool active = false;
    // The world on screen is a saved picture (pause menu background) with no depth of its own:
    // keep using the depth of the last real frame, which is the frame in the picture.
    bool freezeDepth = false;
    // Counted up by the game for every world frame it draws; effects switch off when it
    // stops (e.g. back on the title screen).
    unsigned int worldFrame = 0;
    // Set by the renderer each frame: whether the screen effects run this frame.
    bool runEffects = false;

    // Blurred menu background. The menu counts menuBlurRequest up every frame it is open; the
    // renderer then makes menuBackdrop, a blurred copy of the shown frame (a texture for the
    // UI, 0 when there is none). gameImageMin/Max are where the game image sits on screen.
    unsigned int menuBlurRequest = 0;
    bool menuBlur = false;
    uintptr_t menuBackdrop = 0;
    // Artist Hub: the framebuffer holding the picture of the world behind the pause menu, or -1.
    // The renderer blurs it every time the game copies the world into it.
    int pauseBlurFb = -1;
    float pauseBlurStrength = 3.0f; // each whole step doubles the blur
    float gameImageMin[2] = { 0.0f, 0.0f };
    float gameImageMax[2] = { 0.0f, 0.0f };

    bool bloom = true;
    float bloomStrength = 0.37f;
    float bloomThreshold = 0.04f;
    float bloomRadius = 0.59f;

    bool ambientOcclusion = false;
    float aoStrength = 1.0f;
    float aoRadius = 8.0f;

    bool haze = true;
    float hazeAmount = 0.78f;
    float hazeDistance = 4646.8f;
    float hazeStart = 0.0f;

    // Godlight: beams of sunlight past whatever stands between the camera and the sun.
    bool godlight = false;
    float godlightStrength = 0.6f;
    float godlightLength = 0.6f;  // how far the beams reach, in screen heights
    float godlightWeather = 1.0f; // 0..1, set by the game: 0 when it is overcast
    // Its shadows. The light is set by the game: the sun or moon outdoors, the brighter light of a room indoors.
    float shadowStrength = 0.8f;
    float shadowContrast = 1.0f; // 0..1: 0 while no light is the main one (dawn, dusk) or it is overcast
    float toLight[3] = { 0.0f, 1.0f, 0.0f }; // set by the renderer for every drawn frame, from lightPath
    MovingDirection lightPath;
    float lightColor[3] = { 1.0f, 1.0f, 1.0f };
    float shadowEvenLight = 0.9f; // how much of its colour reaches a surface lit by it
    // How bright level ground is, 1: fully lit. Less when the sun is low, and shadows get darker along with it, or
    // they would fade away at dawn and dusk.
    float shadowLevel = 1.0f;
    float shadeColor[3] = { 0.4f, 0.4f, 0.4f }; // all other light: what is left in a shadow
    bool lightBeams = false;                    // the light also shows in the air (outdoors)
    ShadowLamp lamp;                            // the strongest lamp near the player
    ShadowFrame shadow;                         // set by the renderer

    bool grading = false;
    float saturation = 1.15f;
    float warmth = 0.03f;
    float vignette = 0.10f;
    float highlights = 0.05f;
    float selectiveColor = 1.0f; // scales the per-hue tweaks below
    float yellowShift = 0.012f;  // hue shift of yellows toward orange
    float yellowDesaturate = 0.07f;
    float redBoost = 0.15f;
    float goldenHour = 0.0f; // 0..1, already weighted by the time of day
    float night = 0.0f;      // 0..1, already weighted by the time of day

    // Lightroom-style adjustments, all 0 = unchanged. Exposure in stops; the rest -1..1.
    bool adjust = false;
    float exposure = 0.0f;
    float contrast = 0.0f;
    float highlightsAdjust = 0.0f;
    float shadows = 0.0f;
    float whites = 0.0f;
    float blacks = 0.0f;
    float temperature = 0.0f;
    float tint = 0.0f;
    float vibrance = 0.0f;
    float saturationAdjust = 0.0f;
    // Colour mixer, -1..1 per hue band: red, orange, yellow, green, aqua, blue, purple, magenta.
    // Hue shifts toward the neighbouring bands; saturation and luminance scale that band only.
    float mixHue[8] = {};
    float mixSaturation[8] = {};
    float mixLuminance[8] = {};

    // Framebuffer holding the world before the HUD was drawn, or -1. Pixels that
    // differ from it are HUD and are left out of the effects.
    int hudSnapshotFb = -1;
    // The frame right after the skybox was drawn, before any scenery; -1 when there is no sky.
    int skySnapshotFb = -1;

    // Sky drawn by the effects in place of the game's (outdoor skies only). Colours are set by
    // the game for the time of day; the camera basis turns screen pixels into view directions
    // (game space, +Y up) so the clouds stay fixed in the sky.
    bool modernSky = false; // the procedural sky, independent of the colour grade
    float skyAmount = 0.0f; // 0 = the game's own sky
    float skyZenith[3] = { 0.3f, 0.6f, 0.95f };
    float skyHorizon[3] = { 0.78f, 0.9f, 1.0f };
    float cloudColor[3] = { 0.97f, 0.98f, 1.0f };
    float cloudCover = 0.0f; // 0..1
    float starsVisible = 0.0f; // 0..1, night only
    // Sun, drawn by the effects (the game's own sun is hidden while they draw the sky).
    float sunDirection[3] = { 0.0f, 1.0f, 0.0f }; // game space, +Y up; set by the renderer, from sunPath
    MovingDirection sunPath;
    // The game rounds the directions its sun and moon shine in to whole numbers, which jump about. Lights that come
    // from sunLightRounded, or the opposite way, come from the exact sunPath instead.
    bool exactSunLight = false;
    int8_t sunLightRounded[3] = { 0, 0, 0 };
    float sunVisible = 0.0f;                     // 0..1
    // Set by the renderer for every drawn frame (so they follow frame interpolation), from the
    // camera matrix in use when the sky snapshot is copied. View direction through screen
    // position (x, y) in -1..1, +y up: camForward + x * camRight + y * camUp.
    bool haveCamera = false;
    float skyTime = 0.0f; // seconds, for drifting clouds
    float camForward[3] = { 0.0f, 0.0f, -1.0f };
    float camRight[3] = { 1.0f, 0.0f, 0.0f };
    float camUp[3] = { 0.0f, 1.0f, 0.0f };

    // Depth of field, for photo mode (PhotoMode.cpp) and the ocarina (OcarinaCamera.cpp).
    bool depthOfField = false;
    float dofFocus = 200.0f; // distance to what's in focus, in game units
    float dofRange = 20.0f;  // how far in front of and behind it things are sharp too
    float dofBlur = 0.015f;  // how far a point far behind it spreads, in screen heights
    float dofNear = 10.0f, dofFar = 12800.0f; // the camera's
    float dofBars = 0.0f; // the height of each black bar above and below the picture, in screen heights: kept sharp

    bool water = false; // Water.h: needs the picture so far, like the rest here

    // Depth range used to turn the depth buffer into distances (game units).
    float zNear = 10.0f;
    float zFar = 12800.0f;

    bool Any() const {
        return active && (bloom || ambientOcclusion || haze || godlight || grading || adjust || modernSky ||
                          depthOfField || water);
    }
};

PostFxSettings& GetPostFxSettings();

} // namespace Fast
