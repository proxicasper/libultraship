#pragma once

#include <chrono>

namespace Fast {

// Artist Hub shading: how the default shader lights models (see ShaderUsesNormals).
struct ShadingSettings {
    // Cel shading: light falls in flat bands with a hard edge, with a rim of light and brushed
    // highlights.
    bool cel = false;
    bool celScenery = false; // also shade rooms (drawn with G_EX_SCENERY), not just characters and objects
    float edge = 0.1f;       // how far round to the light a surface must face to be lit, 0..1
    float softness = 0.02f;  // half the width of the edge between light and shadow, 0..1
    float shadow = 0.25f;    // how much darker than the game's ambient light shadows are, 0..1
    float rim = 0.5f;        // light along outlines, 0..1
    float highlight = 0.5f;  // brushed highlights, 0..1

    // Material maps: <texture>_orm resources in mods. Textures without one look as they always did.
    bool materials = true;
    float shine = 1.0f; // strength of their reflections
};

ShadingSettings& GetShadingSettings();

// Time for moving node materials.
inline float ShadingSeconds() {
    using namespace std::chrono;
    const auto now = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    return (float)(now % 3600000) / 1000.0f;
}

// The settings as the default shader takes them: edge, softness, shadow, rim; highlight, shine, seconds, 0.
// Seconds go round after an hour, so that they stay precise.
inline void PackShading(const ShadingSettings& s, float out[8]) {
    const float values[8] = { s.edge, s.softness, s.shadow, s.rim, s.highlight, s.shine, ShadingSeconds(), 0.0f };
    for (int i = 0; i < 8; i++) {
        out[i] = values[i];
    }
}

} // namespace Fast
