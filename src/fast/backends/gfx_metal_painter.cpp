// Draws the Artist Hub's grass, water, waterfalls and mist (scene_art.h) with Metal.
#ifdef __APPLE__

#include "fast/backends/gfx_metal.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include <Metal/Metal.hpp>
#include <spdlog/spdlog.h>

#include "fast/backends/scene_painter.h"

namespace Fast {
namespace {

// Where the shaders of shared_shader.cpp find things.
constexpr NS::UInteger kValuesBuffer = 2;

struct PainterProgram {
    MTL::Function* vertex = nullptr;
    MTL::Function* fragment = nullptr;
    MTL::VertexDescriptor* corners = nullptr;
    size_t pictures = 0;
    bool copies = false;
};

struct PainterPicture {
    PaintPicture look;
    bool used = false;
    MTL::Texture* texture = nullptr;
};

struct PainterBuffer {
    bool used = false;
    MTL::Buffer* buffer = nullptr;
};

NS::String* ToNs(const std::string& text) {
    return NS::String::string(text.c_str(), NS::UTF8StringEncoding);
}

// What is on its way to the graphics card keeps the old one until it has been drawn.
template <typename T> void Replace(T*& old, T* with) {
    if (old != nullptr) {
        old->release();
    }
    old = with;
}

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

MTL::VertexFormat FormatOf(CornerPart part) {
    switch (part) {
        case CornerPart::Float1:
            return MTL::VertexFormatFloat;
        case CornerPart::Float2:
            return MTL::VertexFormatFloat2;
        case CornerPart::Float3:
            return MTL::VertexFormatFloat3;
        case CornerPart::Color:
            return MTL::VertexFormatUChar4Normalized;
        case CornerPart::Signed:
            return MTL::VertexFormatChar4Normalized;
    }
    return MTL::VertexFormatInvalid;
}

struct PixelFormat {
    MTL::PixelFormat format;
    size_t size; // bytes a pixel
};

PixelFormat FormatOf(PaintPicture::Kind kind) {
    switch (kind) {
        case PaintPicture::Kind::Halves:
        case PaintPicture::Kind::Floats: // M1 and M2 can't smooth between whole floats
            return { MTL::PixelFormatRGBA16Float, 8 };
        default:
            return { MTL::PixelFormatRGBA8Unorm, 4 };
    }
}

// Too big becomes infinite, too small becomes 0.
uint16_t HalfFloat(float value) {
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    const uint32_t sign = bits >> 16 & 0x8000;
    const int exponent = (int)(bits >> 23 & 0xFF) - 127 + 15;
    if (exponent <= 0) {
        return (uint16_t)sign;
    }
    if (exponent >= 31) {
        return (uint16_t)(sign | 0x7C00);
    }
    // Rounding up may carry into the exponent, as it should.
    return (uint16_t)(sign | (((uint32_t)exponent << 10 | (bits >> 13 & 0x3FF)) + (bits >> 12 & 1)));
}

std::vector<uint16_t> HalfFloats(const float* values, size_t count) {
    std::vector<uint16_t> halves(count);
    std::transform(values, values + count, halves.begin(), HalfFloat);
    return halves;
}

MTL::Texture* MakeTexture(MTL::Device* device, MTL::PixelFormat format, int width, int height, bool levels,
                          MTL::TextureUsage usage, bool filledByUs) {
    MTL::TextureDescriptor* desc = MTL::TextureDescriptor::texture2DDescriptor(
        format, (NS::UInteger)std::max(width, 1), (NS::UInteger)std::max(height, 1), levels);
    desc->setUsage(usage);
    if (!filledByUs) {
        desc->setStorageMode(MTL::StorageModePrivate);
    }
    return device->newTexture(desc);
}

// The next smaller version of a picture: each pixel the average of the four it covers.
std::vector<uint8_t> Half(const std::vector<uint8_t>& from, int width, int height) {
    const int w = std::max(width / 2, 1), h = std::max(height / 2, 1);
    std::vector<uint8_t> to((size_t)w * h * 4);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            const int x0 = std::min(x * 2, width - 1), x1 = std::min(x * 2 + 1, width - 1);
            const int y0 = std::min(y * 2, height - 1), y1 = std::min(y * 2 + 1, height - 1);
            for (int c = 0; c < 4; c++) {
                const auto at = [&](int px, int py) { return (int)from[((size_t)py * width + px) * 4 + c]; };
                const int sum = at(x0, y0) + at(x1, y0) + at(x0, y1) + at(x1, y1);
                to[((size_t)y * w + x) * 4 + c] = (uint8_t)((sum + 2) / 4);
            }
        }
    }
    return to;
}

// Copies the game's depth into the marked one (see ScenePainterMetal::mMarked).
const char* const kDepthShader = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct Whole {
    float4 position [[position]];
};
vertex Whole depthVertex(uint corner [[vertex_id]]) {
    Whole result;
    result.position = float4(corner == 1 ? 3.0 : -1.0, corner == 2 ? 3.0 : -1.0, 0.0, 1.0);
    return result;
}
struct Depth {
    float depth [[depth(any)]];
};
fragment Depth depthFragment(Whole whole [[stage_in]], depth2d<float> game [[texture(0)]]) {
    Depth result;
    result.depth = game.read(uint2(whole.position.xy));
    return result;
}
)MSL";

} // namespace

class ScenePainterMetal final : public ScenePainter {
  public:
    explicit ScenePainterMetal(GfxRenderingAPIMetal& api) : mApi(api) {
    }

    bool Start(int fbId) override {
        mDevice = mApi.mDevice;
        mFbId = fbId;
        mFrame = &mApi.mFramebuffers[fbId];
        const TextureDataMetal& picture = mApi.mTextures[mFrame->mTextureId];
        if (picture.texture == nullptr || mFrame->mCommandBuffer == nullptr || mFrame->mCommandEncoder == nullptr ||
            !MakeShared()) {
            return false;
        }
        mWidth = (int)picture.width;
        mHeight = (int)picture.height;
        mViewport[0] = (float)mFrame->mViewport->originX;
        mViewport[1] = (float)mFrame->mViewport->originY;
        mViewport[2] = (float)mFrame->mViewport->width;
        mViewport[3] = (float)mFrame->mViewport->height;
        mMarkedReady = false;
        mTarget = 0;
        // As long as nothing has to be copied, in the pass the game is drawing in. With MSAA its depth would be lost
        // by ending that.
        mBorrowed = true;
        mMarking = false;
        mEncoder = mFrame->mCommandEncoder;
        SetUpEncoder();
        return true;
    }

    void Finish() override {
        if (!mBorrowed) {
            EndEncoder();
            mApi.ResumeEncoder(mFbId);
            return;
        }
        mEncoder = nullptr;
        // Have the game set again whatever it remembers as set.
        mFrame->mHasBoundVertexShader = false;
        mFrame->mHasBoundFragShader = false;
        mFrame->mLastShaderProgram = nullptr;
        for (int i = 0; i < SHADER_MAX_TEXTURES; i++) {
            mFrame->mLastBoundTextures[i] = nullptr;
            mFrame->mLastBoundSamplers[i] = nullptr;
        }
        mFrame->mLastDepthTest = -1;
        mFrame->mLastDepthMask = -1;
        mFrame->mLastZmodeDecal = -1;
    }

    bool CanCopy(int fbId) override {
        const FramebufferMetal& fb = mApi.mFramebuffers[fbId];
        return mApi.mTextures[fb.mTextureId].texture != nullptr && fb.mHasDepthBuffer && fb.mDepthTexture != nullptr &&
               fb.mMsaaLevel <= 1;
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
        NS::Error* error = nullptr;
        MTL::Library* library = mDevice->newLibrary(ToNs(MslText(shader)), nullptr, &error);
        if (library == nullptr) {
            SPDLOG_ERROR("[effects] {} disabled: {}", shader.name,
                         error != nullptr ? error->localizedDescription()->utf8String() : "no details");
            return 0;
        }
        PainterProgram made;
        made.vertex = library->newFunction(ToNs("vertexEntry"));
        made.fragment = library->newFunction(ToNs("fragmentEntry"));
        library->release();
        made.corners = MTL::VertexDescriptor::alloc()->init();
        for (size_t i = 0; i < shader.corners.parts.size(); i++) {
            const ShaderCorner& part = shader.corners.parts[i];
            MTL::VertexAttributeDescriptor* attribute = made.corners->attributes()->object((NS::UInteger)i);
            attribute->setFormat(FormatOf(part.part));
            attribute->setOffset((NS::UInteger)part.offset);
            attribute->setBufferIndex((NS::UInteger)part.buffer);
        }
        made.copies = shader.corners.size[1] != 0;
        for (int slot = 0; slot < (made.copies ? 2 : 1); slot++) {
            MTL::VertexBufferLayoutDescriptor* layout = made.corners->layouts()->object((NS::UInteger)slot);
            layout->setStride((NS::UInteger)shader.corners.size[slot]);
            layout->setStepFunction(slot == 1 ? MTL::VertexStepFunctionPerInstance : MTL::VertexStepFunctionPerVertex);
        }
        made.pictures = shader.pictures.size();
        mPrograms.push_back(made);
        // Made now for the usual way of drawing, so a mistake shows right away and not in the middle of a picture.
        const PaintId id = (PaintId)mPrograms.size();
        PaintLook usual;
        usual.blend = PaintBlend::Over;
        return PipelineFor(id, usual, false) != nullptr ? id : 0;
    }

    PaintId MakePicture(const PaintPicture& look, const void* data) override {
        PainterPicture picture;
        picture.look = look;
        if (look.kind != PaintPicture::Kind::LikeFrame) {
            picture.texture = Make(look, data);
        }
        return Keep(mPictures, picture);
    }

    void ChangePicture(PaintId id, const void* data) override {
        // A new one: the last picture could still be being drawn with the old.
        PainterPicture& picture = mPictures[id - 1];
        Replace(picture.texture, Make(picture.look, data));
        mPicturesChanged = true;
    }

    void MakeLevels(PaintId id) override {
        MTL::BlitCommandEncoder* blit = StartCopy("Picture Levels");
        blit->generateMipmaps(mPictures[id - 1].texture);
        blit->endEncoding();
    }

    void FreePicture(PaintId id) override {
        if (id > 0) {
            Replace<MTL::Texture>(mPictures[id - 1].texture, nullptr);
            mPictures[id - 1] = {};
        }
    }

    PaintId MakeBuffer(bool often) override {
        return Keep(mBuffers, PainterBuffer{});
    }

    void FillBuffer(PaintId id, const void* data, size_t size) override {
        // A new one every time, for the same reason.
        if (size > 0) {
            Replace(mBuffers[id - 1].buffer,
                    mDevice->newBuffer(data, (NS::UInteger)size, MTL::ResourceStorageModeShared));
            mCornersChanged = true;
        }
    }

    void FreeBuffer(PaintId id) override {
        if (id > 0) {
            Replace<MTL::Buffer>(mBuffers[id - 1].buffer, nullptr);
            mBuffers[id - 1] = {};
        }
    }

    void CopyFrame(PaintId to) override {
        PainterPicture& picture = mPictures[to - 1];
        MTL::Texture* game = GamePicture();
        if (picture.texture == nullptr || picture.look.width != mWidth || picture.look.height != mHeight ||
            picture.texture->pixelFormat() != game->pixelFormat()) {
            picture.look.width = mWidth;
            picture.look.height = mHeight;
            Replace(picture.texture, MakeTexture(mDevice, game->pixelFormat(), mWidth, mHeight, false,
                                                 MTL::TextureUsageShaderRead, false));
        }
        Copy(game, picture.texture, "Picture Copy");
    }

    void CopyDepth() override {
        if (mDepth == nullptr || (int)mDepth->width() != mWidth || (int)mDepth->height() != mHeight) {
            Replace(mDepth, MakeTexture(mDevice, MTL::PixelFormatDepth32Float, mWidth, mHeight, false,
                                        MTL::TextureUsageShaderRead, false));
        }
        Copy(mFrame->mDepthTexture, mDepth, "Depth Copy");
    }

    void RestoreDepth() override {
        Copy(mDepth, mFrame->mDepthTexture, "Depth Back");
    }

    void DrawInto(PaintId id, bool clear) override {
        if (id != mTarget || clear) {
            EndEncoder();
            mTarget = id;
        }
        if (clear) {
            StartEncoder(false, true);
        }
    }

    void SetProgram(PaintId id) override {
        mProgram = id;
        mLookChanged = mPicturesChanged = mCornersChanged = true;
    }

    void SetLook(const PaintLook& look) override {
        mLook = look;
        mLookChanged = true;
    }

    void SetValues(const void* values, size_t size) override {
        mValues.assign((const uint8_t*)values, (const uint8_t*)values + size);
        mValuesChanged = true;
    }

    void SetPicture(int slot, PaintId picture) override {
        mShown[slot] = picture;
        mPicturesChanged = true;
    }

    void SetCorners(int slot, PaintId buffer) override {
        mCorners[slot] = buffer;
        mCornersChanged = true;
    }

    void Draw(uint32_t first, uint32_t count) override {
        if (count > 0 && Prepare()) {
            mEncoder->drawPrimitives(MTL::PrimitiveTypeTriangle, (NS::UInteger)first, (NS::UInteger)count);
        }
    }

    void DrawCopies(PaintId order, uint32_t first, uint32_t count, uint32_t copies) override {
        if (count > 0 && copies > 0 && Prepare()) {
            mEncoder->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle, (NS::UInteger)count, MTL::IndexTypeUInt32,
                                            mBuffers[order - 1].buffer, (NS::UInteger)(first * sizeof(uint32_t)),
                                            (NS::UInteger)copies);
        }
    }

  private:
    // What a pipeline depends on: the program, the blending, which channels are drawn, and the kinds of what is drawn
    // into: colour, depth, stencil and samples.
    using PipelineKey = std::tuple<PaintId, int, bool, bool, int, int, int, int>;

    MTL::Texture* GamePicture() {
        return mApi.mTextures[mFrame->mTextureId].texture;
    }

    // What every program uses. False when it can't be made.
    bool MakeShared() {
        if (mBlank != nullptr) {
            return true;
        }
        if (mFailed) {
            return false;
        }
        const uint8_t none[4] = {};
        mBlank = Make({}, none);
        NS::Error* error = nullptr;
        MTL::Library* library = mDevice->newLibrary(ToNs(kDepthShader), nullptr, &error);
        if (library != nullptr) {
            MTL::Function* vertex = library->newFunction(ToNs("depthVertex"));
            MTL::Function* fragment = library->newFunction(ToNs("depthFragment"));
            MTL::RenderPipelineDescriptor* desc = MTL::RenderPipelineDescriptor::alloc()->init();
            desc->setVertexFunction(vertex);
            desc->setFragmentFunction(fragment);
            desc->setDepthAttachmentPixelFormat(kMarkedFormat);
            desc->setStencilAttachmentPixelFormat(kMarkedFormat);
            mDepthPipeline = mDevice->newRenderPipelineState(desc, &error);
            desc->release();
            vertex->release();
            fragment->release();
            library->release();
        }
        PaintLook everywhere;
        everywhere.depthWrite = true;
        mDepthState = MakeDepthState(everywhere, MTL::CompareFunctionAlways);
        if (mBlank == nullptr || mDepthPipeline == nullptr || mDepthState == nullptr) {
            mFailed = true;
            SPDLOG_ERROR("[effects] grass and water disabled: {}",
                         error != nullptr ? error->localizedDescription()->utf8String() : "setup failed");
            return false;
        }
        return true;
    }

    MTL::Texture* Make(const PaintPicture& look, const void* data) {
        const PixelFormat format = FormatOf(look.kind);
        const MTL::TextureUsage usage =
            MTL::TextureUsageShaderRead | (look.target ? MTL::TextureUsageRenderTarget : MTL::TextureUsageUnknown);
        MTL::Texture* texture =
            MakeTexture(mDevice, format.format, look.width, look.height, look.levels, usage, !look.target);
        if (texture == nullptr || data == nullptr) {
            return texture;
        }
        const auto fill = [&](const void* from, int width, int height, NS::UInteger level) {
            texture->replaceRegion(MTL::Region::Make2D(0, 0, (NS::UInteger)width, (NS::UInteger)height), level, from,
                                   (NS::UInteger)(width * format.size));
        };
        if (look.kind == PaintPicture::Kind::Floats) {
            const std::vector<uint16_t> halves = HalfFloats((const float*)data, (size_t)look.width * look.height * 4);
            fill(halves.data(), look.width, look.height, 0);
        } else {
            fill(data, look.width, look.height, 0);
        }
        if (look.levels && look.kind == PaintPicture::Kind::Bytes) {
            const uint8_t* bytes = (const uint8_t*)data;
            std::vector<uint8_t> smaller(bytes, bytes + (size_t)look.width * look.height * 4);
            int width = look.width, height = look.height;
            for (NS::UInteger level = 1; level < texture->mipmapLevelCount(); level++) {
                smaller = Half(smaller, width, height);
                width = std::max(width / 2, 1);
                height = std::max(height / 2, 1);
                fill(smaller.data(), width, height, level);
            }
        }
        return texture;
    }

    void EndEncoder() {
        if (mEncoder != nullptr) {
            mEncoder->endEncoding();
            mEncoder = nullptr;
        }
        mBorrowed = false;
        mMarking = false;
    }

    MTL::BlitCommandEncoder* StartCopy(const char* name) {
        EndEncoder();
        MTL::BlitCommandEncoder* blit = mFrame->mCommandBuffer->blitCommandEncoder();
        blit->setLabel(ToNs(name));
        return blit;
    }

    void Copy(MTL::Texture* from, MTL::Texture* to, const char* name) {
        if (from != nullptr && to != nullptr) {
            MTL::BlitCommandEncoder* blit = StartCopy(name);
            blit->copyFromTexture(from, to);
            blit->endEncoding();
        }
    }

    static void KeepWhatsThere(MTL::RenderPassAttachmentDescriptor* attachment, MTL::Texture* texture) {
        attachment->setTexture(texture);
        attachment->setLoadAction(MTL::LoadActionLoad);
        attachment->setStoreAction(MTL::StoreActionStore);
    }

    // Starts drawing into the target. marking: with mMarked as its depth.
    void StartEncoder(bool marking, bool clear) {
        if (marking) {
            RefreshMarked();
        }
        MTL::RenderPassDescriptor* desc = MTL::RenderPassDescriptor::renderPassDescriptor();
        MTL::RenderPassColorAttachmentDescriptor* color = desc->colorAttachments()->object(0);
        KeepWhatsThere(color, mTarget == 0 ? GamePicture() : mPictures[mTarget - 1].texture);
        if (clear) {
            color->setLoadAction(MTL::LoadActionClear);
            color->setClearColor(MTL::ClearColor::Make(0.0, 0.0, 0.0, 0.0));
        }
        if (mTarget == 0 && marking) {
            KeepWhatsThere(desc->depthAttachment(), mMarked);
            KeepWhatsThere(desc->stencilAttachment(), mMarked);
        } else if (mTarget == 0 && mFrame->mHasDepthBuffer) {
            KeepWhatsThere(desc->depthAttachment(), mFrame->mDepthTexture);
        }
        mMarking = marking;
        mEncoder = mFrame->mCommandBuffer->renderCommandEncoder(desc);
        mEncoder->setLabel(ToNs("Artist Hub Scene"));
        SetUpEncoder();
    }

    // The state every draw shares.
    void SetUpEncoder() {
        mEncoder->setCullMode(MTL::CullModeNone);
        mEncoder->setTriangleFillMode(MTL::TriangleFillModeFill);
        mEncoder->setDepthBias(0.0f, 0.0f, 0.0f);
        mEncoder->setDepthClipMode(MTL::DepthClipModeClamp); // like the game
        if (mTarget == 0) {
            mEncoder->setViewport(*mFrame->mViewport);
            mEncoder->setScissorRect(*mFrame->mScissorRect);
        } else {
            const PaintPicture& look = mPictures[mTarget - 1].look;
            mEncoder->setViewport(MTL::Viewport{ 0.0, 0.0, (double)look.width, (double)look.height, 0.0, 1.0 });
        }
        mLookChanged = mValuesChanged = mPicturesChanged = mCornersChanged = true;
    }

    // Has mMarked, with the game's depth in it as it is now.
    void RefreshMarked() {
        if (mMarkedReady) {
            return;
        }
        mMarkedReady = true;
        const bool fresh =
            mMarked == nullptr || (int)mMarked->width() != mWidth || (int)mMarked->height() != mHeight;
        if (fresh) {
            Replace(mMarked,
                    MakeTexture(mDevice, kMarkedFormat, mWidth, mHeight, false, MTL::TextureUsageRenderTarget, false));
        }
        MTL::RenderPassDescriptor* desc = MTL::RenderPassDescriptor::renderPassDescriptor();
        KeepWhatsThere(desc->depthAttachment(), mMarked);
        KeepWhatsThere(desc->stencilAttachment(), mMarked);
        desc->depthAttachment()->setLoadAction(MTL::LoadActionDontCare);
        if (fresh) {
            desc->stencilAttachment()->setLoadAction(MTL::LoadActionClear);
        }
        MTL::RenderCommandEncoder* encoder = mFrame->mCommandBuffer->renderCommandEncoder(desc);
        encoder->setLabel(ToNs("Depth To Mark"));
        encoder->setRenderPipelineState(mDepthPipeline);
        encoder->setDepthStencilState(mDepthState);
        encoder->setFragmentTexture(mFrame->mDepthTexture, 0);
        encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, NS::UInteger(0), NS::UInteger(3));
        encoder->endEncoding();
    }

    // Has everything set for the next draw. False when it can't be drawn.
    bool Prepare() {
        // Water marks where it was drawn. What follows stays with that depth, unless it writes to it.
        const bool marking = mLook.stencil.Used() || (mMarking && !mLook.depthWrite);
        if (mEncoder == nullptr || marking != mMarking) {
            EndEncoder();
            StartEncoder(marking, false);
        }
        const PainterProgram& program = mPrograms[mProgram - 1];
        if (mLookChanged) {
            MTL::RenderPipelineState* pipeline = PipelineFor(mProgram, mLook, mMarking);
            if (pipeline == nullptr) {
                return false;
            }
            mEncoder->setRenderPipelineState(pipeline);
            mEncoder->setDepthStencilState(DepthFor(mLook));
            mEncoder->setStencilReferenceValue(mLook.stencil.mark);
        }
        if (mValuesChanged && !mValues.empty()) {
            mEncoder->setVertexBytes(mValues.data(), (NS::UInteger)mValues.size(), kValuesBuffer);
            mEncoder->setFragmentBytes(mValues.data(), (NS::UInteger)mValues.size(), kValuesBuffer);
        }
        for (NS::UInteger i = 0; mPicturesChanged && i < program.pictures; i++) {
            const PaintId id = mShown[i];
            MTL::Texture* texture = id == kDepthCopy ? mDepth : id == 0 ? mBlank : mPictures[id - 1].texture;
            MTL::SamplerState* sampler = SamplerFor(id > 0 ? mPictures[id - 1].look : PaintPicture{});
            if (id == kDepthCopy) {
                PaintPicture exact;
                exact.smooth = false;
                sampler = SamplerFor(exact);
            }
            mEncoder->setVertexTexture(texture, i);
            mEncoder->setFragmentTexture(texture, i);
            mEncoder->setVertexSamplerState(sampler, i);
            mEncoder->setFragmentSamplerState(sampler, i);
        }
        for (NS::UInteger slot = 0; mCornersChanged && slot < (program.copies ? 2u : 1u); slot++) {
            if (mCorners[slot] == 0 || mBuffers[mCorners[slot] - 1].buffer == nullptr) {
                return false;
            }
            mEncoder->setVertexBuffer(mBuffers[mCorners[slot] - 1].buffer, 0, slot);
        }
        mLookChanged = mValuesChanged = mPicturesChanged = mCornersChanged = false;
        return true;
    }

    MTL::RenderPipelineState* PipelineFor(PaintId id, const PaintLook& look, bool marking) {
        const bool frame = mTarget == 0;
        const MTL::PixelFormat color =
            (frame ? GamePicture() : mPictures[mTarget - 1].texture)->pixelFormat();
        const MTL::PixelFormat stencil = frame && marking ? kMarkedFormat : MTL::PixelFormatInvalid;
        MTL::PixelFormat depth = MTL::PixelFormatInvalid;
        if (frame && (marking || mFrame->mHasDepthBuffer)) {
            depth = marking ? kMarkedFormat : MTL::PixelFormatDepth32Float;
        }
        const int samples = frame ? (int)std::max(mFrame->mMsaaLevel, 1u) : 1;
        const PipelineKey key = { id,         (int)look.blend, look.color,   look.alpha,
                                  (int)color, (int)depth,      (int)stencil, samples };
        const auto found = mPipelines.find(key);
        if (found != mPipelines.end()) {
            return found->second;
        }
        const PainterProgram& program = mPrograms[id - 1];
        MTL::RenderPipelineDescriptor* desc = MTL::RenderPipelineDescriptor::alloc()->init();
        desc->setVertexFunction(program.vertex);
        desc->setFragmentFunction(program.fragment);
        desc->setVertexDescriptor(program.corners);
        desc->setDepthAttachmentPixelFormat(depth);
        desc->setStencilAttachmentPixelFormat(stencil);
        desc->setSampleCount((NS::UInteger)samples);
        MTL::RenderPipelineColorAttachmentDescriptor* to = desc->colorAttachments()->object(0);
        to->setPixelFormat(color);
        SetBlending(to, look);
        NS::Error* error = nullptr;
        MTL::RenderPipelineState* pipeline = mDevice->newRenderPipelineState(desc, &error);
        desc->release();
        if (pipeline == nullptr) {
            SPDLOG_ERROR("[effects] grass or water is incomplete: {}",
                         error != nullptr ? error->localizedDescription()->utf8String() : "no details");
        }
        mPipelines[key] = pipeline;
        return pipeline;
    }

    static void SetBlending(MTL::RenderPipelineColorAttachmentDescriptor* to, const PaintLook& look) {
        MTL::ColorWriteMask mask = MTL::ColorWriteMaskNone;
        if (look.color) {
            mask = MTL::ColorWriteMaskRed | MTL::ColorWriteMaskGreen | MTL::ColorWriteMaskBlue;
            if (look.alpha) {
                mask = MTL::ColorWriteMaskAll;
            }
        }
        to->setWriteMask(mask);
        to->setBlendingEnabled(look.blend != PaintBlend::None);
        to->setRgbBlendOperation(MTL::BlendOperationAdd);
        to->setAlphaBlendOperation(MTL::BlendOperationAdd);
        to->setSourceRGBBlendFactor(look.blend == PaintBlend::CoverTinted ? MTL::BlendFactorOne
                                                                          : MTL::BlendFactorSourceAlpha);
        to->setDestinationRGBBlendFactor(MTL::BlendFactorOneMinusSourceAlpha);
        const bool average = look.blend == PaintBlend::Average;
        to->setSourceAlphaBlendFactor(average ? MTL::BlendFactorOne : MTL::BlendFactorZero);
        to->setDestinationAlphaBlendFactor(average ? MTL::BlendFactorOneMinusSourceAlpha : MTL::BlendFactorOne);
    }

    MTL::DepthStencilState* DepthFor(const PaintLook& look) {
        const PaintStencil& stencil = look.stencil;
        const uint32_t key = (look.depthTest ? 1u : 0u) | (look.depthWrite ? 2u : 0u) | (uint32_t)stencil.when << 2 |
                             (uint32_t)stencil.then << 4 | (uint32_t)stencil.reads << 8 |
                             (uint32_t)stencil.writes << 16;
        MTL::DepthStencilState*& state = mDepthStates[key];
        if (state == nullptr) {
            state = MakeDepthState(look, look.depthTest ? MTL::CompareFunctionLessEqual : MTL::CompareFunctionAlways);
        }
        return state;
    }

    MTL::DepthStencilState* MakeDepthState(const PaintLook& look, MTL::CompareFunction depth) {
        const PaintStencil& stencil = look.stencil;
        MTL::DepthStencilDescriptor* desc = MTL::DepthStencilDescriptor::alloc()->init();
        desc->setDepthCompareFunction(depth);
        desc->setDepthWriteEnabled(look.depthWrite);
        if (stencil.Used()) {
            MTL::StencilDescriptor* side = MTL::StencilDescriptor::alloc()->init();
            side->setStencilCompareFunction(stencil.when == PaintStencil::When::Equal ? MTL::CompareFunctionEqual
                                                                                      : MTL::CompareFunctionAlways);
            side->setReadMask(stencil.reads);
            side->setWriteMask(stencil.writes);
            side->setDepthStencilPassOperation(OperationFor(stencil.then));
            desc->setFrontFaceStencil(side);
            desc->setBackFaceStencil(side);
            side->release();
        }
        MTL::DepthStencilState* state = mDevice->newDepthStencilState(desc);
        desc->release();
        return state;
    }

    static MTL::StencilOperation OperationFor(PaintStencil::Then then) {
        switch (then) {
            case PaintStencil::Then::Keep:
                return MTL::StencilOperationKeep;
            case PaintStencil::Then::Replace:
                return MTL::StencilOperationReplace;
            case PaintStencil::Then::Increase:
                return MTL::StencilOperationIncrementClamp;
            case PaintStencil::Then::Invert:
                return MTL::StencilOperationInvert;
        }
        return MTL::StencilOperationKeep;
    }

    MTL::SamplerState* SamplerFor(const PaintPicture& look) {
        MTL::SamplerState*& sampler = mSamplers[(look.smooth ? 1 : 0) | (look.repeat ? 2 : 0)];
        if (sampler == nullptr) {
            MTL::SamplerDescriptor* desc = MTL::SamplerDescriptor::alloc()->init();
            const MTL::SamplerMinMagFilter filter =
                look.smooth ? MTL::SamplerMinMagFilterLinear : MTL::SamplerMinMagFilterNearest;
            const MTL::SamplerAddressMode wrap =
                look.repeat ? MTL::SamplerAddressModeRepeat : MTL::SamplerAddressModeClampToEdge;
            desc->setMinFilter(filter);
            desc->setMagFilter(filter);
            desc->setMipFilter(look.smooth ? MTL::SamplerMipFilterLinear : MTL::SamplerMipFilterNearest);
            desc->setSAddressMode(wrap);
            desc->setTAddressMode(wrap);
            sampler = mDevice->newSamplerState(desc);
            desc->release();
        }
        return sampler;
    }

    static constexpr MTL::PixelFormat kMarkedFormat = MTL::PixelFormatDepth32Float_Stencil8;

    GfxRenderingAPIMetal& mApi;
    MTL::Device* mDevice = nullptr;
    int mFbId = 0;
    FramebufferMetal* mFrame = nullptr;
    int mWidth = 0, mHeight = 0;
    float mViewport[4] = {};
    bool mFailed = false;

    std::vector<PainterProgram> mPrograms;
    std::vector<PainterPicture> mPictures;
    std::vector<PainterBuffer> mBuffers;
    std::map<PipelineKey, MTL::RenderPipelineState*> mPipelines;
    std::map<uint32_t, MTL::DepthStencilState*> mDepthStates;
    MTL::SamplerState* mSamplers[4] = {};
    MTL::Texture* mBlank = nullptr; // where a program has no picture to show
    MTL::Texture* mDepth = nullptr; // kDepthCopy

    // The game's depth has no stencil part to mark places in, and Macs can't take one from another texture. So what
    // marks places is drawn with a copy that has both.
    MTL::Texture* mMarked = nullptr;
    bool mMarkedReady = false; // has the depth of now
    MTL::RenderPipelineState* mDepthPipeline = nullptr;
    MTL::DepthStencilState* mDepthState = nullptr;

    // What is being drawn into, and what the next draw uses.
    MTL::RenderCommandEncoder* mEncoder = nullptr;
    bool mBorrowed = false; // the game's own
    bool mMarking = false;  // with mMarked
    PaintId mTarget = 0;
    PaintId mProgram = 0;
    PaintLook mLook;
    std::vector<uint8_t> mValues;
    PaintId mShown[kMostShaderPictures] = {};
    PaintId mCorners[2] = {};
    bool mLookChanged = true, mValuesChanged = true, mPicturesChanged = true, mCornersChanged = true;
};

ScenePainter* GfxRenderingAPIMetal::GetPainter() {
    if (!mPainter) {
        mPainter = std::make_unique<ScenePainterMetal>(*this);
    }
    return mPainter.get();
}

} // namespace Fast

#endif
