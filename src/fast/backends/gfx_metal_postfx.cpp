// Artist Hub screen effects for the Metal backend: bloom, ambient occlusion, distance haze, colour
// grading, the sky and the blurred menu background, run on the finished game frame before it is
// shown. The passes are listed in postfx_passes.h and the shader is in postfx_shader.h.
#ifdef __APPLE__

#include "fast/backends/gfx_metal.h"

#include <cstddef>
#include <cstring>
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
    bool justRetired = false;

    int depthWidth = 0, depthHeight = 0;
    MTL::Texture* depth = nullptr;

    // Shadows
    bool shadowsReady = false;
    bool shadowsFailed = false;
    MTL::RenderPipelineState* casterPipeline = nullptr;
    MTL::DepthStencilState* casterDepthState = nullptr;
    MTL::Texture* shadowMap = nullptr;
    MTL::Texture* picture = nullptr; // a copy of the game's picture, to read while it is drawn to
    MTL::Texture* shadowDepth = nullptr;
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

// Draws what casts shadows into the shadow map, as seen from the light.
const char* kCasterMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct CasterParams {
    float4 view[4]; // ShadowMapView: across, depth
    float4 near;    // x: zNear, y: 1 for cut-outs
};

struct CasterVertex {
    packed_float3 pos;
    packed_float2 uv;
};

struct Caster {
    float4 position [[position]];
    float2 uv;
    float depth;
};

vertex Caster casterVertex(uint id [[vertex_id]], const device CasterVertex* vertices [[buffer(0)]],
                           constant CasterParams& params [[buffer(1)]]) {
    Caster out;
    float4 p = float4(float3(vertices[id].pos), 1.0);
    float w = dot(params.view[2], p);
    out.uv = float2(vertices[id].uv);
    // Whatever is nearer to the sun than the map reaches still casts its shadow.
    out.depth = max(dot(params.view[3], p), 0.0);
    // Row 0 of the map is v = 0, at the top.
    out.position = float4(dot(params.view[0], p) * 2.0 - w, w - dot(params.view[1], p) * 2.0,
                          params.near.x > 0.0 ? w - params.near.x : out.depth * w, w);
    return out;
}

fragment float4 casterFragment(Caster in [[stage_in]], constant CasterParams& params [[buffer(0)]],
                               texture2d<float> cutOut [[texture(0)]], sampler cutOutSampler [[sampler(0)]]) {
    if (params.near.y > 0.5 && cutOut.sample(cutOutSampler, in.uv).a < 0.5) {
        discard_fragment();
    }
    return float4(in.depth, 0.0, 0.0, 1.0);
}
)MSL";

struct CasterParams {
    float view[4][4];
    float zNear;
    float cutOut;
    float unused[2];
};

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

// The textures the passes draw into, for a frame of w by h.
bool MakeTargets(MTL::Device* device, PostFxMetal& fx, int w, int h) {
    if (fx.width == w && fx.height == h) {
        return true;
    }
    fx.width = fx.height = 0;
    if (!fx.justRetired) {
        Replace(fx.retiredMenuBackdrop, fx.targets[kMenuBackdrop]);
        fx.targets[kMenuBackdrop] = nullptr;
        fx.justRetired = true;
    }
    for (int i = kPostFxFirstTarget; i < POSTFX_TEX_COUNT; i++) {
        int tw, th;
        PostFxTexSize(i, w, h, tw, th);
        Replace(fx.targets[i], MakeTexture(device, kColorFormat, tw, th,
                                           MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead));
        if (fx.targets[i] == nullptr) {
            return false;
        }
    }
    fx.width = w;
    fx.height = h;
    return true;
}

bool InitShadows(MTL::Device* device, PostFxMetal& fx) {
    NS::Error* error = nullptr;
    MTL::Library* library = device->newLibrary(ToNs(kCasterMsl), nullptr, &error);
    if (library == nullptr) {
        SPDLOG_ERROR("[effects] shadow shader failed to compile: {}",
                     error != nullptr ? error->localizedDescription()->utf8String() : "no details");
        return false;
    }
    MTL::Function* vertexFunction = library->newFunction(ToNs("casterVertex"));
    MTL::Function* fragmentFunction = library->newFunction(ToNs("casterFragment"));
    MTL::RenderPipelineDescriptor* desc = MTL::RenderPipelineDescriptor::alloc()->init();
    desc->setVertexFunction(vertexFunction);
    desc->setFragmentFunction(fragmentFunction);
    desc->colorAttachments()->object(0)->setPixelFormat(MTL::PixelFormatR16Unorm);
    desc->setDepthAttachmentPixelFormat(MTL::PixelFormatDepth32Float);
    fx.casterPipeline = device->newRenderPipelineState(desc, &error);
    desc->release();
    vertexFunction->release();
    fragmentFunction->release();
    library->release();

    MTL::DepthStencilDescriptor* depthDesc = MTL::DepthStencilDescriptor::alloc()->init();
    depthDesc->setDepthCompareFunction(MTL::CompareFunctionLess);
    depthDesc->setDepthWriteEnabled(true);
    fx.casterDepthState = device->newDepthStencilState(depthDesc);
    depthDesc->release();

    const int w = kShadowMaps * kShadowMapSize, h = kShadowMapSize;
    fx.shadowMap = MakeTexture(device, MTL::PixelFormatR16Unorm, w, h,
                               MTL::TextureUsageRenderTarget | MTL::TextureUsageShaderRead);
    fx.shadowDepth = MakeTexture(device, MTL::PixelFormatDepth32Float, w, h, MTL::TextureUsageRenderTarget);
    return fx.casterPipeline != nullptr && fx.casterDepthState != nullptr && fx.shadowMap != nullptr &&
           fx.shadowDepth != nullptr;
}

// The game's depth, in a texture of our own: it can't be read while it is being drawn with, and it is kept while
// the game is paused.
bool CopyDepth(MTL::Device* device, MTL::CommandBuffer* commands, MTL::Texture* from, PostFxMetal& fx, int w, int h) {
    if (fx.depthWidth != w || fx.depthHeight != h) {
        Replace(fx.depth, MakeTexture(device, MTL::PixelFormatDepth32Float, w, h, MTL::TextureUsageShaderRead));
        fx.depthWidth = w;
        fx.depthHeight = h;
    }
    if (fx.depth == nullptr) {
        return false;
    }
    MTL::BlitCommandEncoder* blit = commands->blitCommandEncoder();
    blit->setLabel(ToNs("Effects Depth Copy"));
    blit->copyFromTexture(from, fx.depth);
    blit->endEncoding();
    return true;
}

// Copies the game's picture into fx.picture.
bool CopyPicture(MTL::Device* device, MTL::CommandBuffer* commands, MTL::Texture* from, PostFxMetal& fx) {
    if (fx.picture == nullptr || fx.picture->width() != from->width() || fx.picture->height() != from->height()) {
        Replace(fx.picture, MakeTexture(device, from->pixelFormat(), (int)from->width(), (int)from->height(),
                                        MTL::TextureUsageShaderRead));
    }
    if (fx.picture == nullptr) {
        return false;
    }
    MTL::BlitCommandEncoder* blit = commands->blitCommandEncoder();
    blit->setLabel(ToNs("Effects Picture Copy"));
    blit->copyFromTexture(from, fx.picture);
    blit->endEncoding();
    return true;
}

// One full-screen pass into `target`, reading from `textures`.
void DrawPass(MTL::CommandBuffer* commands, const PostFxMetal& fx, const PostFxPass& pass, MTL::Texture* target,
              MTL::Texture* const (&textures)[POSTFX_TEX_COUNT], const float (&params)[kPostFxParams][4]) {
    MTL::RenderPassDescriptor* desc = MTL::RenderPassDescriptor::renderPassDescriptor();
    desc->colorAttachments()->object(0)->setTexture(target);
    desc->colorAttachments()->object(0)->setLoadAction(pass.type == POSTFX_PASS_SHADOW ? MTL::LoadActionLoad
                                                                                 : MTL::LoadActionDontCare);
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
    if (!fx.justRetired) {
        Replace(fx.retiredMenuBackdrop, nullptr);
    }
    fx.justRetired = false;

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
    if (!MakeTargets(mDevice, fx, w, h)) {
        return giveUp();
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
        hasDepth = CopyDepth(mDevice, commands, fb.mDepthTexture, fx, w, h);
    }

    MTL::Texture* textures[POSTFX_TEX_COUNT];
    for (int i = 0; i < POSTFX_TEX_COUNT; i++) {
        textures[i] = fx.targets[i];
    }
    textures[POSTFX_SOURCE] = source.texture;
    textures[POSTFX_HUD_SNAPSHOT] = snapshotOf(s.hudSnapshotFb);
    textures[POSTFX_SKY_SNAPSHOT] = PostFxWantsSky(s) ? snapshotOf(s.skySnapshotFb) : nullptr;
    textures[POSTFX_DEPTH] = hasDepth ? fx.depth : nullptr;
    textures[POSTFX_SHADOW_MAP] = s.shadow.ready ? fx.shadowMap : nullptr;

    const PostFxFrame frame = { w,
                                h,
                                effects,
                                textures[POSTFX_HUD_SNAPSHOT] != nullptr,
                                textures[POSTFX_SKY_SNAPSHOT] != nullptr,
                                hasDepth,
                                textures[POSTFX_SHADOW_MAP] != nullptr };
    RunPostFxPasses(s, frame, [&](const PostFxPass& pass, const float(&params)[kPostFxParams][4]) {
        DrawPass(commands, fx, pass, textures[pass.target], textures, params);
    });

    ResumeScreenEncoder();

    if (s.menuBlur) {
        GetPostFxSettings().menuBackdrop = (uintptr_t)fx.targets[kMenuBackdrop];
    }
    return effects ? (void*)fx.targets[POSTFX_OUT] : GetFramebufferTextureId(fbId);
}

// Carries on drawing to the window where it was left. Its descriptor already loads what is there.
void GfxRenderingAPIMetal::ResumeScreenEncoder() {
    FramebufferMetal& screen = mFramebuffers[0];
    screen.mCommandEncoder = screen.mCommandBuffer->renderCommandEncoder(screen.mRenderPassDescriptor);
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
}

// Sets the effects up on first use. False when they can't run here.
bool GfxRenderingAPIMetal::EffectsReady() {
    if (mPostFx == nullptr) {
        mPostFx = new PostFxMetal();
    }
    PostFxMetal& fx = *mPostFx;
    if (!fx.initialized && !fx.failed) {
        fx.initialized = true;
        if (!InitEffects(mDevice, fx)) {
            fx.failed = true;
            SPDLOG_ERROR("[effects] screen effects disabled: setup failed");
        }
    }
    return !fx.failed;
}

void GfxRenderingAPIMetal::BlurFramebuffer(int fbId, float strength) {
    if (fbId < 0 || fbId >= (int)mFramebuffers.size()) {
        return;
    }
    const FramebufferMetal& fb = mFramebuffers[fbId];
    const TextureDataMetal& picture = mTextures[fb.mTextureId];
    const int w = (int)picture.width, h = (int)picture.height;
    // In the command buffer of the frame being drawn, which the picture was copied in.
    const int drawingFbId = mCurrentFramebuffer;
    FramebufferMetal& drawing = mFramebuffers[drawingFbId];
    if (picture.texture == nullptr || fb.mMsaaLevel > 1 || w < 16 || h < 16 || drawingFbId == fbId ||
        drawing.mCommandBuffer == nullptr || drawing.mCommandEncoder == nullptr || !EffectsReady()) {
        return;
    }
    PostFxMetal& fx = *mPostFx;
    if (!MakeTargets(mDevice, fx, w, h)) {
        fx.failed = true;
        SPDLOG_ERROR("[effects] screen effects disabled: the picture could not be blurred");
        return;
    }
    MTL::Texture* textures[POSTFX_TEX_COUNT];
    for (int i = 0; i < POSTFX_TEX_COUNT; i++) {
        textures[i] = fx.targets[i];
    }
    textures[POSTFX_SOURCE] = picture.texture;
    drawing.mCommandEncoder->endEncoding();
    RunBlurInPlace(BlurLookForStrength(strength), w, h,
                   [&](const PostFxPass& pass, const float(&params)[kPostFxParams][4]) {
                       DrawPass(drawing.mCommandBuffer, fx, pass, textures[pass.target], textures, params);
                   });
    ResumeEncoder(drawingFbId);
}

void GfxRenderingAPIMetal::DrawSky(int fbId, int drawingFbId, const PostFxSettings& s) {
    const TextureDataMetal& target = mTextures[mFramebuffers[fbId].mTextureId];
    FramebufferMetal& drawing = mFramebuffers[drawingFbId];
    if (target.texture == nullptr || drawing.mCommandBuffer == nullptr || drawing.mCommandEncoder == nullptr ||
        !EffectsReady()) {
        return;
    }
    PostFxMetal& fx = *mPostFx;
    const PostFxPass pass = { POSTFX_PASS_SKY, POSTFX_OUT, (int)target.width, (int)target.height, {} };
    MTL::Texture* const textures[POSTFX_TEX_COUNT] = {};
    float params[kPostFxParams][4] = {};
    FillSkyParams(s, pass.width, pass.height, params);
    // In the command buffer of the frame being drawn, so the sky is there when the frame uses it.
    drawing.mCommandEncoder->endEncoding();
    DrawPass(drawing.mCommandBuffer, fx, pass, target.texture, textures, params);
    ResumeEncoder(drawingFbId);
}

bool GfxRenderingAPIMetal::DrawShadows(int fbId, const ShadowCasters& casters, const PostFxSettings& s) {
    if (mPostFx == nullptr) {
        mPostFx = new PostFxMetal();
    }
    PostFxMetal& fx = *mPostFx;
    FramebufferMetal& fb = mFramebuffers[fbId];
    const TextureDataMetal& picture = mTextures[fb.mTextureId];
    const int w = (int)picture.width, h = (int)picture.height;
    if (fx.failed || fx.shadowsFailed || picture.texture == nullptr || !fb.mHasDepthBuffer ||
        fb.mDepthTexture == nullptr || fb.mMsaaLevel > 1 || w < 16 || h < 16 || fb.mCommandBuffer == nullptr ||
        fb.mCommandEncoder == nullptr) {
        return false;
    }
    auto giveUp = [&]() {
        fx.shadowsFailed = true;
        SPDLOG_ERROR("[effects] shadows disabled: setup failed");
        return false;
    };
    if (!fx.initialized) {
        fx.initialized = true;
        if (!InitEffects(mDevice, fx)) {
            fx.failed = true;
            return giveUp();
        }
    }
    if (!fx.shadowsReady) {
        if (!InitShadows(mDevice, fx)) {
            return giveUp();
        }
        fx.shadowsReady = true;
    }

    // Everything that casts a shadow: solid triangles first, then the cut-outs. The command buffer keeps the
    // buffer until it has been drawn.
    const size_t vertexSize = sizeof(ShadowCasters::Vertex);
    const size_t solid = casters.solidVertices.size(), cutOut = casters.cutOutVertices.size();
    if (solid + cutOut == 0) {
        return false;
    }
    MTL::Buffer* vertices = mDevice->newBuffer((solid + cutOut) * vertexSize, MTL::ResourceStorageModeShared);
    if (vertices == nullptr) {
        return giveUp();
    }
    char* to = (char*)vertices->contents();
    if (solid > 0) {
        memcpy(to, casters.solidVertices.data(), solid * vertexSize);
    }
    if (cutOut > 0) {
        memcpy(to + solid * vertexSize, casters.cutOutVertices.data(), cutOut * vertexSize);
    }

    // The shadow map, both sides of every triangle.
    fb.mCommandEncoder->endEncoding();
    MTL::RenderPassDescriptor* desc = MTL::RenderPassDescriptor::renderPassDescriptor();
    desc->colorAttachments()->object(0)->setTexture(fx.shadowMap);
    desc->colorAttachments()->object(0)->setLoadAction(MTL::LoadActionClear);
    desc->colorAttachments()->object(0)->setClearColor(MTL::ClearColor::Make(1.0, 1.0, 1.0, 1.0));
    desc->colorAttachments()->object(0)->setStoreAction(MTL::StoreActionStore);
    desc->depthAttachment()->setTexture(fx.shadowDepth);
    desc->depthAttachment()->setLoadAction(MTL::LoadActionClear);
    desc->depthAttachment()->setClearDepth(1.0);
    desc->depthAttachment()->setStoreAction(MTL::StoreActionDontCare);
    MTL::RenderCommandEncoder* encoder = fb.mCommandBuffer->renderCommandEncoder(desc);
    encoder->setLabel(ToNs("Shadow Map"));
    encoder->setRenderPipelineState(fx.casterPipeline);
    encoder->setDepthStencilState(fx.casterDepthState);
    encoder->setCullMode(MTL::CullModeNone);
    encoder->setVertexBuffer(vertices, 0, 0);
    for (int map = 0; map < (s.lamp.strength > 0.0f ? 3 : 2); map++) {
        const ShadowMapView view = GetShadowMapView(s.shadow, s.lamp, casters, map);
        const double left = (double)(map * kShadowMapSize), size = (double)kShadowMapSize;
        encoder->setViewport(MTL::Viewport{ left, 0.0, size, size, 0.0, 1.0 });
        // Nothing drawn for one map may spill into the next.
        encoder->setScissorRect(MTL::ScissorRect{ (NS::UInteger)(map * kShadowMapSize), 0,
                                                  (NS::UInteger)kShadowMapSize, (NS::UInteger)kShadowMapSize });
        CasterParams params = {};
        memcpy(params.view, view.across, sizeof(view.across));
        memcpy(params.view[3], view.depth, sizeof(view.depth));
        params.zNear = view.zNear;
        encoder->setVertexBytes(&params, sizeof(params), 1);
        encoder->setFragmentBytes(&params, sizeof(params), 0);
        // The shader names a texture and a sampler, so something has to be there for solid triangles too.
        encoder->setFragmentTexture(fx.noTexture, 0);
        encoder->setFragmentSamplerState(picture.sampler != nullptr ? picture.sampler : mTextures[0].sampler, 0);
        if (view.solidCount > 0) {
            encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, (NS::UInteger)view.firstSolid,
                                    (NS::UInteger)view.solidCount);
        }
        params.cutOut = 1.0f;
        encoder->setFragmentBytes(&params, sizeof(params), 0);
        for (size_t i = view.firstCutOut; i < casters.cutOuts.size(); i++) {
            const ShadowCasters::CutOut& batch = casters.cutOuts[i];
            const TextureDataMetal& texture = mTextures[batch.texture];
            if (texture.texture == nullptr || texture.sampler == nullptr || batch.count <= 0) {
                continue;
            }
            encoder->setFragmentTexture(texture.texture, 0);
            encoder->setFragmentSamplerState(texture.sampler, 0);
            encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, (NS::UInteger)(solid + (size_t)batch.first),
                                    (NS::UInteger)batch.count);
        }
    }
    encoder->endEncoding();
    vertices->release();

    // Darken the picture so far.
    const bool ready = CopyDepth(mDevice, fb.mCommandBuffer, fb.mDepthTexture, fx, w, h) &&
                       CopyPicture(mDevice, fb.mCommandBuffer, picture.texture, fx);
    if (ready) {
        const PostFxPass pass = { POSTFX_PASS_SHADOW, POSTFX_OUT, w, h,
                                  { POSTFX_SHADOW_MAP, POSTFX_SOURCE, POSTFX_NONE, POSTFX_NONE, POSTFX_DEPTH } };
        MTL::Texture* textures[POSTFX_TEX_COUNT] = {};
        textures[POSTFX_SHADOW_MAP] = fx.shadowMap;
        textures[POSTFX_SOURCE] = fx.picture;
        textures[POSTFX_DEPTH] = fx.depth;
        float params[kPostFxParams][4] = {};
        FillShadowParams(s, w, h, params);
        DrawPass(fb.mCommandBuffer, fx, pass, picture.texture, textures, params);
    }
    ResumeEncoder(fbId);
    return ready || giveUp();
}

} // namespace Fast

#endif
