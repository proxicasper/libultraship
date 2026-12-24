// Artist Hub screen effects for the Direct3D 11 backend: bloom, ambient occlusion, distance haze,
// colour grading, the sky and the blurred menu background, run on the finished game frame before
// it is shown. The passes are listed in postfx_passes.h and the shader is in postfx_shader.h.
#ifdef ENABLE_DX11

#include <algorithm>
#include <cstddef>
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
    float4 P[40];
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

// Draws what casts shadows into the shadow map, as seen from the light.
const char* kCasterHlsl = R"HLSL(
cbuffer CasterCB : register(b3) {
    float4 uView[4]; // ShadowMapView: across, depth
    float4 uNear;    // x: zNear, y: 1 for cut-outs
}
Texture2D uTex : register(t0);
SamplerState uSampler : register(s0);

struct Caster {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float depth : TEXCOORD1;
};

Caster VSMain(float3 pos : POSITION, float2 uv : TEXCOORD) {
    Caster result;
    float4 p = float4(pos, 1.0);
    float w = dot(uView[2], p);
    result.uv = uv;
    // Whatever is nearer to the sun than the map reaches still casts its shadow.
    result.depth = max(dot(uView[3], p), 0.0);
    // Row 0 of the map is v = 0, at the top.
    result.position = float4(dot(uView[0], p) * 2.0 - w, w - dot(uView[1], p) * 2.0,
                             uNear.x > 0.0 ? w - uNear.x : result.depth * w, w);
    return result;
}

float4 PSMain(Caster input) : SV_Target {
    if (uNear.y > 0.5) {
        clip(uTex.Sample(uSampler, input.uv).a - 0.5);
    }
    return float4(input.depth, 0.0, 0.0, 1.0);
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
    bool justRetired = false;

    int depthWidth = 0, depthHeight = 0;
    ComPtr<ID3D11Texture2D> depth;
    ComPtr<ID3D11ShaderResourceView> depthView;

    // Shadows
    bool shadowsReady = false;
    bool shadowsFailed = false;
    ComPtr<ID3D11VertexShader> casterVertexShader;
    ComPtr<ID3D11PixelShader> casterPixelShader;
    ComPtr<ID3D11InputLayout> casterLayout;
    ComPtr<ID3D11Buffer> casterParams;
    ComPtr<ID3D11Buffer> casterVertices;
    size_t casterRoom = 0; // vertices that fit
    ComPtr<ID3D11DepthStencilState> casterDepthState;
    Target shadowMap;
    Target picture; // a copy of the game's picture, to read while it is drawn to
    int pictureWidth = 0, pictureHeight = 0;
    ComPtr<ID3D11Texture2D> shadowDepth;
    ComPtr<ID3D11DepthStencilView> shadowDepthView;
};

namespace {

bool CompileSource(pD3DCompile compile, const std::string& source, const char* entry, const char* profile, int pass,
                   ComPtr<ID3DBlob>& blob) {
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

bool CompileShader(pD3DCompile compile, const char* entry, const char* profile, int pass, ComPtr<ID3DBlob>& blob) {
    return CompileSource(compile,
                         std::string(kPostFxHlslHead) + kPostFxShaderSky + kPostFxShaderGrade + kPostFxShaderMain +
                             kPostFxHlslTail,
                         entry, profile, pass, blob);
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

// The textures the passes draw into, for a frame of w by h.
bool MakeTargets(ID3D11Device* device, PostFxD3D11& fx, int w, int h) {
    if (fx.width == w && fx.height == h) {
        return true;
    }
    fx.width = fx.height = 0;
    if (!fx.justRetired) {
        fx.retiredMenuBackdrop = fx.targets[kMenuBackdrop].view;
        fx.justRetired = true;
    }
    for (int i = kPostFxFirstTarget; i < POSTFX_TEX_COUNT; i++) {
        int tw, th;
        PostFxTexSize(i, w, h, tw, th);
        if (!MakeTarget(device, fx.targets[i], tw, th)) {
            return false;
        }
    }
    fx.width = w;
    fx.height = h;
    return true;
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

struct CasterParams {
    float view[4][4];
    float near_[4];
};

bool InitShadows(ID3D11Device* device, pD3DCompile compile, PostFxD3D11& fx) {
    ComPtr<ID3DBlob> vertexBlob, pixelBlob;
    if (!CompileSource(compile, kCasterHlsl, "VSMain", "vs_4_0", -1, vertexBlob) ||
        !CompileSource(compile, kCasterHlsl, "PSMain", "ps_4_0", -1, pixelBlob) ||
        FAILED(device->CreateVertexShader(vertexBlob->GetBufferPointer(), vertexBlob->GetBufferSize(), nullptr,
                                          fx.casterVertexShader.GetAddressOf())) ||
        FAILED(device->CreatePixelShader(pixelBlob->GetBufferPointer(), pixelBlob->GetBufferSize(), nullptr,
                                         fx.casterPixelShader.GetAddressOf()))) {
        return false;
    }
    const D3D11_INPUT_ELEMENT_DESC elements[2] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(ShadowCasters::Vertex, pos),
          D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(ShadowCasters::Vertex, uv), D3D11_INPUT_PER_VERTEX_DATA,
          0 },
    };
    if (FAILED(device->CreateInputLayout(elements, 2, vertexBlob->GetBufferPointer(), vertexBlob->GetBufferSize(),
                                         fx.casterLayout.GetAddressOf()))) {
        return false;
    }

    D3D11_BUFFER_DESC bufferDesc = {};
    bufferDesc.ByteWidth = sizeof(CasterParams);
    bufferDesc.Usage = D3D11_USAGE_DYNAMIC;
    bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device->CreateBuffer(&bufferDesc, nullptr, fx.casterParams.GetAddressOf()))) {
        return false;
    }

    D3D11_DEPTH_STENCIL_DESC depthDesc = {};
    depthDesc.DepthEnable = true;
    depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    depthDesc.DepthFunc = D3D11_COMPARISON_LESS;
    if (FAILED(device->CreateDepthStencilState(&depthDesc, fx.casterDepthState.GetAddressOf()))) {
        return false;
    }

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = kShadowMaps * kShadowMapSize;
    desc.Height = kShadowMapSize;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R16_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, fx.shadowMap.texture.GetAddressOf())) ||
        FAILED(device->CreateRenderTargetView(fx.shadowMap.texture.Get(), nullptr,
                                              fx.shadowMap.target.GetAddressOf())) ||
        FAILED(device->CreateShaderResourceView(fx.shadowMap.texture.Get(), nullptr,
                                                fx.shadowMap.view.GetAddressOf()))) {
        return false;
    }
    desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, fx.shadowDepth.GetAddressOf())) &&
           SUCCEEDED(device->CreateDepthStencilView(fx.shadowDepth.Get(), nullptr, fx.shadowDepthView.GetAddressOf()));
}

// Puts the vertices of everything that casts shadows into the vertex buffer: solid ones first, then the cut-outs.
bool UploadCasters(ID3D11Device* device, ID3D11DeviceContext* context, const ShadowCasters& casters, PostFxD3D11& fx) {
    const size_t solid = casters.solidVertices.size(), cutOut = casters.cutOutVertices.size();
    if (solid + cutOut > fx.casterRoom) {
        D3D11_BUFFER_DESC desc = {};
        desc.ByteWidth = (UINT)((solid + cutOut) * 3 / 2 * sizeof(ShadowCasters::Vertex));
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        fx.casterRoom = 0;
        if (FAILED(device->CreateBuffer(&desc, nullptr, fx.casterVertices.ReleaseAndGetAddressOf()))) {
            return false;
        }
        fx.casterRoom = (solid + cutOut) * 3 / 2;
    }
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->Map(fx.casterVertices.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        return false;
    }
    auto* to = (ShadowCasters::Vertex*)mapped.pData;
    std::copy(casters.solidVertices.begin(), casters.solidVertices.end(), to);
    std::copy(casters.cutOutVertices.begin(), casters.cutOutVertices.end(), to + solid);
    context->Unmap(fx.casterVertices.Get(), 0);
    return true;
}

bool SetCasterParams(ID3D11DeviceContext* context, PostFxD3D11& fx, const ShadowMapView& view, bool cutOut) {
    CasterParams params = {};
    memcpy(params.view, view.across, sizeof(view.across));
    memcpy(params.view[3], view.depth, sizeof(view.depth));
    params.near_[0] = view.zNear;
    params.near_[1] = cutOut ? 1.0f : 0.0f;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->Map(fx.casterParams.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        return false;
    }
    memcpy(mapped.pData, &params, sizeof(params));
    context->Unmap(fx.casterParams.Get(), 0);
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
    if (!fx.justRetired) {
        fx.retiredMenuBackdrop.Reset();
    }
    fx.justRetired = false;
    if (!source.resource_view || w < 16 || h < 16 || fx.failed || (!effects && !s.menuBlur)) {
        return GetFramebufferTextureId(fbId);
    }
    auto giveUp = [&]() {
        fx.failed = true;
        // Still on screen this frame if the menu is open.
        if (!fx.retiredMenuBackdrop) {
            fx.retiredMenuBackdrop = fx.targets[kMenuBackdrop].view;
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
    if (!MakeTargets(mDevice.Get(), fx, w, h)) {
        return giveUp();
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
    views[POSTFX_SHADOW_MAP] = s.shadow.ready ? fx.shadowMap.view.Get() : nullptr;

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
                                hasDepth,
                                views[POSTFX_SHADOW_MAP] != nullptr };
    RunPostFxPasses(s, frame, [&](const PostFxPass& pass, const float(&params)[kPostFxParams][4]) {
        ok = ok && DrawPass(mDevice.Get(), mContext.Get(), mD3dCompile, fx, pass, fx.targets[pass.target].target.Get(),
                            views, params);
    });

    RestoreGameState(viewportCount > 0 ? &previousViewport : nullptr);

    if (!ok) {
        return giveUp();
    }
    if (s.menuBlur) {
        GetPostFxSettings().menuBackdrop = (uintptr_t)views[kMenuBackdrop];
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

// Sets the effects up on first use. False when they can't run here.
bool GfxRenderingAPIDX11::EffectsReady() {
    if (!mPostFx) {
        mPostFx = std::make_shared<PostFxD3D11>();
    }
    PostFxD3D11& fx = *mPostFx;
    if (!fx.initialized && !fx.failed) {
        fx.initialized = true;
        if (!InitEffects(mDevice.Get(), mD3dCompile, fx)) {
            fx.failed = true;
            SPDLOG_ERROR("[effects] screen effects disabled: setup failed");
        }
    }
    return !fx.failed;
}

void GfxRenderingAPIDX11::DrawSky(int fbId, int drawingFbId, const PostFxSettings& s) {
    const FramebufferDX11& fb = mFrameBuffers[fbId];
    const TextureData& target = mTextures[fb.texture_id];
    if (!fb.render_target_view || target.width == 0 || target.height == 0 || !EffectsReady()) {
        return;
    }
    PostFxD3D11& fx = *mPostFx;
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

void GfxRenderingAPIDX11::BlurFramebuffer(int fbId, float strength) {
    if (fbId < 0 || fbId >= (int)mFrameBuffers.size()) {
        return;
    }
    const FramebufferDX11& fb = mFrameBuffers[fbId];
    const TextureData& picture = mTextures[fb.texture_id];
    const int w = (int)picture.width, h = (int)picture.height;
    if (!fb.render_target_view || !picture.resource_view || fb.msaa_level > 1 || w < 16 || h < 16 || !EffectsReady()) {
        return;
    }
    PostFxD3D11& fx = *mPostFx;
    D3D11_VIEWPORT previousViewport = {};
    UINT viewportCount = 1;
    mContext->RSGetViewports(&viewportCount, &previousViewport);

    bool ok = MakeTargets(mDevice.Get(), fx, w, h);
    if (ok) {
        ID3D11ShaderResourceView* views[POSTFX_TEX_COUNT];
        for (int i = 0; i < POSTFX_TEX_COUNT; i++) {
            views[i] = fx.targets[i].view.Get();
        }
        views[POSTFX_SOURCE] = picture.resource_view.Get();
        BeginPasses(mContext.Get(), fx);
        RunBlurInPlace(BlurLookForStrength(strength), w, h,
                       [&](const PostFxPass& pass, const float(&params)[kPostFxParams][4]) {
                           ID3D11RenderTargetView* target = pass.target == POSTFX_SOURCE
                                                                ? fb.render_target_view.Get()
                                                                : fx.targets[pass.target].target.Get();
                           ok = ok && DrawPass(mDevice.Get(), mContext.Get(), mD3dCompile, fx, pass, target, views,
                                               params);
                       });
    }
    if (!ok) {
        fx.failed = true;
        SPDLOG_ERROR("[effects] screen effects disabled: the picture could not be blurred");
    }
    RestoreGameState(viewportCount > 0 ? &previousViewport : nullptr);
}

bool GfxRenderingAPIDX11::DrawShadows(int fbId, const ShadowCasters& casters, const PostFxSettings& s) {
    const FramebufferDX11& fb = mFrameBuffers[fbId];
    const TextureData& picture = mTextures[fb.texture_id];
    const int w = (int)picture.width, h = (int)picture.height;
    if (!mPostFx) {
        mPostFx = std::make_shared<PostFxD3D11>();
    }
    PostFxD3D11& fx = *mPostFx;
    if (fx.failed || fx.shadowsFailed || !fb.render_target_view || !fb.depth_stencil_srv || fb.msaa_level > 1 || w < 16 ||
        h < 16) {
        return false;
    }
    auto giveUp = [&]() {
        fx.shadowsFailed = true;
        SPDLOG_ERROR("[effects] shadows disabled: setup failed");
        return false;
    };
    if (!fx.initialized) {
        fx.initialized = true;
        if (!InitEffects(mDevice.Get(), mD3dCompile, fx)) {
            fx.failed = true;
            return giveUp();
        }
    }
    if (!fx.shadowsReady) {
        if (!InitShadows(mDevice.Get(), mD3dCompile, fx)) {
            return giveUp();
        }
        fx.shadowsReady = true;
    }
    if (!UploadCasters(mDevice.Get(), mContext.Get(), casters, fx)) {
        return giveUp();
    }

    D3D11_VIEWPORT previousViewport = {};
    UINT viewportCount = 1;
    mContext->RSGetViewports(&viewportCount, &previousViewport);

    // The shadow map, both sides of every triangle.
    ID3D11ShaderResourceView* const noInputs[kPostFxInputs] = {};
    mContext->PSSetShaderResources(0, kPostFxInputs, noInputs);
    const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    mContext->OMSetRenderTargets(1, fx.shadowMap.target.GetAddressOf(), fx.shadowDepthView.Get());
    mContext->ClearRenderTargetView(fx.shadowMap.target.Get(), white);
    mContext->ClearDepthStencilView(fx.shadowDepthView.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
    const UINT stride = sizeof(ShadowCasters::Vertex), offset = 0;
    mContext->IASetInputLayout(fx.casterLayout.Get());
    mContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    mContext->IASetVertexBuffers(0, 1, fx.casterVertices.GetAddressOf(), &stride, &offset);
    mContext->VSSetShader(fx.casterVertexShader.Get(), nullptr, 0);
    mContext->PSSetShader(fx.casterPixelShader.Get(), nullptr, 0);
    mContext->VSSetConstantBuffers(3, 1, fx.casterParams.GetAddressOf());
    mContext->PSSetConstantBuffers(3, 1, fx.casterParams.GetAddressOf());
    mContext->RSSetState(fx.rasterizer.Get());
    mContext->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    mContext->OMSetDepthStencilState(fx.casterDepthState.Get(), 0);
    bool ok = true;
    for (int map = 0; ok && map < (s.lamp.strength > 0.0f ? 3 : 2); map++) {
        const ShadowMapView view = GetShadowMapView(s.shadow, s.lamp, casters, map);
        const D3D11_VIEWPORT viewport = { (float)(map * kShadowMapSize), 0.0f, (float)kShadowMapSize,
                                          (float)kShadowMapSize,         0.0f, 1.0f };
        mContext->RSSetViewports(1, &viewport);
        ok = SetCasterParams(mContext.Get(), fx, view, false);
        mContext->Draw((UINT)view.solidCount, (UINT)view.firstSolid);
        if (view.firstCutOut >= casters.cutOuts.size()) {
            continue;
        }
        ok = ok && SetCasterParams(mContext.Get(), fx, view, true);
        for (size_t i = view.firstCutOut; i < casters.cutOuts.size(); i++) {
            const ShadowCasters::CutOut& batch = casters.cutOuts[i];
            const TextureData& texture = mTextures[batch.texture];
            mContext->PSSetShaderResources(0, 1, texture.resource_view.GetAddressOf());
            mContext->PSSetSamplers(0, 1, texture.sampler_state.GetAddressOf());
            mContext->Draw((UINT)batch.count, (UINT)(casters.solidVertices.size() + batch.first));
        }
    }

    // Darken the picture so far. Its depth can't be read while it is still being drawn with.
    mContext->OMSetRenderTargets(0, nullptr, nullptr);
    ok = ok && CopyDepth(mDevice.Get(), mContext.Get(), fb.depth_stencil_srv.Get(), fx, w, h);
    if (ok && (fx.pictureWidth != w || fx.pictureHeight != h)) {
        ok = MakeTarget(mDevice.Get(), fx.picture, w, h);
        fx.pictureWidth = ok ? w : 0;
        fx.pictureHeight = h;
    }
    if (ok) {
        mContext->CopyResource(fx.picture.texture.Get(), picture.texture.Get());
        const PostFxPass pass = { POSTFX_PASS_SHADOW, POSTFX_OUT, w, h,
                                  { POSTFX_SHADOW_MAP, POSTFX_SOURCE, POSTFX_NONE, POSTFX_NONE, POSTFX_DEPTH } };
        ID3D11ShaderResourceView* views[POSTFX_TEX_COUNT] = {};
        views[POSTFX_SHADOW_MAP] = fx.shadowMap.view.Get();
        views[POSTFX_SOURCE] = fx.picture.view.Get();
        views[POSTFX_DEPTH] = fx.depthView.Get();
        float params[kPostFxParams][4] = {};
        FillShadowParams(s, w, h, params);
        BeginPasses(mContext.Get(), fx);
        ok = DrawPass(mDevice.Get(), mContext.Get(), mD3dCompile, fx, pass, fb.render_target_view.Get(), views, params);
    }
    ID3D11Buffer* const noBuffer = nullptr;
    mContext->VSSetConstantBuffers(3, 1, &noBuffer);
    mContext->PSSetConstantBuffers(3, 1, &noBuffer);
    mLastVertexBufferStride = 0; // another vertex buffer was set
    RestoreGameState(viewportCount > 0 ? &previousViewport : nullptr);
    return ok || giveUp();
}

} // namespace Fast

#endif
