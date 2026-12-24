// Draws the Artist Hub's grass, water, waterfalls and mist (scene_art.h) with Direct3D 11.
#ifdef ENABLE_DX11

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include <windows.h>
#include <wrl/client.h>

#include <dxgi1_3.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include "fast/backends/gfx_direct3d_common.h"
#include "fast/backends/scene_painter.h"
#include "spdlog/spdlog.h"

namespace Fast {

using Microsoft::WRL::ComPtr;

namespace {

struct PainterProgram {
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11InputLayout> layout;
    UINT size[2] = {}; // of a corner in each buffer
};

struct PainterPicture {
    PaintPicture look;
    bool used = false;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11RenderTargetView> target;
    ID3D11SamplerState* sampler = nullptr; // the painter keeps them
};

struct PainterBuffer {
    bool used = false;
    bool often = false;
    size_t room = 0;
    ComPtr<ID3D11Buffer> buffer;
};

// Puts something new into the first free place of a list. Its number: that place + 1.
template <typename T> PaintId Keep(std::vector<T>& list, T thing) {
    thing.used = true;
    for (size_t i = 0; i < list.size(); i++) {
        if (!list[i].used) {
            list[i] = thing;
            return (PaintId)i + 1;
        }
    }
    list.push_back(thing);
    return (PaintId)list.size();
}

DXGI_FORMAT FormatOf(CornerPart part) {
    switch (part) {
        case CornerPart::Float1:
            return DXGI_FORMAT_R32_FLOAT;
        case CornerPart::Float2:
            return DXGI_FORMAT_R32G32_FLOAT;
        case CornerPart::Float3:
            return DXGI_FORMAT_R32G32B32_FLOAT;
        case CornerPart::Color:
            return DXGI_FORMAT_R8G8B8A8_UNORM;
        case CornerPart::Signed:
            return DXGI_FORMAT_R8G8B8A8_SNORM;
    }
    return DXGI_FORMAT_UNKNOWN;
}

struct PixelFormat {
    DXGI_FORMAT format;
    UINT size; // bytes a pixel
};

PixelFormat FormatOf(PaintPicture::Kind kind) {
    switch (kind) {
        case PaintPicture::Kind::Halves:
            return { DXGI_FORMAT_R16G16B16A16_FLOAT, 8 };
        case PaintPicture::Kind::Floats:
            return { DXGI_FORMAT_R32G32B32A32_FLOAT, 16 };
        default:
            return { DXGI_FORMAT_R8G8B8A8_UNORM, 4 };
    }
}

bool Compile(pD3DCompile compile, const std::string& text, const SharedShader& shader, bool vertex,
             ComPtr<ID3DBlob>& blob) {
    const D3D_SHADER_MACRO macros[] = { { vertex ? "VERTEX" : "PIXEL", "1" }, { nullptr, nullptr } };
    ComPtr<ID3DBlob> errors;
    const HRESULT result = compile(text.c_str(), text.size(), shader.name, macros, nullptr,
                                   vertex ? "vertexEntry" : "fragmentEntry", vertex ? "vs_4_0" : "ps_4_0",
                                   D3DCOMPILE_OPTIMIZATION_LEVEL2, 0, blob.GetAddressOf(), errors.GetAddressOf());
    if (FAILED(result)) {
        SPDLOG_ERROR("[effects] {} failed to compile: {}", shader.name,
                     errors ? (const char*)errors->GetBufferPointer() : "no details");
        return false;
    }
    return true;
}

} // namespace

class ScenePainterD3D11 final : public ScenePainter {
  public:
    explicit ScenePainterD3D11(GfxRenderingAPIDX11& api) : mApi(api) {
    }

    bool Start(int fbId) override {
        mDevice = mApi.mDevice.Get();
        mContext = mApi.mContext.Get();
        mFrame = &mApi.mFrameBuffers[fbId];
        const TextureData& picture = mApi.mTextures[mFrame->texture_id];
        if (!mFrame->render_target_view || !MakeShared()) {
            return false;
        }
        mWidth = (int)picture.width;
        mHeight = (int)picture.height;
        UINT count = 1;
        mContext->RSGetViewports(&count, &mGameViewport);
        if (count == 0) {
            mGameViewport = { 0.0f, 0.0f, (float)mWidth, (float)mHeight, 0.0f, 1.0f };
        }
        mViewport[0] = mGameViewport.TopLeftX;
        mViewport[1] = mGameViewport.TopLeftY;
        mViewport[2] = mGameViewport.Width;
        mViewport[3] = mGameViewport.Height;
        mContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        // Slot 3: the game's own shaders use 0 to 2.
        mContext->VSSetConstantBuffers(3, 1, mValues.GetAddressOf());
        mContext->PSSetConstantBuffers(3, 1, mValues.GetAddressOf());
        DrawInto(0, false);
        return true;
    }

    void Finish() override {
        LetGoOfPictures();
        ID3D11Buffer* const none = nullptr;
        const UINT zero = 0;
        mContext->IASetVertexBuffers(1, 1, &none, &zero, &zero);
        mApi.mLastVertexBufferStride = 0;
        mApi.RestoreGameState(&mGameViewport);
    }

    bool CanCopy(int fbId) override {
        const FramebufferDX11& fb = mApi.mFrameBuffers[fbId];
        return fb.render_target_view && fb.depth_stencil_view && fb.depth_stencil_srv && fb.msaa_level <= 1;
    }

    int Width() override {
        return mWidth;
    }
    int Height() override {
        return mHeight;
    }
    const float* Viewport() override {
        return mViewport;
    }
    bool TurnsMatrices() override {
        return true;
    }

    PaintId MakeProgram(const SharedShader& shader) override {
        const std::string text = HlslText(shader);
        PainterProgram made;
        ComPtr<ID3DBlob> vertex, pixel;
        if (!Compile(mApi.mD3dCompile, text, shader, true, vertex) || !Compile(mApi.mD3dCompile, text, shader, false, pixel) ||
            FAILED(mDevice->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr,
                                               made.vertex.GetAddressOf())) ||
            FAILED(mDevice->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr,
                                              made.pixel.GetAddressOf()))) {
            SPDLOG_ERROR("[effects] {} disabled: setup failed", shader.name);
            return 0;
        }
        std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
        for (size_t i = 0; i < shader.corners.parts.size(); i++) {
            const ShaderCorner& part = shader.corners.parts[i];
            const bool copies = part.buffer == 1;
            elements.push_back({ "CORNER", (UINT)i, FormatOf(part.part), (UINT)part.buffer, (UINT)part.offset,
                                 copies ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA, copies ? 1u : 0u });
        }
        if (FAILED(mDevice->CreateInputLayout(elements.data(), (UINT)elements.size(), vertex->GetBufferPointer(),
                                              vertex->GetBufferSize(), made.layout.GetAddressOf()))) {
            SPDLOG_ERROR("[effects] {} disabled: setup failed", shader.name);
            return 0;
        }
        made.size[0] = (UINT)shader.corners.size[0];
        made.size[1] = (UINT)shader.corners.size[1];
        mPrograms.push_back(made);
        return (PaintId)mPrograms.size();
    }

    PaintId MakePicture(const PaintPicture& look, const void* data) override {
        PainterPicture picture;
        picture.look = look;
        picture.sampler = SamplerFor(look);
        Make(picture, data);
        return Keep(mPictures, picture);
    }

    void ChangePicture(PaintId id, const void* data) override {
        const PainterPicture& picture = mPictures[id - 1];
        if (picture.texture) {
            mContext->UpdateSubresource(picture.texture.Get(), 0, nullptr, data,
                                        (UINT)picture.look.width * FormatOf(picture.look.kind).size, 0);
        }
    }

    void MakeLevels(PaintId id) override {
        if (mPictures[id - 1].view) {
            mContext->GenerateMips(mPictures[id - 1].view.Get());
        }
    }

    void FreePicture(PaintId id) override {
        if (id > 0) {
            mPictures[id - 1] = {};
        }
    }

    PaintId MakeBuffer(bool often) override {
        PainterBuffer buffer;
        buffer.often = often;
        return Keep(mBuffers, buffer);
    }

    void FillBuffer(PaintId id, const void* data, size_t size) override {
        PainterBuffer& buffer = mBuffers[id - 1];
        if (size == 0) {
            return;
        }
        D3D11_BUFFER_DESC desc = {};
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER;
        if (!buffer.often) {
            desc.ByteWidth = (UINT)size;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            const D3D11_SUBRESOURCE_DATA content = { data, 0, 0 };
            Check(mDevice->CreateBuffer(&desc, &content, buffer.buffer.ReleaseAndGetAddressOf()));
            return;
        }
        if (buffer.room < size) {
            buffer.room = size * 3 / 2;
            desc.ByteWidth = (UINT)buffer.room;
            desc.Usage = D3D11_USAGE_DYNAMIC;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (!Check(mDevice->CreateBuffer(&desc, nullptr, buffer.buffer.ReleaseAndGetAddressOf()))) {
                buffer.room = 0;
                return;
            }
        }
        Write(buffer.buffer.Get(), data, size);
    }

    void FreeBuffer(PaintId id) override {
        if (id > 0) {
            mBuffers[id - 1] = {};
        }
    }

    void CopyFrame(PaintId to) override {
        PainterPicture& picture = mPictures[to - 1];
        if (!picture.texture || picture.look.width != mWidth || picture.look.height != mHeight) {
            picture.look.width = mWidth;
            picture.look.height = mHeight;
            Make(picture, nullptr);
        }
        LetGoOfPictures();
        if (picture.texture) {
            mContext->CopyResource(picture.texture.Get(), mApi.mTextures[mFrame->texture_id].texture.Get());
        }
    }

    void CopyDepth() override {
        ComPtr<ID3D11Resource> game;
        mFrame->depth_stencil_srv->GetResource(game.GetAddressOf());
        if (mDepthWidth != mWidth || mDepthHeight != mHeight) {
            // The same kind of texture as the game's, seen through the same kind of view.
            ComPtr<ID3D11Texture2D> texture;
            D3D11_TEXTURE2D_DESC desc;
            D3D11_SHADER_RESOURCE_VIEW_DESC view;
            if (!Check(game.As(&texture))) {
                return;
            }
            texture->GetDesc(&desc);
            mFrame->depth_stencil_srv->GetDesc(&view);
            if (!Check(mDevice->CreateTexture2D(&desc, nullptr, mDepth.ReleaseAndGetAddressOf())) ||
                !Check(mDevice->CreateShaderResourceView(mDepth.Get(), &view, mDepthView.ReleaseAndGetAddressOf()))) {
                return;
            }
            mDepthWidth = mWidth;
            mDepthHeight = mHeight;
        }
        LetGoOfPictures();
        mContext->CopyResource(mDepth.Get(), game.Get());
    }

    void RestoreDepth() override {
        ComPtr<ID3D11Resource> game;
        mFrame->depth_stencil_srv->GetResource(game.GetAddressOf());
        LetGoOfPictures();
        mContext->CopyResource(game.Get(), mDepth.Get());
    }

    void DrawInto(PaintId id, bool clear) override {
        LetGoOfPictures(); // a picture can't be drawn into while a shader still has it
        if (id == 0) {
            mContext->OMSetRenderTargets(1, mFrame->render_target_view.GetAddressOf(),
                                         mFrame->has_depth_buffer ? mFrame->depth_stencil_view.Get() : nullptr);
            mContext->RSSetViewports(1, &mGameViewport);
            mContext->RSSetState(mWithinScissor.Get());
            return;
        }
        const PainterPicture& picture = mPictures[id - 1];
        mContext->OMSetRenderTargets(1, picture.target.GetAddressOf(), nullptr);
        const D3D11_VIEWPORT viewport = { 0.0f, 0.0f, (float)picture.look.width, (float)picture.look.height,
                                          0.0f, 1.0f };
        mContext->RSSetViewports(1, &viewport);
        mContext->RSSetState(mWhole.Get());
        if (clear && picture.target) {
            const float none[4] = {};
            mContext->ClearRenderTargetView(picture.target.Get(), none);
        }
    }

    void SetProgram(PaintId id) override {
        mProgram = &mPrograms[id - 1];
        mContext->IASetInputLayout(mProgram->layout.Get());
        mContext->VSSetShader(mProgram->vertex.Get(), nullptr, 0);
        mContext->PSSetShader(mProgram->pixel.Get(), nullptr, 0);
    }

    void SetLook(const PaintLook& look) override {
        mContext->OMSetBlendState(BlendFor(look), nullptr, 0xFFFFFFFF);
        mContext->OMSetDepthStencilState(DepthFor(look), look.stencil.mark);
    }

    void SetValues(const void* values, size_t size) override {
        Write(mValues.Get(), values, size);
    }

    void SetPicture(int slot, PaintId id) override {
        ID3D11ShaderResourceView* view = mBlank.view.Get();
        ID3D11SamplerState* sampler = mBlank.sampler;
        if (id == kDepthCopy) {
            view = mDepthView.Get();
        } else if (id > 0) {
            view = mPictures[id - 1].view.Get();
            sampler = mPictures[id - 1].sampler;
        }
        mContext->VSSetShaderResources((UINT)slot, 1, &view);
        mContext->PSSetShaderResources((UINT)slot, 1, &view);
        mContext->VSSetSamplers((UINT)slot, 1, &sampler);
        mContext->PSSetSamplers((UINT)slot, 1, &sampler);
    }

    void SetCorners(int slot, PaintId buffer) override {
        const UINT size = mProgram->size[slot], start = 0;
        mContext->IASetVertexBuffers((UINT)slot, 1, mBuffers[buffer - 1].buffer.GetAddressOf(), &size, &start);
    }

    void Draw(uint32_t first, uint32_t count) override {
        mContext->Draw(count, first);
    }

    void DrawCopies(PaintId order, uint32_t first, uint32_t count, uint32_t copies) override {
        mContext->IASetIndexBuffer(mBuffers[order - 1].buffer.Get(), DXGI_FORMAT_R32_UINT, 0);
        mContext->DrawIndexedInstanced(count, copies, first, 0, 0);
    }

  private:
    static constexpr UINT kMostValues = 4096; // bytes

    // Says so once: without what couldn't be made, things are missing from the picture, but the game goes on.
    bool Check(HRESULT result) {
        if (FAILED(result) && !mTold) {
            mTold = true;
            SPDLOG_ERROR("[effects] grass or water is incomplete: error {:x}", (uint32_t)result);
        }
        return SUCCEEDED(result);
    }

    // What every program uses. False when it can't be made.
    bool MakeShared() {
        if (mValues) {
            return true;
        }
        if (mTold) {
            return false;
        }
        D3D11_RASTERIZER_DESC raster = {};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = false; // like the game
        raster.MultisampleEnable = true;
        D3D11_BUFFER_DESC values = {};
        values.ByteWidth = kMostValues;
        values.Usage = D3D11_USAGE_DYNAMIC;
        values.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        values.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (!Check(mDevice->CreateRasterizerState(&raster, mWhole.GetAddressOf()))) {
            return false;
        }
        raster.ScissorEnable = true;
        const uint8_t none[4] = {};
        mBlank.sampler = SamplerFor({});
        Make(mBlank, none);
        return Check(mDevice->CreateRasterizerState(&raster, mWithinScissor.GetAddressOf())) &&
               Check(mDevice->CreateBuffer(&values, nullptr, mValues.GetAddressOf()));
    }

    void Write(ID3D11Buffer* buffer, const void* data, size_t size) {
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (Check(mContext->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            memcpy(mapped.pData, data, size);
            mContext->Unmap(buffer, 0);
        }
    }

    void LetGoOfPictures() {
        ID3D11ShaderResourceView* const none[kMostShaderPictures] = {};
        mContext->VSSetShaderResources(0, kMostShaderPictures, none);
        mContext->PSSetShaderResources(0, kMostShaderPictures, none);
    }

    void Make(PainterPicture& picture, const void* data) {
        const PaintPicture& look = picture.look;
        const PixelFormat format = FormatOf(look.kind);
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = (UINT)look.width;
        desc.Height = (UINT)look.height;
        desc.MipLevels = look.levels ? 0 : 1;
        desc.ArraySize = 1;
        desc.Format = format.format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        // Its smaller versions are drawn too.
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | (look.target || look.levels ? D3D11_BIND_RENDER_TARGET : 0);
        desc.MiscFlags = look.levels ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
        picture.view.Reset();
        picture.target.Reset();
        if (!Check(mDevice->CreateTexture2D(&desc, nullptr, picture.texture.ReleaseAndGetAddressOf())) ||
            !Check(mDevice->CreateShaderResourceView(picture.texture.Get(), nullptr, picture.view.GetAddressOf())) ||
            (look.target &&
             !Check(mDevice->CreateRenderTargetView(picture.texture.Get(), nullptr, picture.target.GetAddressOf())))) {
            picture.texture.Reset();
            return;
        }
        if (data != nullptr) {
            mContext->UpdateSubresource(picture.texture.Get(), 0, nullptr, data, (UINT)look.width * format.size, 0);
            if (look.levels) {
                mContext->GenerateMips(picture.view.Get());
            }
        }
    }

    ID3D11SamplerState* SamplerFor(const PaintPicture& look) {
        ComPtr<ID3D11SamplerState>& sampler = mSamplers[(look.smooth ? 1 : 0) | (look.repeat ? 2 : 0)];
        if (!sampler) {
            D3D11_SAMPLER_DESC desc = {};
            desc.Filter = look.smooth ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_MIN_MAG_MIP_POINT;
            desc.AddressU = desc.AddressV = desc.AddressW =
                look.repeat ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
            desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
            desc.MaxAnisotropy = 1;
            desc.MaxLOD = D3D11_FLOAT32_MAX;
            Check(mDevice->CreateSamplerState(&desc, sampler.GetAddressOf()));
        }
        return sampler.Get();
    }

    ID3D11BlendState* BlendFor(const PaintLook& look) {
        const int key = (int)look.blend * 4 + (look.color ? 1 : 0) + (look.alpha ? 2 : 0);
        ComPtr<ID3D11BlendState>& state = mBlends[key];
        if (!state) {
            D3D11_BLEND_DESC desc = {};
            D3D11_RENDER_TARGET_BLEND_DESC& to = desc.RenderTarget[0];
            to.BlendEnable = look.blend != PaintBlend::None;
            to.SrcBlend = look.blend == PaintBlend::CoverTinted ? D3D11_BLEND_ONE : D3D11_BLEND_SRC_ALPHA;
            to.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            to.BlendOp = D3D11_BLEND_OP_ADD;
            const bool average = look.blend == PaintBlend::Average;
            to.SrcBlendAlpha = average ? D3D11_BLEND_ONE : D3D11_BLEND_ZERO;
            to.DestBlendAlpha = average ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_ONE;
            to.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            const UINT8 color =
                D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
            to.RenderTargetWriteMask =
                look.color ? (UINT8)(color | (look.alpha ? D3D11_COLOR_WRITE_ENABLE_ALPHA : 0)) : (UINT8)0;
            Check(mDevice->CreateBlendState(&desc, state.GetAddressOf()));
        }
        return state.Get();
    }

    ID3D11DepthStencilState* DepthFor(const PaintLook& look) {
        const PaintStencil& stencil = look.stencil;
        const uint32_t key = (look.depthTest ? 1u : 0u) | (look.depthWrite ? 2u : 0u) | (uint32_t)stencil.when << 2 |
                             (uint32_t)stencil.then << 4 | (uint32_t)stencil.reads << 8 |
                             (uint32_t)stencil.writes << 16;
        ComPtr<ID3D11DepthStencilState>& state = mDepths[key];
        if (!state) {
            D3D11_DEPTH_STENCIL_DESC desc = {};
            desc.DepthEnable = look.depthTest;
            desc.DepthWriteMask = look.depthWrite ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
            desc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
            desc.StencilEnable = stencil.Used();
            desc.StencilReadMask = stencil.reads;
            desc.StencilWriteMask = stencil.writes;
            D3D11_DEPTH_STENCILOP_DESC& side = desc.FrontFace;
            side.StencilFailOp = side.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
            side.StencilFunc =
                stencil.when == PaintStencil::When::Equal ? D3D11_COMPARISON_EQUAL : D3D11_COMPARISON_ALWAYS;
            switch (stencil.then) {
                case PaintStencil::Then::Keep:
                    side.StencilPassOp = D3D11_STENCIL_OP_KEEP;
                    break;
                case PaintStencil::Then::Replace:
                    side.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
                    break;
                case PaintStencil::Then::Increase:
                    side.StencilPassOp = D3D11_STENCIL_OP_INCR_SAT;
                    break;
                case PaintStencil::Then::Invert:
                    side.StencilPassOp = D3D11_STENCIL_OP_INVERT;
                    break;
            }
            desc.BackFace = desc.FrontFace;
            Check(mDevice->CreateDepthStencilState(&desc, state.GetAddressOf()));
        }
        return state.Get();
    }

    GfxRenderingAPIDX11& mApi;
    ID3D11Device* mDevice = nullptr;
    ID3D11DeviceContext* mContext = nullptr;
    const FramebufferDX11* mFrame = nullptr;
    int mWidth = 0, mHeight = 0;
    D3D11_VIEWPORT mGameViewport = {};
    float mViewport[4] = {};
    bool mTold = false;

    std::vector<PainterProgram> mPrograms;
    std::vector<PainterPicture> mPictures;
    std::vector<PainterBuffer> mBuffers;
    const PainterProgram* mProgram = nullptr;

    ComPtr<ID3D11Buffer> mValues;
    ComPtr<ID3D11RasterizerState> mWithinScissor, mWhole;
    ComPtr<ID3D11SamplerState> mSamplers[4];
    PainterPicture mBlank; // where a program has no picture to show
    std::map<int, ComPtr<ID3D11BlendState>> mBlends;
    std::map<uint32_t, ComPtr<ID3D11DepthStencilState>> mDepths;

    ComPtr<ID3D11Texture2D> mDepth; // kDepthCopy
    ComPtr<ID3D11ShaderResourceView> mDepthView;
    int mDepthWidth = 0, mDepthHeight = 0;
};

ScenePainter* GfxRenderingAPIDX11::GetPainter() {
    if (!mPainter) {
        mPainter = std::make_unique<ScenePainterD3D11>(*this);
    }
    return mPainter.get();
}

} // namespace Fast

#endif
