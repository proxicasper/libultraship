#pragma once

namespace Fast {

// Artist Hub shading: how the default shader lights models (see ShaderUsesNormals).
struct ShadingSettings {
    // Cel shading: light falls in flat bands with a hard edge, with a rim of light.
    bool cel = false;
    bool celScenery = false; // also shade rooms (drawn with G_EX_SCENERY), not just characters and objects
    float edge = 0.1f;       // how far round to the light a surface must face to be lit, 0..1
    float softness = 0.02f;  // half the width of the edge between light and shadow, 0..1
    float shadow = 0.25f;    // how much darker than the game's ambient light shadows are, 0..1
    float rim = 0.5f;        // a bright outline while the light is behind, 0..1

    // Material maps: <texture>_orm and _glow resources in mods. Textures without one look as they always did.
    bool materials = true;
    float shine = 1.0f; // strength of their reflections

    // Solid pixels say in their alpha how brightly they are lit. For the shadows Godlight casts: in one, a surface's
    // own shading goes away. Drawing the shadows sets alpha back to 1.
    bool tellLight = false;
    // How far real shadows replace the ones painted on the ground of some scenes, 0..1.
    float unpaintShadows = 0.0f;
    float evenLight = 1.0f; // without cel shading: how squarely the main light falls on level ground, 0..1
    // Artist views, for the world only: 0 as usual, 1 wireframe, 2 normals, 3 lighting only.
    int view = 0;
};

ShadingSettings& GetShadingSettings();

// The settings as the default shader takes them: edge, softness, shadow, rim; 0, shine, tellLight, evenLight.
inline void PackShading(const ShadingSettings& s, float out[8]) {
    const float values[8] = { s.edge, s.softness, s.shadow, s.rim, 0.0f, s.shine, s.tellLight ? 1.0f : 0.0f, s.evenLight };
    for (int i = 0; i < 8; i++) {
        out[i] = values[i];
    }
}

} // namespace Fast
