#pragma once

#include <functional>
#include <stdint.h>

#include <unordered_map>
#include <set>
#include "imconfig.h"
#include "fast/Grass.h"
#include "fast/Water.h"
#include "fast/PostFx.h"

namespace Fast {
struct ShaderProgram;

struct GfxClipParameters {
    bool z_is_from_0_to_1;
    bool invertY;
};

enum FilteringMode { FILTER_THREE_POINT, FILTER_LINEAR, FILTER_NONE };

// A hash function used to hash a: pair<float, float>
struct hash_pair_ff {
    size_t operator()(const std::pair<float, float>& p) const {
        const auto hash1 = std::hash<float>{}(p.first);
        const auto hash2 = std::hash<float>{}(p.second);

        // If hash1 == hash2, their XOR is zero.
        return (hash1 != hash2) ? hash1 ^ hash2 : hash1;
    }
};

class GfxRenderingAPI {
  public:
    virtual ~GfxRenderingAPI() = default;
    virtual const char* GetName() = 0;
    virtual int GetMaxTextureSize() = 0;
    virtual GfxClipParameters GetClipParameters() = 0;
    virtual void UnloadShader(ShaderProgram* oldPrg) = 0;
    virtual void LoadShader(ShaderProgram* newPrg) = 0;
    virtual void ClearShaderCache() = 0;
    virtual ShaderProgram* CreateAndLoadNewShader(uint64_t shaderId0, uint64_t shaderId1) = 0;
    virtual ShaderProgram* LookupShader(uint64_t shaderId0, uint64_t shaderId1) = 0;
    virtual void ShaderGetInfo(ShaderProgram* prg, uint8_t* numInputs, bool usedTextures[2]) = 0;
    // True when this program takes the per-vertex normal and tangent-space light attributes
    // (see CCFeaturesUseNormals) and samples a normal map from texture slot SHADER_NORMAL_TEXTURE.
    virtual bool ShaderUsesNormals(ShaderProgram* prg) {
        return false;
    }
    virtual uint32_t NewTexture() = 0;
    virtual void SelectTexture(int tile, uint32_t textureId) = 0;
    virtual void UploadTexture(const uint8_t* rgba32Buf, uint32_t width, uint32_t height) = 0;
    virtual void SetSamplerParameters(int sampler, bool linear_filter, uint32_t cms, uint32_t cmt) = 0;
    virtual void SetDepthTestAndMask(bool depth_test, bool z_upd) = 0;
    virtual void SetZmodeDecal(bool decal) = 0;
    // Artist views (fast/Shading.h): backends that don't have them draw as usual.
    virtual void SetArtistView(int view) {
        mArtistView = view;
    }
    virtual void SetViewport(int x, int y, int width, int height) = 0;
    virtual void SetScissor(int x, int y, int width, int height) = 0;
    virtual void SetUseAlpha(bool useAlpha) = 0;
    virtual void DrawTriangles(float buf_vbo[], size_t buf_vbo_len, size_t buf_vbo_num_tris) = 0;
    virtual void Init() = 0;
    virtual void OnResize() = 0;
    virtual void StartFrame() = 0;
    virtual void EndFrame() = 0;
    virtual void FinishRender() = 0;
    virtual int CreateFramebuffer() = 0;
    virtual void UpdateFramebufferParameters(int fb_id, uint32_t width, uint32_t height, uint32_t msaa_level,
                                             bool opengl_invertY, bool render_target, bool has_depth_buffer,
                                             bool can_extract_depth) = 0;
    virtual void StartDrawToFramebuffer(int fbId, float noiseScale) = 0;
    virtual void CopyFramebuffer(int fbDstId, int fbSrcId, int srcX0, int srcY0, int srcX1, int srcY1, int dstX0,
                                 int dstY0, int dstX1, int dstY1) = 0;
    virtual void ClearFramebuffer(bool color, bool depth) = 0;
    virtual void ClearDepthRegion(int x, int y, int w, int h) {
        // Default: full depth clear. Backends that support scissored depth clears
        // (e.g. OpenGL) should override for a more precise partial clear.
        ClearFramebuffer(false, true);
    }
    virtual void ReadFramebufferToCPU(int fbId, uint32_t width, uint32_t height, uint16_t* rgba16Buf) = 0;
    virtual void ResolveMSAAColorBuffer(int fbIdTarger, int fbIdSrc) = 0;
    virtual std::unordered_map<std::pair<float, float>, uint16_t, hash_pair_ff>
    GetPixelDepth(int fb_id, const std::set<std::pair<float, float>>& coordinates) = 0;
    virtual void* GetFramebufferTextureId(int fbId) = 0;
    // Artist Hub screen effects: process framebuffer fbId and return the texture to show
    // instead. Backends without effects return the framebuffer's own texture.
    // Reads a finished picture (what PostProcess returned) as RGBA, top row first. False when that isn't possible.
    virtual bool ReadPicture(void* texture, uint32_t width, uint32_t height, std::vector<uint8_t>& rgba) {
        return false;
    }
    // The same without waiting: hands over the pictures asked for earlier as they arrive, with the number they were
    // asked for with, then asks for this one. Without a texture it waits for all that are still on their way.
    virtual bool FilmPicture(void* texture, uint32_t width, uint32_t height, int64_t number,
                             const std::function<void(const uint8_t* rgba, int64_t number)>& arrived) {
        return false;
    }
    virtual void* PostProcess(int fbId, const PostFxSettings& settings) {
        return GetFramebufferTextureId(fbId);
    }
    // Artist Hub: blurs the picture in framebuffer fbId where it is (dual Kawase blur).
    // Each whole step of strength doubles the blur.
    virtual void BlurFramebuffer(int fbId, float strength) {
    }
    // Artist Hub: draws the modern sky into framebuffer fbId, in the middle of the game's frame.
    // drawingFbId is the framebuffer the game is drawing to, which carries on afterwards.
    virtual void DrawSky(int fbId, int drawingFbId, const PostFxSettings& settings) {
    }
    // Artist Hub: draws the shadow map (settings.shadow says from where) and darkens framebuffer fbId, which the
    // game is drawing to, where the light doesn't reach. False when it can't, e.g. with MSAA.
    virtual bool DrawShadows(int fbId, const ShadowCasters& casters, const PostFxSettings& settings) {
        return false;
    }
    // Artist Hub: draws the painted grass in frame.ranges into the framebuffer, viewport and scissor in use.
    virtual void DrawGrass(const GrassField& field, const GrassFrame& frame) {
    }
    // Artist Hub: over the ground it grows on, the grass's colour where plants are left out, and its shade.
    virtual void DrawGrassGround(const GrassField& field, const GrassFrame& frame) {
    }
    // Artist Hub: keeps a copy of framebuffer fbId before its water is drawn, with its depth the first time in a
    // picture. False when it can't, e.g. with MSAA.
    virtual bool PrepareWater(int fbId, bool first) {
        return false;
    }
    // Artist Hub: draws over the water in framebuffer fbId, in the viewport and scissor in use.
    virtual void DrawWater(int fbId, const WaterField& field, const WaterFrame& frame) {
    }
    // Artist Hub: the same for mist, over everything drawn so far.
    // The Artist Hub's waterfalls, in place of the game's. water: the surfaces in view, which hide what's below them.
    virtual bool DrawsWaterfalls(int fbId) {
        return false;
    }
    virtual void DrawWaterfalls(int fbId, const std::vector<Waterfall>& falls, const WaterField& field,
                                const WaterFrame& water) {
    }
    virtual void DrawMist(int fbId, const std::vector<MistBank>& banks, const WaterField& field,
                          const WaterFrame& frame) {
    }
    virtual void SelectTextureFb(int fbId) = 0;
    virtual void DeleteTexture(uint32_t texId) = 0;
    virtual void SetTextureFilter(FilteringMode mode) = 0;
    virtual FilteringMode GetTextureFilter() = 0;
    virtual void SetSrgbMode() = 0;
    virtual ImTextureID GetTextureById(int id) = 0;
    virtual void SetCurrentPrimDepth(float depth) = 0;

  protected:
    int8_t mCurrentDepthTest = 0;
    int8_t mCurrentDepthMask = 0;
    int8_t mCurrentZmodeDecal = 0;
    int8_t mLastDepthTest = -1;
    int8_t mLastDepthMask = -1;
    int8_t mLastZmodeDecal = -1;
    int mArtistView = 0;
    bool mSrgbMode = false;
    float mCurrentPrimDepth = 0.0f;
    bool mPrimDepthDirty = true;
};
} // namespace Fast
