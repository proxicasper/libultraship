// Artist Hub screen effects for the Metal backend: bloom, ambient occlusion, distance haze, colour
// grading, the sky and the blurred menu background, run on the finished game frame before it is
// shown. The passes are listed in postfx_passes.h and the shader is in postfx_shader.h.
#ifdef __APPLE__

#include "fast/backends/gfx_metal.h"

#include <string>

#include <Metal/Metal.hpp>
#include <spdlog/spdlog.h>

#include "fast/backends/postfx_passes.h"
#include "fast/backends/postfx_shader.h"

namespace Fast {

// Device objects for the screen effects, kept by the renderer.
struct PostFxMetal {
    bool initialized = false;
    bool failed = false;
    MTL::RenderPipelineState* pipelines[POSTFX_PASS_COUNT] = {};
    // Bound where a pass has no texture: every texture the shader names must be there.
    MTL::Texture* noTexture = nullptr;
    MTL::Texture* noDepth = nullptr;

    int width = 0, height = 0;
    MTL::Texture* targets[POSTFX_TEX_COUNT] = {};
    // The menu is drawn before the game's frame, so for one frame after a resize it still uses the
    // old background.
    MTL::Texture* retiredMenuBackdrop = nullptr;

    int depthWidth = 0, depthHeight = 0;
    MTL::Texture* depth = nullptr;
};

namespace {

constexpr MTL::PixelFormat kColorFormat = MTL::PixelFormatBGRA8Unorm;

// The shader's functions and the textures they use live in one struct, since Metal has no global
// textures.
const char* kPostFxMslHead = R"MSL(
#include <metal_stdlib>
using namespace metal;
#define lerp mix
#define frac fract
#define FX_LOOP
#define FX_BRANCH
#define TEX(t, uv) t.sample(kLinear, uv, level(0.0))
#define DEPTH(uv) uTex4.sample(kNearest, uv, level(0.0))
constexpr sampler kLinear(filter::linear, address::clamp_to_edge);
constexpr sampler kNearest(filter::nearest, address::clamp_to_edge);

struct PostFx {
    constant float4* P;
    texture2d<float> uTex0;
    texture2d<float> uTex1;
    texture2d<float> uTex2;
    texture2d<float> uTex3;
    depth2d<float> uTex4;
    texture2d<float> uTex5;
    texture2d<float> uTex6;
    texture2d<float> uTex7;
)MSL";

const char* kPostFxMslTail = R"MSL(
};

struct PostFxVertex {
    float4 position [[position]];
    float2 uv;
};

vertex PostFxVertex postFxVertex(uint id [[vertex_id]]) {
    PostFxVertex out;
    out.uv = float2(float((id << 1) & 2), float(id & 2));
    // Row 0 is the top of the screen.
    out.position = float4(out.uv.x * 2.0 - 1.0, 1.0 - out.uv.y * 2.0, 0.0, 1.0);
    return out;
}

fragment float4 postFxFragment(PostFxVertex in [[stage_in]], constant float4* params [[buffer(0)]],
                               texture2d<float> t0 [[texture(0)]], texture2d<float> t1 [[texture(1)]],
                               texture2d<float> t2 [[texture(2)]], texture2d<float> t3 [[texture(3)]],
                               depth2d<float> t4 [[texture(4)]], texture2d<float> t5 [[texture(5)]],
                               texture2d<float> t6 [[texture(6)]], texture2d<float> t7 [[texture(7)]]) {
    PostFx fx;
    fx.P = params;
    fx.uTex0 = t0;
    fx.uTex1 = t1;
    fx.uTex2 = t2;
    fx.uTex3 = t3;
    fx.uTex4 = t4;
    fx.uTex5 = t5;
    fx.uTex6 = t6;
    fx.uTex7 = t7;
    return fx.postFxMain(in.uv, in.position.xy);
}
)MSL";

NS::String* ToNs(const char* text) {
    return NS::String::string(text, NS::UTF8StringEncoding);
}

void Replace(MTL::Texture*& texture, MTL::Texture* with) {
    if (texture != nullptr) {
        texture->release();
    }
    texture = with;
}

MTL::Texture* MakeTexture(MTL::Device* device, MTL::PixelFormat format, int w, int h, MTL::TextureUsage usage) {
    MTL::TextureDescriptor* desc = MTL::TextureDescriptor::texture2DDescriptor(format, w, h, false);
    desc->setStorageMode(MTL::StorageModePrivate);
    desc->setUsage(usage);
    return device->newTexture(desc);
}

MTL::RenderPipelineState* MakePipeline(MTL::Device* device, int pass) {
    const std::string source = "#define PASS " + std::to_string(pass) + "\n" + kPostFxMslHead + kPostFxShaderSky +
                               kPostFxShaderGrade + kPostFxShaderMain + kPostFxMslTail;
    NS::Error* error = nullptr;
    MTL::Library* library = device->newLibrary(ToNs(source.c_str()), nullptr, &error);
    if (library == nullptr) {
        SPDLOG_ERROR("[effects] shader (pass {}) failed to compile: {}", pass,
                     error != nullptr ? error->localizedDescription()->utf8String() : "no details");
        return nullptr;
    }
    MTL::Function* vertexFunction = library->newFunction(ToNs("postFxVertex"));
    MTL::Function* fragmentFunction = library->newFunction(ToNs("postFxFragment"));
    MTL::RenderPipelineDescriptor* desc = MTL::RenderPipelineDescriptor::alloc()->init();
    desc->setVertexFunction(vertexFunction);
    desc->setFragmentFunction(fragmentFunction);
    desc->colorAttachments()->object(0)->setPixelFormat(kColorFormat);
    error = nullptr;
    MTL::RenderPipelineState* pipeline = device->newRenderPipelineState(desc, &error);
    if (pipeline == nullptr) {
        SPDLOG_ERROR("[effects] pipeline (pass {}) failed: {}", pass,
                     error != nullptr ? error->localizedDescription()->utf8String() : "no details");
    }
    desc->release();
    vertexFunction->release();
    fragmentFunction->release();
    library->release();
    return pipeline;
}

bool InitEffects(MTL::Device* device, PostFxMetal& fx) {
    for (int i = 0; i < POSTFX_PASS_COUNT; i++) {
        fx.pipelines[i] = MakePipeline(device, i);
        if (fx.pipelines[i] == nullptr) {
            return false;
        }
    }
    fx.noTexture = MakeTexture(device, kColorFormat, 1, 1, MTL::TextureUsageShaderRead);
    fx.noDepth = MakeTexture(device, MTL::PixelFormatDepth32Float, 1, 1, MTL::TextureUsageShaderRead);
    return fx.noTexture != nullptr && fx.noDepth != nullptr;
}

// One full-screen pass into `target`, reading from `textures`.
void DrawPass(MTL::CommandBuffer* commands, const PostFxMetal& fx, const PostFxPass& pass, MTL::Texture* target,
              MTL::Texture* const (&textures)[POSTFX_TEX_COUNT], const float (&params)[kPostFxParams][4]) {
    MTL::RenderPassDescriptor* desc = MTL::RenderPassDescriptor::renderPassDescriptor();
    desc->colorAttachments()->object(0)->setTexture(target);
    desc->colorAttachments()->object(0)->setLoadAction(MTL::LoadActionDontCare);
    desc->colorAttachments()->object(0)->setStoreAction(MTL::StoreActionStore);
    MTL::RenderCommandEncoder* encoder = commands->renderCommandEncoder(desc);
    encoder->setLabel(ToNs("Effects Pass"));
    encoder->setRenderPipelineState(fx.pipelines[pass.type]);
    encoder->setFragmentBytes(params, sizeof(params), 0);
    for (int i = 0; i < kPostFxInputs; i++) {
        MTL::Texture* input = textures[pass.inputs[i]];
        // Input 4 is the depth.
        encoder->setFragmentTexture(input != nullptr ? input : (i == 4 ? fx.noDepth : fx.noTexture), i);
    }
    encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
    encoder->endEncoding();
}

} // namespace

void* GfxRenderingAPIMetal::PostProcess(int fbId, const PostFxSettings& s) {
    const FramebufferMetal& fb = mFramebuffers[fbId];
    const TextureDataMetal& source = mTextures[fb.mTextureId];
    const int w = (int)source.width, h = (int)source.height;
    const bool effects = s.runEffects && s.Any();
    if (mPostFx == nullptr) {
        mPostFx = new PostFxMetal();
    }
    PostFxMetal& fx = *mPostFx;
    Replace(fx.retiredMenuBackdrop, nullptr);

    // The passes go into the window's command buffer: it runs after the game's frame and its
    // snapshots, and before the menu is drawn on top.
    FramebufferMetal& screen = mFramebuffers[0];
    if (source.texture == nullptr || w < 16 || h < 16 || fx.failed || (!effects && !s.menuBlur) ||
        screen.mCommandBuffer == nullptr || screen.mCommandEncoder == nullptr) {
        return GetFramebufferTextureId(fbId);
    }
    auto giveUp = [&]() {
        fx.failed = true;
        SPDLOG_ERROR("[effects] screen effects disabled: setup failed");
        GetPostFxSettings().menuBackdrop = 0;
        return GetFramebufferTextureId(fbId);
    };
    if (!fx.initialized) {
        fx.initialized = true;
        if (!InitEffects(mDevice, fx)) {
            return giveUp();
        }
    }
    if (fx.width != w || fx.height != h) {
        fx.retiredMenuBackdrop = fx.targets[POSTFX_MENU_SMOOTH];
        fx.targets[POSTFX_MENU_SMOOTH] = nullptr;
        bool made = true;
        for (int i = kPostFxFirstTarget; i < POSTFX_TEX_COUNT; i++) {
            int tw, th;
            PostFxTexSize(i, w, h, tw, th);
            Replace(fx.targets[i], MakeTexture(mDevice, kColorFormat, tw, th,
                                               MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead));
            made = made && fx.targets[i] != nullptr;
        }
        if (!made) {
            return giveUp();
        }
        fx.width = w;
        fx.height = h;
    }

    auto snapshotOf = [&](int id) -> MTL::Texture* {
        if (id < 0 || (size_t)id >= mFramebuffers.size()) {
            return nullptr;
        }
        const TextureDataMetal& snap = mTextures[mFramebuffers[id].mTextureId];
        return snap.width == source.width && snap.height == source.height ? snap.texture : nullptr;
    };

    screen.mCommandEncoder->endEncoding();
    MTL::CommandBuffer* commands = screen.mCommandBuffer;

    // Depth (for AO, haze and finding the sky): a copy, so it can be kept while the game is paused.
    // Those effects are skipped with MSAA, as on the other backends.
    bool hasDepth = false;
    const bool wantDepth = effects && PostFxWantsDepth(s);
    if (wantDepth && s.freezeDepth) {
        hasDepth = fx.depth != nullptr && fx.depthWidth == w && fx.depthHeight == h;
    } else if (wantDepth && fb.mHasDepthBuffer && fb.mDepthTexture != nullptr && fb.mMsaaLevel <= 1) {
        if (fx.depthWidth != w || fx.depthHeight != h) {
            Replace(fx.depth,
                    MakeTexture(mDevice, MTL::PixelFormatDepth32Float, w, h, MTL::TextureUsageShaderRead));
            fx.depthWidth = w;
            fx.depthHeight = h;
        }
        if (fx.depth != nullptr) {
            MTL::BlitCommandEncoder* blit = commands->blitCommandEncoder();
            blit->setLabel(ToNs("Effects Depth Copy"));
            blit->copyFromTexture(fb.mDepthTexture, fx.depth);
            blit->endEncoding();
            hasDepth = true;
        }
    }

    MTL::Texture* textures[POSTFX_TEX_COUNT];
    for (int i = 0; i < POSTFX_TEX_COUNT; i++) {
        textures[i] = fx.targets[i];
    }
    textures[POSTFX_SOURCE] = source.texture;
    textures[POSTFX_HUD_SNAPSHOT] = snapshotOf(s.hudSnapshotFb);
    textures[POSTFX_SKY_SNAPSHOT] = PostFxWantsSky(s) ? snapshotOf(s.skySnapshotFb) : nullptr;
    textures[POSTFX_DEPTH] = hasDepth ? fx.depth : nullptr;

    const PostFxFrame frame = { w,
                                h,
                                effects,
                                textures[POSTFX_HUD_SNAPSHOT] != nullptr,
                                textures[POSTFX_SKY_SNAPSHOT] != nullptr,
                                hasDepth };
    RunPostFxPasses(s, frame, [&](const PostFxPass& pass, const float(&params)[kPostFxParams][4]) {
        DrawPass(commands, fx, pass, textures[pass.target], textures, params);
    });

    // Carry on drawing to the window where it was left. The descriptor already loads what is there.
    screen.mCommandEncoder = commands->renderCommandEncoder(screen.mRenderPassDescriptor);
    screen.mCommandEncoder->setLabel(ToNs("FrameBuffer 0 Command Encoder After Effects"));
    screen.mCommandEncoder->setDepthClipMode(MTL::DepthClipModeClamp);
    screen.mHasBoundVertexShader = false;
    screen.mHasBoundFragShader = false;
    screen.mLastShaderProgram = nullptr;
    for (int i = 0; i < SHADER_MAX_TEXTURES; i++) {
        screen.mLastBoundTextures[i] = nullptr;
        screen.mLastBoundSamplers[i] = nullptr;
    }
    screen.mLastDepthTest = -1;
    screen.mLastDepthMask = -1;
    screen.mLastZmodeDecal = -1;

    if (s.menuBlur) {
        GetPostFxSettings().menuBackdrop = (uintptr_t)fx.targets[POSTFX_MENU_SMOOTH];
    }
    return effects ? (void*)fx.targets[POSTFX_OUT] : GetFramebufferTextureId(fbId);
}

void GfxRenderingAPIMetal::DrawSky(int fbId, int drawingFbId, const PostFxSettings& s) {
    if (mPostFx == nullptr) {
        mPostFx = new PostFxMetal();
    }
    PostFxMetal& fx = *mPostFx;
    const TextureDataMetal& target = mTextures[mFramebuffers[fbId].mTextureId];
    FramebufferMetal& drawing = mFramebuffers[drawingFbId];
    if (fx.failed || target.texture == nullptr || drawing.mCommandBuffer == nullptr ||
        drawing.mCommandEncoder == nullptr) {
        return;
    }
    if (!fx.initialized) {
        fx.initialized = true;
        if (!InitEffects(mDevice, fx)) {
            fx.failed = true;
            SPDLOG_ERROR("[effects] screen effects disabled: setup failed");
            return;
        }
    }
    const PostFxPass pass = { POSTFX_PASS_SKY, POSTFX_OUT, (int)target.width, (int)target.height, {} };
    MTL::Texture* const textures[POSTFX_TEX_COUNT] = {};
    float params[kPostFxParams][4] = {};
    FillSkyParams(s, pass.width, pass.height, params);
    // In the command buffer of the frame being drawn, so the sky is there when the frame uses it.
    drawing.mCommandEncoder->endEncoding();
    DrawPass(drawing.mCommandBuffer, fx, pass, target.texture, textures, params);
    ResumeEncoder(drawingFbId);
}

} // namespace Fast

#endif
