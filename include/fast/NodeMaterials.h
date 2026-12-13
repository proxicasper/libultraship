#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace Fast {

// Node materials: a mod's Blender shader nodes, exported as a short program in the language the OpenGL,
// DirectX and Metal shaders share. They live next to the texture they replace, as <texture path>_nodes:
//
//     SHIPNODES 1
//     image <texture resource path> repeat|clamp|mirror     (up to 8: nodeImage0, nodeImage1...)
//     ---
//     float3 a = ndLinear(nodeImage0(nodeUV).rgb);
//     nodeColor = a;
//
// The default shader describes what a program can read and what it sets.
struct NodeMaterial {
    std::string path;
    std::string code;
    struct Image {
        std::string path;
        uint32_t wrap; // G_TX_* flags
    };
    std::vector<Image> images;
    bool broken = false; // didn't compile: the material looks as if it had no nodes
};

constexpr size_t MAX_NODE_IMAGES = 8;

// Reads the text of a _nodes file. Returns false, with the reason in error, when it isn't one this version can
// use. Programs are a list of plain statements: anything that could loop or change the shader around them is
// refused.
bool ParseNodeMaterial(const std::string& text, NodeMaterial& material, std::string& error);

// The number of the program for a texture, 0 when it has none (or it didn't work).
int FindNodeMaterial(const std::string& texturePath);
bool HasNodeMaterials();
const NodeMaterial* GetNodeMaterial(int id);
void DisableNodeMaterial(int id, const std::string& reason);

} // namespace Fast
