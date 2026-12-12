#pragma once

namespace Fast {

// Artist Hub cel shading: the lights on lit models fall in flat bands with a hard edge, with a rim
// of light and brushed highlights. Drawn by the default shader (see ShaderUsesNormals).
struct CelShadingSettings {
    bool enabled = false;
    bool scenery = false;    // also shade rooms (drawn with G_EX_SCENERY), not just characters and objects
    float edge = 0.1f;       // how far round to the light a surface must face to be lit, 0..1
    float softness = 0.02f;  // half the width of the edge between light and shadow, 0..1
    float shadow = 0.25f;    // how much darker than the game's ambient light shadows are, 0..1
    float rim = 0.5f;        // light along outlines, 0..1
    float highlight = 0.5f;  // brushed highlights, 0..1
};

CelShadingSettings& GetCelShadingSettings();

// The settings as the default shader takes them: edge, softness, shadow, rim; highlight, 0, 0, 0.
inline void PackCelShading(const CelShadingSettings& s, float out[8]) {
    const float values[8] = { s.edge, s.softness, s.shadow, s.rim, s.highlight, 0.0f, 0.0f, 0.0f };
    for (int i = 0; i < 8; i++) {
        out[i] = values[i];
    }
}

} // namespace Fast
