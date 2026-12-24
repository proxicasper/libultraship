// Pictures of the game for the Artist Hub on DirectX 11: single ones for photos and save slots, and one after another
// for videos.
#ifdef ENABLE_DX11

#include <cstring>
#include <iterator>
#include <type_traits>

#include <windows.h>
#include <wrl/client.h>

#include <d3d11.h>

#include "fast/backends/gfx_direct3d_common.h"

using Microsoft::WRL::ComPtr;

namespace Fast {

// Copies on their way from the graphics card, oldest first.
struct FilmD3D11 {
    struct Copy {
        ComPtr<ID3D11Texture2D> texture;
        int64_t number = 0;
    };
    Copy copies[4];
    size_t oldest = 0, count = 0;
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> tight; // a picture without the gaps the graphics card leaves between rows
};

namespace {

constexpr size_t kPixelBytes = 4;

// The texture behind a view, if it is a plain picture of this size.
ComPtr<ID3D11Texture2D> PictureTexture(void* view, uint32_t width, uint32_t height) {
    ComPtr<ID3D11Resource> resource;
    ComPtr<ID3D11Texture2D> texture;
    static_cast<ID3D11ShaderResourceView*>(view)->GetResource(resource.GetAddressOf());
    if (FAILED(resource.As(&texture))) {
        return nullptr;
    }
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    const bool fits = desc.Width == width && desc.Height == height && desc.SampleDesc.Count == 1 &&
                      (desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    return fits ? texture : nullptr;
}

// A texture like `picture` that the game can read.
ComPtr<ID3D11Texture2D> MakeReadable(ID3D11Device* device, ID3D11Texture2D* picture) {
    D3D11_TEXTURE2D_DESC desc;
    picture->GetDesc(&desc);
    desc.MipLevels = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> texture;
    return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, texture.GetAddressOf())) ? texture : nullptr;
}

void CopyRows(const D3D11_MAPPED_SUBRESOURCE& from, uint32_t width, uint32_t height, std::vector<uint8_t>& to) {
    const size_t row = width * kPixelBytes;
    to.resize(row * height);
    for (uint32_t y = 0; y < height; y++) {
        memcpy(&to[y * row], static_cast<const uint8_t*>(from.pData) + (size_t)y * from.RowPitch, row);
    }
}

// Hands over the oldest copy. False when it hasn't arrived yet; `wait` waits for it.
bool HandOver(ID3D11DeviceContext* context, FilmD3D11& film, bool wait,
              const std::function<void(const uint8_t* rgba, int64_t number)>& arrived) {
    FilmD3D11::Copy& copy = film.copies[film.oldest];
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    const HRESULT hr =
        context->Map(copy.texture.Get(), 0, D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
        return false;
    }
    if (SUCCEEDED(hr)) {
        if (mapped.RowPitch == film.width * kPixelBytes) {
            arrived(static_cast<const uint8_t*>(mapped.pData), copy.number);
        } else {
            CopyRows(mapped, film.width, film.height, film.tight);
            arrived(film.tight.data(), copy.number);
        }
        context->Unmap(copy.texture.Get(), 0);
    }
    film.oldest = (film.oldest + 1) % std::size(film.copies);
    film.count--;
    return true;
}

} // namespace

bool GfxRenderingAPIDX11::ReadPicture(void* texture, uint32_t width, uint32_t height, std::vector<uint8_t>& rgba) {
    const ComPtr<ID3D11Texture2D> picture = PictureTexture(texture, width, height);
    const ComPtr<ID3D11Texture2D> copy = picture ? MakeReadable(mDevice.Get(), picture.Get()) : nullptr;
    if (!copy) {
        return false;
    }
    mContext->CopySubresourceRegion(copy.Get(), 0, 0, 0, 0, picture.Get(), 0, nullptr);
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(mContext->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return false;
    }
    CopyRows(mapped, width, height, rgba);
    mContext->Unmap(copy.Get(), 0);
    return true;
}

bool GfxRenderingAPIDX11::FilmPicture(void* texture, uint32_t width, uint32_t height, int64_t number,
                                      const std::function<void(const uint8_t* rgba, int64_t number)>& arrived) {
    if (texture == nullptr) {
        while (mFilm && mFilm->count > 0) {
            HandOver(mContext.Get(), *mFilm, true, arrived);
        }
        mFilm.reset();
        return true;
    }
    if (!mFilm) {
        mFilm = std::make_shared<FilmD3D11>();
        mFilm->width = width;
        mFilm->height = height;
    }
    FilmD3D11& film = *mFilm;
    constexpr size_t kCopies = std::extent_v<decltype(FilmD3D11::copies)>;
    while (film.count > 0 && HandOver(mContext.Get(), film, film.count == kCopies, arrived)) {}
    if (number < 0) {
        return true;
    }
    // Another size only after the last film's pictures were all handed over.
    const ComPtr<ID3D11Texture2D> picture =
        film.width == width && film.height == height ? PictureTexture(texture, width, height) : nullptr;
    FilmD3D11::Copy& copy = film.copies[(film.oldest + film.count) % kCopies];
    if (picture && !copy.texture) {
        copy.texture = MakeReadable(mDevice.Get(), picture.Get());
    }
    if (!picture || !copy.texture) {
        return false;
    }
    mContext->CopySubresourceRegion(copy.texture.Get(), 0, 0, 0, 0, picture.Get(), 0, nullptr);
    copy.number = number;
    film.count++;
    return true;
}

} // namespace Fast

#endif
