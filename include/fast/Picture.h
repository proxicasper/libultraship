#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace Fast {

// Taking a picture of the game, without the menu and anything else drawn over it. While `width` isn't 0 the game
// is drawn at that size instead of the window's; once `ready` is set, the next finished frame goes to `done`.
struct PictureRequest {
    uint32_t width = 0, height = 0;
    bool ready = false;
    // RGBA, top row first, width * height * 4 bytes; empty when this backend can't.
    std::function<void(std::vector<uint8_t>&& rgba, uint32_t width, uint32_t height)> done;
};

PictureRequest& GetPictureRequest();

} // namespace Fast
