// Artist Hub screen effects for the Direct3D 11 backend: bloom, ambient occlusion, distance haze,
// colour grading, the sky and the blurred menu background, run on the finished game frame before
// it is shown. The passes are listed in postfx_passes.h and the shader is in postfx_shader.h.
#ifdef ENABLE_DX11

#include <cstring>
#include <memory>
#include <string>

#include <windows.h>
#include <wrl/client.h>

#include <dxgi1_3.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include "fast/backends/gfx_direct3d_common.h"
#include "fast/backends/postfx_passes.h"
#include "fast/backends/postfx_shader.h"
#include "spdlog/spdlog.h"

namespace Fast {
namespace {

// In front of the shared shader (postfx_shader.h). One pixel shader is compiled per pass (PASS).
const char* kPostFxHlslHead = R"HLSL(
cbuffer PostFxCB : register(b3) {
    float4 P[26];
}
Texture2D uTex0 : register(t0);
Texture2D uTex1 : register(t1);
Texture2D uTex2 : register(t2);
Texture2D uTex3 : register(t3);
Texture2D uTex4 : register(t4);
Texture2D uTex5 : register(t5);
Texture2D uTex6 : register(t6);
Texture2D uTex7 : register(t7);
SamplerState uLinear : register(s0);
SamplerState uNearest : register(s1);
#define TEX(t, uv) t.SampleLevel(uLinear, uv, 0.0)
#define DEPTH(uv) uTex4.SampleLevel(uNearest, uv, 0.0).r
#define FX_LOOP [loop]
#define FX_BRANCH [branch]
)HLSL";

const char* kPostFxHlslTail = R"HLSL(
// Row 0 is the top of the screen, so uv (0, 0) is the top left corner.
void VSMain(uint id : SV_VertexID, out float4 position : SV_Position, out float2 vUv : TEXCOORD0) {
    vUv = float2((id << 1) & 2, id & 2);
    position = float4(vUv.x * 2.0 - 1.0, 1.0 - vUv.y * 2.0, 0.0, 1.0);
}

float4 PSMain(float4 position : SV_Position, float2 vUv : TEXCOORD0) : SV_Target {
    return postFxMain(vUv, position.xy);
}
)HLSL";

} // namespace

using Microsoft::WRL::ComPtr;

// Device objects for the screen effects, kept by the renderer.
struct PostFxD3D11 {
    struct Target {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> target;
        ComPtr<ID3D11ShaderResourceView> view;
    };

    bool initialized = false;
    bool failed = false;
    ComPtr<ID3DBlob> vertexBlob;
    ComPtr<ID3D11VertexShader> vertexShader;
    ComPtr<ID3D11PixelShader> pixelShaders[POSTFX_PASS_COUNT]; // compiled when first needed
    ComPtr<ID3D11Buffer> params;
    ComPtr<ID3D11SamplerState> samplers[2]; // linear, nearest
    ComPtr<ID3D11RasterizerState> rasterizer;
    ComPtr<ID3D11DepthStencilState> depthStencil;

    int width = 0, height = 0;
    Target targets[POSTFX_TEX_COUNT];
    // The menu is drawn before the game's frame, so for one frame after a resize it still uses the
    // old background.
    ComPtr<ID3D11ShaderResourceView> retiredMenuBackdrop;

    int depthWidth = 0, depthHeight = 0;
    ComPtr<ID3D11Texture2D> depth;
    ComPtr<ID3D11ShaderResourceView> depthView;
};

namespace {

bool CompileShader(pD3DCompile compile, const char* entry, const char* profile, int pass, ComPtr<ID3DBlob>& blob) {
    const std::string source = std::string(kPostFxHlslHead) + kPostFxShaderSky + kPostFxShaderGrade +
                               kPostFxShaderMain + kPostFxHlslTail;
    const std::string passText = std::to_string(pass);
    const D3D_SHADER_MACRO macros[] = { { "PASS", passText.c_str() }, { nullptr, nullptr } };
    ComPtr<ID3DBlob> errors;
    const HRESULT hr = compile(source.c_str(), source.size(), nullptr, macros, nullptr, entry, profile,
                               D3DCOMPILE_OPTIMIZATION_LEVEL2, 0, blob.ReleaseAndGetAddressOf(), errors.GetAddressOf());
    if (FAILED(hr)) {
        SPDLOG_ERROR("[effects] {} (pass {}) failed to compile: {}", entry, pass,
                     errors ? (const char*)errors->GetBufferPointer() : "no details");
        return false;
    }
    return true;
}

bool InitEffects(ID3D11Device* device, pD3DCompile compile, PostFxD3D11& fx) {
    if (!CompileShader(compile, "VSMain", "vs_4_0", 0, fx.vertexBlob) ||
        FAILED(device->CreateVertexShader(fx.vertexBlob->GetBufferPointer(), fx.vertexBlob->GetBufferSize(), nullptr,
                                          fx.vertexShader.GetAddressOf()))) {
        return false;
    }

    D3D11_BUFFER_DESC bufferDesc = {};
    bufferDesc.ByteWidth = kPostFxParams * 4 * sizeof(float);
    bufferDesc.Usage = D3D11_USAGE_DYNAMIC;
    bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device->CreateBuffer(&bufferDesc, nullptr, fx.params.GetAddressOf()))) {
        return false;
    }

    const D3D11_FILTER filters[2] = { D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_FILTER_MIN_MAG_MIP_POINT };
    for (int i = 0; i < 2; i++) {
        D3D11_SAMPLER_DESC samplerDesc = {};
        samplerDesc.Filter = filters[i];
        samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
        samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&samplerDesc, fx.samplers[i].GetAddressOf()))) {
            return false;
        }
    }

    D3D11_RASTERIZER_DESC rasterizerDesc = {};
    rasterizerDesc.FillMode = D3D11_FILL_SOLID;
    rasterizerDesc.CullMode = D3D11_CULL_NONE;
    rasterizerDesc.DepthClipEnable = true;
    if (FAILED(device->CreateRasterizerState(&rasterizerDesc, fx.rasterizer.GetAddressOf()))) {
        return false;
    }

    D3D11_DEPTH_STENCIL_DESC depthDesc = {};
    depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
    return SUCCEEDED(device->CreateDepthStencilState(&depthDesc, fx.depthStencil.GetAddressOf()));
}

bool MakeTarget(ID3D11Device* device, PostFxD3D11::Target& out, int w, int h) {
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    out = {};
    return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, out.texture.GetAddressOf())) &&
           SUCCEEDED(device->CreateRenderTargetView(out.texture.Get(), nullptr, out.target.GetAddressOf())) &&
           SUCCEEDED(device->CreateShaderResourceView(out.texture.Get(), nullptr, out.view.GetAddressOf()));
}

// Copies the game's depth buffer, so it can be read later and kept while the game is paused.
bool CopyDepth(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11ShaderResourceView* gameDepth,
               PostFxD3D11& fx, int w, int h) {
    ComPtr<ID3D11Resource> source;
    gameDepth->GetResource(source.GetAddressOf());
    if (fx.depthWidth != w || fx.depthHeight != h) {
        fx.depthWidth = fx.depthHeight = 0;
        fx.depthView.Reset();
        fx.depth.Reset();
        ComPtr<ID3D11Texture2D> sourceTexture;
        if (FAILED(source.As(&sourceTexture))) {
            return false;
        }
        // The same kind of texture as the game's, seen through the same kind of view.
        D3D11_TEXTURE2D_DESC desc;
        D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc;
        sourceTexture->GetDesc(&desc);
        gameDepth->GetDesc(&viewDesc);
        if (FAILED(device->CreateTexture2D(&desc, nullptr, fx.depth.GetAddressOf())) ||
            FAILED(device->CreateShaderResourceView(fx.depth.Get(), &viewDesc, fx.depthView.GetAddressOf()))) {
            return false;
        }
        fx.depthWidth = w;
        fx.depthHeight = h;
    }
    context->CopyResource(fx.depth.Get(), source.Get());
    return true;
}

// The state every pass shares.
void BeginPasses(ID3D11DeviceContext* context, const PostFxD3D11& fx) {
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(fx.vertexShader.Get(), nullptr, 0);
    context->RSSetState(fx.rasterizer.Get());
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(fx.depthStencil.Get(), 0);
    ID3D11SamplerState* samplers[2] = { fx.samplers[0].Get(), fx.samplers[1].Get() };
    context->PSSetSamplers(0, 2, samplers);
    // Slot 3: the game's own shaders use 0 to 2.
    context->PSSetConstantBuffers(3, 1, fx.params.GetAddressOf());
}

// One full-screen pass into `target`, reading from `views`.
bool DrawPass(ID3D11Device* device, ID3D11DeviceContext* context, pD3DCompile compile, PostFxD3D11& fx,
              const PostFxPass& pass, ID3D11RenderTargetView* target,
              ID3D11ShaderResourceView* const (&views)[POSTFX_TEX_COUNT], const float (&params)[kPostFxParams][4]) {
    ComPtr<ID3D11PixelShader>& shader = fx.pixelShaders[pass.type];
    if (!shader) {
        ComPtr<ID3DBlob> blob;
        if (!CompileShader(compile, "PSMain", "ps_4_0", pass.type, blob) ||
            FAILED(device->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr,
                                             shader.GetAddressOf()))) {
            return false;
        }
    }
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->Map(fx.params.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        return false;
    }
    memcpy(mapped.pData, params, sizeof(params));
    context->Unmap(fx.params.Get(), 0);

    // A texture can't be read and drawn to at once, so let go of the last pass's inputs first.
    ID3D11ShaderResourceView* inputs[kPostFxInputs] = {};
    context->PSSetShaderResources(0, kPostFxInputs, inputs);
    context->OMSetRenderTargets(1, &target, nullptr);
    for (int i = 0; i < kPostFxInputs; i++) {
        inputs[i] = views[pass.inputs[i]];
    }
    context->PSSetShaderResources(0, kPostFxInputs, inputs);
    const D3D11_VIEWPORT viewport = { 0.0f, 0.0f, (float)pass.width, (float)pass.height, 0.0f, 1.0f };
    context->RSSetViewports(1, &viewport);
    context->PSSetShader(shader.Get(), nullptr, 0);
    context->Draw(3, 0);
    return true;
}

} // namespace

void* GfxRenderingAPIDX11::PostProcess(int fbId, const PostFxSettings& s) {
    const FramebufferDX11& fb = mFrameBuffers[fbId];
    const TextureData& source = mTextures[fb.texture_id];
    const int w = (int)source.width, h = (int)source.height;
    const bool effects = s.runEffects && s.Any();
    if (!mPostFx) {
        mPostFx = std::make_shared<PostFxD3D11>();
    }
    PostFxD3D11& fx = *mPostFx;
    fx.retiredMenuBackdrop.Reset();
    if (!source.resource_view || w < 16 || h < 16 || fx.failed || (!effects && !s.menuBlur)) {
        return GetFramebufferTextureId(fbId);
    }
    auto giveUp = [&]() {
        fx.failed = true;
        // Still on screen this frame if the menu is open.
        if (!fx.retiredMenuBackdrop) {
            fx.retiredMenuBackdrop = fx.targets[POSTFX_MENU_SMOOTH].view;
        }
        GetPostFxSettings().menuBackdrop = 0;
        SPDLOG_ERROR("[effects] screen effects disabled: setup failed");
        return GetFramebufferTextureId(fbId);
    };
    if (!fx.initialized) {
        fx.initialized = true;
        if (!InitEffects(mDevice.Get(), mD3dCompile, fx)) {
            return giveUp();
        }
    }
    if (fx.width != w || fx.height != h) {
        fx.retiredMenuBackdrop = fx.targets[POSTFX_MENU_SMOOTH].view;
        for (int i = kPostFxFirstTarget; i < POSTFX_TEX_COUNT; i++) {
            int tw, th;
            PostFxTexSize(i, w, h, tw, th);
            if (!MakeTarget(mDevice.Get(), fx.targets[i], tw, th)) {
                return giveUp();
            }
        }
        fx.width = w;
        fx.height = h;
    }

    auto snapshotOf = [&](int id) -> ID3D11ShaderResourceView* {
        if (id < 0 || (size_t)id >= mFrameBuffers.size()) {
            return nullptr;
        }
        const TextureData& snap = mTextures[mFrameBuffers[id].texture_id];
        return snap.width == source.width && snap.height == source.height ? snap.resource_view.Get() : nullptr;
    };

    // Depth (for AO, haze and finding the sky). Multisampled depth can't be read this way, so those
    // effects are skipped with MSAA.
    bool hasDepth = false;
    const bool wantDepth = effects && PostFxWantsDepth(s);
    if (wantDepth && s.freezeDepth) {
        hasDepth = fx.depthView && fx.depthWidth == w && fx.depthHeight == h;
    } else if (wantDepth && fb.depth_stencil_srv && fb.msaa_level <= 1) {
        hasDepth = CopyDepth(mDevice.Get(), mContext.Get(), fb.depth_stencil_srv.Get(), fx, w, h);
    }

    ID3D11ShaderResourceView* views[POSTFX_TEX_COUNT];
    for (int i = 0; i < POSTFX_TEX_COUNT; i++) {
        views[i] = fx.targets[i].view.Get();
    }
    views[POSTFX_SOURCE] = source.resource_view.Get();
    views[POSTFX_HUD_SNAPSHOT] = snapshotOf(s.hudSnapshotFb);
    views[POSTFX_SKY_SNAPSHOT] = PostFxWantsSky(s) ? snapshotOf(s.skySnapshotFb) : nullptr;
    views[POSTFX_DEPTH] = hasDepth ? fx.depthView.Get() : nullptr;

    D3D11_VIEWPORT previousViewport = {};
    UINT viewportCount = 1;
    mContext->RSGetViewports(&viewportCount, &previousViewport);

    BeginPasses(mContext.Get(), fx);
    bool ok = true;
    const PostFxFrame frame = { w,
                                h,
                                effects,
                                views[POSTFX_HUD_SNAPSHOT] != nullptr,
                                views[POSTFX_SKY_SNAPSHOT] != nullptr,
                                hasDepth };
    RunPostFxPasses(s, frame, [&](const PostFxPass& pass, const float(&params)[kPostFxParams][4]) {
        ok = ok && DrawPass(mDevice.Get(), mContext.Get(), mD3dCompile, fx, pass, fx.targets[pass.target].target.Get(),
                            views, params);
    });

    RestoreGameState(viewportCount > 0 ? &previousViewport : nullptr);

    if (!ok) {
        return giveUp();
    }
    if (s.menuBlur) {
        GetPostFxSettings().menuBackdrop = (uintptr_t)views[POSTFX_MENU_SMOOTH];
    }
    return effects ? (void*)views[POSTFX_OUT] : GetFramebufferTextureId(fbId);
}

// Back to what the game's renderer had, and have it set again whatever it remembers as set.
void GfxRenderingAPIDX11::RestoreGameState(const D3D11_VIEWPORT* viewport) {
    ID3D11ShaderResourceView* const noInputs[kPostFxInputs] = {};
    mContext->PSSetShaderResources(0, kPostFxInputs, noInputs);
    const FramebufferDX11& current = mFrameBuffers[mCurrentFramebuffer];
    mContext->OMSetRenderTargets(1, current.render_target_view.GetAddressOf(),
                                 current.has_depth_buffer ? current.depth_stencil_view.Get() : nullptr);
    if (viewport != nullptr) {
        mContext->RSSetViewports(1, viewport);
    }
    mContext->RSSetState(mRasterizerState.Get());
    mContext->OMSetDepthStencilState(mDepthStencilState.Get(), 0);
    mLastPrimitaveTopology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    mLastShaderProgram = nullptr;
    mLastBlendState = nullptr;
    for (int i = 0; i < SHADER_MAX_TEXTURES; i++) {
        mLastResourceViews[i] = nullptr;
        mLastSamplerStates[i] = nullptr;
    }
}

void GfxRenderingAPIDX11::DrawSky(int fbId, int drawingFbId, const PostFxSettings& s) {
    const FramebufferDX11& fb = mFrameBuffers[fbId];
    const TextureData& target = mTextures[fb.texture_id];
    if (!mPostFx) {
        mPostFx = std::make_shared<PostFxD3D11>();
    }
    PostFxD3D11& fx = *mPostFx;
    if (!fb.render_target_view || target.width == 0 || target.height == 0 || fx.failed) {
        return;
    }
    if (!fx.initialized) {
        fx.initialized = true;
        if (!InitEffects(mDevice.Get(), mD3dCompile, fx)) {
            fx.failed = true;
            SPDLOG_ERROR("[effects] screen effects disabled: setup failed");
            return;
        }
    }
    D3D11_VIEWPORT previousViewport = {};
    UINT viewportCount = 1;
    mContext->RSGetViewports(&viewportCount, &previousViewport);

    const PostFxPass pass = { POSTFX_PASS_SKY, POSTFX_OUT, (int)target.width, (int)target.height, {} };
    ID3D11ShaderResourceView* const views[POSTFX_TEX_COUNT] = {};
    float params[kPostFxParams][4] = {};
    FillSkyParams(s, pass.width, pass.height, params);
    BeginPasses(mContext.Get(), fx);
    if (!DrawPass(mDevice.Get(), mContext.Get(), mD3dCompile, fx, pass, fb.render_target_view.Get(), views, params)) {
        fx.failed = true;
        SPDLOG_ERROR("[effects] screen effects disabled: the sky could not be drawn");
    }
    RestoreGameState(viewportCount > 0 ? &previousViewport : nullptr);
}

} // namespace Fast

#endif
