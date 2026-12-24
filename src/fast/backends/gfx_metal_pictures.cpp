// Pictures of the game for the Artist Hub on Metal: single ones for photos and save slots, and one after another for
// videos.
#ifdef __APPLE__

#include "fast/backends/gfx_metal.h"

#include <iterator>
#include <type_traits>
#include <utility>

#include <Metal/Metal.hpp>

namespace Fast {

// Copies on their way from the graphics card, oldest first.
struct FilmMetal {
    struct Copy {
        MTL::Buffer* buffer = nullptr;
        MTL::CommandBuffer* commands = nullptr; // what the copy is part of
        int64_t number = 0;
    };
    Copy copies[4];
    size_t oldest = 0, count = 0;
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;
};

namespace {

constexpr size_t kPixelBytes = 4;

bool IsPicture(const MTL::Texture* texture, uint32_t width, uint32_t height) {
    const MTL::PixelFormat format = texture->pixelFormat();
    return texture->width() == width && texture->height() == height &&
           (format == MTL::PixelFormatBGRA8Unorm || format == MTL::PixelFormatBGRA8Unorm_sRGB);
}

// Metal's pictures have blue first.
void ReadBuffer(MTL::Buffer* buffer, uint32_t width, uint32_t height, std::vector<uint8_t>& rgba) {
    const size_t size = (size_t)width * height * kPixelBytes;
    const uint8_t* bgra = static_cast<const uint8_t*>(buffer->contents());
    rgba.resize(size);
    for (size_t i = 0; i < size; i += kPixelBytes) {
        rgba[i + 0] = bgra[i + 2];
        rgba[i + 1] = bgra[i + 1];
        rgba[i + 2] = bgra[i + 0];
        rgba[i + 3] = bgra[i + 3];
    }
}

// Hands over the oldest copy. False when it hasn't arrived yet; `wait` waits for it.
bool HandOver(FilmMetal& film, bool wait, const std::function<void(const uint8_t* rgba, int64_t number)>& arrived) {
    FilmMetal::Copy& copy = film.copies[film.oldest];
    if (wait) {
        copy.commands->waitUntilCompleted();
    }
    const MTL::CommandBufferStatus status = copy.commands->status();
    if (status != MTL::CommandBufferStatusCompleted && status != MTL::CommandBufferStatusError) {
        return false;
    }
    if (status == MTL::CommandBufferStatusCompleted) {
        ReadBuffer(copy.buffer, film.width, film.height, film.rgba);
        arrived(film.rgba.data(), copy.number);
    }
    copy.commands->release();
    copy.commands = nullptr;
    film.oldest = (film.oldest + 1) % std::size(film.copies);
    film.count--;
    return true;
}

} // namespace

// Copies a texture into a buffer the game can read once everything drawn so far is done. Makes the buffer if there is
// none yet.
MTL::Buffer* GfxRenderingAPIMetal::CopyToBuffer(MTL::Texture* texture, MTL::Buffer* buffer) {
    const size_t row = texture->width() * kPixelBytes, size = row * texture->height();
    if (buffer == nullptr) {
        buffer = mDevice->newBuffer(size, MTL::ResourceStorageModeShared);
    }
    if (buffer == nullptr) {
        return nullptr;
    }
    FramebufferMetal& drawing = mFramebuffers[mCurrentFramebuffer];
    drawing.mCommandEncoder->endEncoding();
    MTL::BlitCommandEncoder* blit = drawing.mCommandBuffer->blitCommandEncoder();
    blit->copyFromTexture(texture, 0, 0, MTL::Origin(0, 0, 0), MTL::Size(texture->width(), texture->height(), 1),
                          buffer, 0, row, size);
    blit->endEncoding();
    if (mCurrentFramebuffer == 0) {
        ResumeScreenEncoder();
    } else {
        ResumeEncoder(mCurrentFramebuffer);
    }
    return buffer;
}

// Has the graphics card finish everything drawn so far, then carries on drawing where it was left.
void GfxRenderingAPIMetal::WaitForDrawing() {
    // Command buffers run in the order they were started in, so the others have to go first.
    for (auto it = mDrawnFramebuffers.begin(); it != mDrawnFramebuffers.end();) {
        FramebufferMetal& fb = mFramebuffers[*it];
        if (*it == mCurrentFramebuffer || fb.mCommandBuffer == nullptr) {
            ++it;
            continue;
        }
        if (!fb.mHasEndedEncoding) {
            fb.mCommandEncoder->endEncoding();
        }
        fb.mCommandBuffer->commit();
        // So it starts anew if it is drawn to again.
        fb.mCommandBuffer = nullptr;
        fb.mCommandEncoder = nullptr;
        fb.mHasEndedEncoding = false;
        it = *it == 0 ? std::next(it) : mDrawnFramebuffers.erase(it); // EndFrame expects the window's to be there
    }
    FramebufferMetal& drawing = mFramebuffers[mCurrentFramebuffer];
    drawing.mCommandEncoder->endEncoding();
    drawing.mCommandBuffer->commit();
    drawing.mCommandBuffer->waitUntilCompleted();
    drawing.mCommandBuffer = (drawing.mUseReadbackQueue ? mReadbackQueue : mCommandQueue)->commandBuffer();
    if (!drawing.mUseReadbackQueue) {
        drawing.mCommandBuffer->enqueue();
    }
    if (mCurrentFramebuffer == 0) {
        ResumeScreenEncoder();
    } else {
        ResumeEncoder(mCurrentFramebuffer);
    }
}

bool GfxRenderingAPIMetal::ReadPicture(void* texture, uint32_t width, uint32_t height, std::vector<uint8_t>& rgba) {
    MTL::Texture* picture = static_cast<MTL::Texture*>(texture);
    const FramebufferMetal& drawing = mFramebuffers[mCurrentFramebuffer];
    if (picture == nullptr || !IsPicture(picture, width, height) || drawing.mCommandBuffer == nullptr ||
        drawing.mCommandEncoder == nullptr) {
        return false;
    }
    MTL::Buffer* buffer = CopyToBuffer(picture, nullptr);
    if (buffer == nullptr) {
        return false;
    }
    WaitForDrawing();
    ReadBuffer(buffer, width, height, rgba);
    buffer->release();
    return true;
}

bool GfxRenderingAPIMetal::FilmPicture(void* texture, uint32_t width, uint32_t height, int64_t number,
                                       const std::function<void(const uint8_t* rgba, int64_t number)>& arrived) {
    if (texture == nullptr) {
        if (mFilm != nullptr) {
            while (mFilm->count > 0) {
                HandOver(*mFilm, true, arrived);
            }
            for (FilmMetal::Copy& copy : mFilm->copies) {
                if (copy.buffer != nullptr) {
                    copy.buffer->release();
                }
            }
            delete std::exchange(mFilm, nullptr);
        }
        return true;
    }
    if (mFilm == nullptr) {
        mFilm = new FilmMetal();
        mFilm->width = width;
        mFilm->height = height;
    }
    FilmMetal& film = *mFilm;
    constexpr size_t kCopies = std::extent_v<decltype(FilmMetal::copies)>;
    while (film.count > 0 && HandOver(film, film.count == kCopies, arrived)) {}
    if (number < 0) {
        return true;
    }
    MTL::Texture* picture = static_cast<MTL::Texture*>(texture);
    const FramebufferMetal& drawing = mFramebuffers[mCurrentFramebuffer];
    // Another size only after the last film's pictures were all handed over.
    if (film.width != width || film.height != height || !IsPicture(picture, width, height) ||
        drawing.mCommandBuffer == nullptr || drawing.mCommandEncoder == nullptr) {
        return false;
    }
    FilmMetal::Copy& copy = film.copies[(film.oldest + film.count) % kCopies];
    copy.buffer = CopyToBuffer(picture, copy.buffer);
    if (copy.buffer == nullptr) {
        return false;
    }
    copy.commands = drawing.mCommandBuffer->retain();
    copy.number = number;
    film.count++;
    return true;
}

} // namespace Fast

#endif
